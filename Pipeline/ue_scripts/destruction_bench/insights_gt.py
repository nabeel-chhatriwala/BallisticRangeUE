#!/usr/bin/env python3
"""Game-thread spike attribution from an Unreal Insights timing-event export (agent QA).

usage: insights_gt.py <GameThread events csv> [--top 40] [--worst-pct 1 | --min-ms 50] [--must Blast] [--per-frame 6] [--last S --tail-skip S] [--json out.json]
  --min-ms X: select every game-thread frame >= X ms (instead of the slowest worst-pct %); --per-frame N: list each selected
  frame (time, ms) with its top N exclusive scopes and their areas. Reads .csv or .csv.gz.
The csv comes from:  UnrealInsights.exe -OpenTraceFile=<bench.utrace> -NoUI -AutoQuit
   -ExecOnAnalysisCompleteCmd="TimingInsights.ExportTimingEvents <out.csv> -threads=GameThread -columns=TimerName,StartTime,EndTime,Depth"
Frames = consecutive depth-0 events on the game thread (FEngineLoop::Tick / frame scope). For the slowest worst-pct % frames it
sums each timer's INCLUSIVE time (an event nested in a same-named event is not counted twice) and EXCLUSIVE time, and maps
timer names to the owning area by keyword (BOOM / COVERAGE / TERRAIN / CORE / FX / governor / physics / engine).
"""
import csv
import gzip
import json
import sys
from collections import defaultdict

AREAS = [   # first match wins: the harness and physics before the destruction names they contain
    ("governor/QA", ("BRPerf", "BRDestructionTest", "BRBench", "BRBenchSpot", "BRBenchLos")),
    ("physics", ("Physics", "Chaos", "SyncBodies", "EndPhysics", "StartPhysics", "PhysScene", "Collision", "BodySetup", "Cook")),
    ("BOOM", ("BRBoom", "Boom", "Melon", "Fruit")),
    ("COVERAGE", ("BRCoverage", "Coverage", "BRCov", "BRStress", "BRRangeTarget", "TargetSubsystem")),
    ("TERRAIN", ("BRTerrain", "TerrainDig", "Heightfield", "Landscape")),
    ("CORE", ("BRDestruction", "BRDest", "BRPipe", "BRPlastic", "Fragment", "Debris", "BRMeshOps", "DynamicMesh", "BRDamageSurface")),
    ("FX", ("BRFx", "Niagara", "Decal")),
    ("GC", ("GarbageCollect", "CollectGarbage", "Purge", "Reachability", "PyUtil")),
    ("render-sync", ("EventWait", "FlushRendering", "RenderThread", "EndOfFrameUpdates", "SendAllEndOfFrameUpdates", "Frame Sync")),
]
# a wait is attributed to what it waits in (WaitForTasks under TG_EndPhysics = the Chaos step, under a GC scope = GC workers ...)
WAITS = ("WaitForTasks", "GameThreadWaitForTask", "EventWait", "ProcessUntilTasksComplete", "Wait")
CONTEXT = ("TG_", "Sync", "Physics", "GC", "Garbage", "Reachability", "EndOfFrame", "Flush", "BRDest", "BRBoom", "BRCoverage", "BRTerrain", "BRFx")


def area(name):
    base = name.split("@", 1)
    if len(base) == 2:
        return area(base[1])
    for a, keys in AREAS:
        if any(k.lower() in name.lower() for k in keys):
            return a
    return "engine/other"


def main():
    path = sys.argv[1]
    top_n = int(sys.argv[sys.argv.index("--top") + 1]) if "--top" in sys.argv else 40
    worst_pct = float(sys.argv[sys.argv.index("--worst-pct") + 1]) if "--worst-pct" in sys.argv else 1.0
    # pass 1: frames (depth-0 game-thread events) only - the export can be ~1 GB
    frames = []
    with (gzip.open(path, "rt", newline="", errors="replace") if path.endswith(".gz") else open(path, newline="", errors="replace")) as f:
        for row in csv.DictReader(f):
            if row.get("Depth") == "0":
                try:
                    frames.append((float(row["StartTime"]), float(row["EndTime"])))
                except (KeyError, ValueError):
                    pass
    frames.sort()
    if "--last" in sys.argv and frames:
        last = float(sys.argv[sys.argv.index("--last") + 1])
        skip = float(sys.argv[sys.argv.index("--tail-skip") + 1]) if "--tail-skip" in sys.argv else 5.0
        t_end = frames[-1][1] - skip
        frames = [(s, e) for s, e in frames if t_end - last <= s <= t_end]
    durs = sorted(((e - s) * 1000.0, i) for i, (s, e) in enumerate(frames))
    if "--min-ms" in sys.argv:
        mn = float(sys.argv[sys.argv.index("--min-ms") + 1])
        sel = [(d, i) for d, i in durs if d >= mn]
        n_worst = max(1, len(sel))
        worst = sorted(i for _, i in sel) or [durs[-1][1]]
        durs_sel = sel or [durs[-1]]
    else:
        n_worst = max(1, int(len(durs) * worst_pct / 100.0))
        worst = sorted(i for _, i in durs[-n_worst:])
        durs_sel = durs[-n_worst:]
    wset = set(worst)
    import bisect
    starts = [s for s, _ in frames]
    incl = defaultdict(float)
    excl = defaultdict(float)
    cnt = defaultdict(int)
    by_frame = defaultdict(list)
    # pass 2: events inside the worst frames
    with (gzip.open(path, "rt", newline="", errors="replace") if path.endswith(".gz") else open(path, newline="", errors="replace")) as f:
        for row in csv.DictReader(f):
            try:
                s = float(row["StartTime"])
            except (KeyError, ValueError):
                continue
            k = bisect.bisect_right(starts, s) - 1
            if k in wset and s < frames[k][1]:
                by_frame[k].append((s, float(row["EndTime"]), int(row["Depth"]), row["TimerName"]))
    per_frame = {}
    for k, lst in by_frame.items():
        lst.sort(key=lambda x: (x[0], x[2]))
        stack = []
        open_names = defaultdict(int)
        fx = per_frame.setdefault(k, defaultdict(float))
        for s, e, d, n in lst:
            while stack and stack[-1][0] <= s:
                end_, nm, child, st = stack.pop()
                excl[nm] += max(0.0, (end_ - st) - child)
                fx[nm] += max(0.0, (end_ - st) - child)
                open_names[nm] -= 1
            dur = e - s
            if stack:
                stack[-1][2] += dur
            if n in WAITS or n.startswith("WaitFor"):
                ctx = next((x[1] for x in reversed(stack) if any(k in x[1] for k in CONTEXT)), stack[-1][1] if stack else "")
                n = "%s@%s" % (n, ctx.split("@")[-1])
            if open_names[n] == 0:
                incl[n] += dur
            cnt[n] += 1
            open_names[n] += 1
            stack.append([e, n, 0.0, s])
        while stack:
            end_, nm, child, st = stack.pop()
            excl[nm] += max(0.0, (end_ - st) - child)
            fx[nm] += max(0.0, (end_ - st) - child)
            open_names[nm] -= 1
    if "--must" in sys.argv:
        # only frames that contain a scope whose name has this substring (e.g. "Blast": the 1 kg blast frames)
        must = sys.argv[sys.argv.index("--must") + 1].lower()
        keep = {k for k, lst in by_frame.items() if any(must in n.lower() for _, _, _, n in lst)}
        for k in list(by_frame):
            if k not in keep:
                del by_frame[k]
                per_frame.pop(k, None)
        incl.clear(); excl.clear(); cnt.clear()
        for k in keep:
            for n, v in per_frame[k].items():
                excl[n] += v
        # inclusive / calls are not recomputed for the filter: the per-frame list + exclusive totals carry the attribution
        durs_sel = [((frames[k][1] - frames[k][0]) * 1000.0, k) for k in sorted(keep)] or durs_sel
        for k in keep:
            for n, v in per_frame[k].items():
                incl[n] += v
    nw = len(by_frame) or 1
    rows = sorted(incl, key=lambda n: -incl[n])[:top_n]
    frame_ms = sum(d for d, _ in durs_sel) / max(1, len(durs_sel))
    print("frames %d, worst %.1f %% = %d frames, mean %.1f ms (median frame %.1f ms)" % (len(frames), worst_pct, n_worst, frame_ms, durs[len(durs) // 2][0]))
    print("%-60s %-12s %9s %9s %7s" % ("timer", "area", "incl ms", "excl ms", "calls"))
    for n in rows:
        print("%-60s %-12s %9.2f %9.2f %7.1f" % (n[:60], area(n), incl[n] * 1000.0 / nw, excl[n] * 1000.0 / nw, cnt[n] / nw))
    by_area = defaultdict(float)
    for n, v in excl.items():
        by_area[area(n)] += v * 1000.0 / nw
    if "--per-frame" in sys.argv:
        npf = int(sys.argv[sys.argv.index("--per-frame") + 1])
        t0 = frames[0][0] if frames else 0.0
        print("\nper frame (t from window start, frame ms, top exclusive scopes):")
        for k in sorted(per_frame):
            s, e = frames[k]
            top = sorted(per_frame[k].items(), key=lambda kv: -kv[1])[:npf]
            print("  t %7.2f s %6.1f ms | %s" % (s - t0, (e - s) * 1000.0, " | ".join("%s [%s] %.1f" % (n[:38], area(n), v * 1000.0) for n, v in top)))
    print("\nexclusive ms per worst frame by area:")
    for a, v in sorted(by_area.items(), key=lambda kv: -kv[1]):
        print("  %-14s %7.2f" % (a, v))
    if "--json" in sys.argv:
        json.dump({"frames": len(frames), "n_worst": n_worst, "worst_mean_ms": frame_ms,
                   "top": [{"timer": n, "area": area(n), "incl_ms": incl[n] * 1000.0 / nw, "excl_ms": excl[n] * 1000.0 / nw, "calls": cnt[n] / nw} for n in rows],
                   "by_area_excl_ms": by_area}, open(sys.argv[sys.argv.index("--json") + 1], "w"), indent=1)


if __name__ == "__main__":
    main()
