#!/usr/bin/env python3
"""Destruction benchmark report (agent QA, wave 2 phase 0).

usage: bench_report.py <run dir> [--tag TAG] [--log run.log] [--meshops meshops.log] [--history FILE] [--quiet]

Reads <run dir>/bench.json + bench_frames.csv (written by the -BRDestSuite=bench harness) and the game log (run.log), writes
<run dir>/bench_summary.json and prints a one-line summary (also appended to --history).

Definitions (all per measured frame = inside a case window, harness frames excluded):
  gt      = wall time of the world tick (OnWorldTickStart -> OnWorldTickEnd: bullets, destruction, deferred applies, physics
            sync, end-of-frame render-state updates) minus the harness's own CPU time (ms). (GGameThreadTime goes stale when
            the offscreen viewport skips a Draw, so it is only a fallback for runs before 21:55.)
  base    = median gt of the case's quiet frames before its first shot
  hit GT peak (per shot)  = max(gt - base) over the shot's window [fire frame, next shot of the case / +45 frames)
  hit GT work (per shot)  = sum over the window of max(0, gt - base - noise), noise = max(0.3, 3 * MAD of the quiet frames)
  cpu frame               = max(game-thread ms, render-thread ms) of the frame: "frames > 25 ms" and "worst frame" use it
                            (the wall time between two OnEndFrame calls is reported too, but other agents' offscreen runs share
                            the GPU, so wall time carries GPU contention noise)
  geo latency             = frames from the bullet's impact frame to the first frame a mesh change at the hit point was visible
  holes                   = burst / double-tap shots 2..N on a target the first shot of the group perforated: 'hole' = no
                            contact with the target, 'rim' = contact with <= 50 % of the first shot's speed loss,
                            'full' = more loss (went through material again), 'stopped' = stopped by the target
Stage timings come from the log: "BRPIPE <event> k=v ..." (wave 2 format, see the board) and the wave-1
"BRDEST hit ... | ms: ..." / "BRDEST deferred damage ..." lines.
"""
import csv
import json
import math
import os
import re
import statistics
import sys


def pct(a, p):
    a = sorted(x for x in a if x is not None)
    if not a:
        return None
    k = max(0, min(len(a) - 1, int(math.ceil(p / 100.0 * len(a))) - 1))
    return a[k]


def r1(x):
    return None if x is None else round(x, 2)


def dist(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def stats(a):
    a = [x for x in a if x is not None]
    if not a:
        return {"n": 0}
    return {"n": len(a), "p50": r1(pct(a, 50)), "p90": r1(pct(a, 90)), "p99": r1(pct(a, 99)), "max": r1(max(a)), "mean": r1(sum(a) / len(a))}


ITEM = re.compile(r"^(?P<name>.+?) \((?:(?P<mat>[^ ()]+) (?P<thick>[\d.]+) cm, )?(?P<vin>\d+)->(?P<vout>\d+) m/s\)$")


def parse_result(res):
    """card text -> (list of through items (name, mat, thick, vin, vout), stopped-by name or None)"""
    through, stopped = [], None
    for part in res.split(" | "):
        m = re.match(r"through \d+ objects?: (.*)$", part)
        if m:
            # items are "name (mat t cm, a->b m/s)" separated by ", " -> split on "), "
            body = m.group(1)
            items = re.split(r"(?<=m/s\)), ", body)
            for it in items:
                mm = ITEM.match(it.strip())
                if mm:
                    through.append((mm.group("name"), mm.group("mat") or "", float(mm.group("thick") or 0), int(mm.group("vin")), int(mm.group("vout"))))
                else:
                    through.append((it.strip(), "", 0.0, 0, 0))
        m = re.match(r"stopped by (.+?) \(([^)]*)\)$", part)
        if m:
            stopped = m.group(1)
    return through, stopped


def matches(name, keys):
    n = (name or "").lower()
    if not n or n in ("?", "-"):
        return False
    for k in keys:
        k = (k or "").lower()
        if len(k) < 3:
            continue
        if k in n or (len(n) >= 4 and n in k):
            return True
    return False


def parse_log(path):
    """stage timings per case from the game log"""
    out = {"brpipe": [], "brdest_hit": [], "brdest_deferred": [], "meshops_prof": [], "errors": [], "ensures": 0, "blast_lines": []}
    if not path or not os.path.exists(path):
        return out
    case = None
    inside = False
    for line in open(path, encoding="utf-8", errors="replace"):
        if "BRBENCH begin" in line:
            inside = True
        if not inside:
            continue
        m = re.search(r"BRBENCH case (\d+) (\S+)", line)
        if m:
            case = int(m.group(1))
            continue
        if "BRBENCH done" in line:
            inside = False
        if "Ensure condition failed" in line or "LogOutputDevice: Error: Ensure" in line:
            out["ensures"] += 1
        if re.search(r"(Fatal error|Assertion failed|Unhandled Exception)", line):
            out["errors"].append(line.strip()[:300])
        i = line.find("BRPIPE ")
        if i >= 0:
            toks = line[i + 7:].strip().split()
            if toks:
                ev = {"event": toks[0], "case": case}
                for t in toks[1:]:
                    if "=" in t:
                        k, v = t.split("=", 1)
                        try:
                            ev[k] = float(v)
                        except ValueError:
                            ev[k] = v
                out["brpipe"].append(ev)
            continue
        m = re.search(r"BRDEST hit (.+?) \|.*\| ms: (.*)$", line)
        if m:
            vals = re.findall(r"([a-z]+) ([\d.]+)", m.group(2))
            d = {k: float(v) for k, v in vals}
            d["case"] = case
            d["obj"] = m.group(1)[:80]
            out["brdest_hit"].append(d)
            continue
        m = re.search(r"BRDEST deferred damage (.+?): .*ops ([\d.]+) debris ([\d.]+) apply ([\d.]+) ms", line)
        if m:
            out["brdest_deferred"].append({"case": case, "obj": m.group(1)[:80], "ops": float(m.group(2)), "debris": float(m.group(3)), "apply": float(m.group(4)),
                                           "total": float(m.group(2)) + float(m.group(3)) + float(m.group(4))})
            continue
        m = re.search(r"BRMeshOps\.Prof (\S+) ([\d.]+)", line)
        if m:
            out["meshops_prof"].append({"case": case, "mat": m.group(1), "ms": float(m.group(2))})
        if "BRDEST blast" in line or "ApplyBlast" in line:
            out["blast_lines"].append(line.strip()[-220:])
    return out


def parse_meshops(path):
    r = {"pen_pass": 0, "pen_fail": 0, "tests": {}, "fail_lines": []}
    if not path or not os.path.exists(path):
        return None
    for line in open(path, encoding="utf-8", errors="replace"):
        if "BRMeshOps.Pen PASS" in line:
            r["pen_pass"] += 1
        elif "BRMeshOps.Pen FAIL" in line:
            r["pen_fail"] += 1
            r["fail_lines"].append(line.strip()[-200:])
        m = re.search(r"Test Completed\. Result=\{(\w+)\} Name=\{([^}]*)\} Path=\{([^}]*)\}", line)
        if m:
            r["tests"][m.group(3)] = m.group(1)
    return r


def main():
    args = sys.argv[1:]
    run = args[0].rstrip("/")
    opt = {"--tag": os.path.basename(run), "--log": os.path.join(run, "run.log"), "--meshops": os.path.join(run, "meshops.log"), "--history": None}
    quiet_out = "--quiet" in args
    i = 1
    while i < len(args):
        if args[i] in opt and i + 1 < len(args):
            opt[args[i]] = args[i + 1]
            i += 2
        else:
            i += 1
    bench = json.load(open(os.path.join(run, "bench.json"), encoding="utf-8", errors="replace"), strict=False)
    frames = {}
    with open(os.path.join(run, "bench_frames.csv")) as f:
        for row in csv.DictReader(f):
            fr = int(row["frame"])
            # game-thread cost: our world's tick wall time (wt_ms, robust) minus the harness; old runs: GGameThreadTime
            src = row.get("wt_ms") if row.get("wt_ms") not in (None, "") else row["gt_ms"]
            gt = max(0.0, float(src) - float(row["harness_ms"]))
            frames[fr] = {"t": float(row["t"]), "wall": float(row["wall_ms"]), "gt": gt, "rt": float(row["rt_ms"]), "cpu": max(gt, float(row["rt_ms"])),
                          "h": float(row["harness_ms"]), "case": int(row["case"]), "flags": int(row["flags"])}
            # wave 3 columns (GPU ms, governor levels, budget %, sampled pieces / awake bodies / working set MB)
            for k_csv, k in (("gpu_ms", "gpu"), ("glvl", "glvl"), ("clvl", "clvl"), ("budget", "budget"), ("pieces", "pieces"), ("awake", "awake"), ("mem_mb", "mem")):
                if row.get(k_csv) not in (None, ""):
                    v = float(row[k_csv])
                    frames[fr][k] = v if k == "gpu" else int(v)
    cases = bench["cases"]
    shots = bench["shots"]
    # cards lost by the harness (two bullets finishing in the same frame): take the result from the LogBRShot line
    cards = {}
    if os.path.exists(opt["--log"]):
        for line in open(opt["--log"], encoding="utf-8", errors="replace"):
            m = re.search(r"LogBRShot: #(\d+) (\S+) \| (.*?) \| range ", line)
            if m:
                cards[int(m.group(1))] = m.group(3)
    for s_ in shots:
        if not s_.get("result") and s_.get("n") in cards:
            s_["result"] = cards[s_["n"]]
            s_["done"] = True
    by_case = {}
    for s in shots:
        by_case.setdefault(s["case"], []).append(s)
    for c in by_case:
        by_case[c].sort(key=lambda s: (s["fire_frame"], s["n"]))

    all_measured = []
    case_out = []
    shot_out = []
    blasts = []
    hole_tot = {"hole": 0, "rim": 0, "full": 0, "stopped": 0, "n": 0, "pre_target": 0}
    ar500_viol = []
    W3_KINDS = ("recursion", "sustained", "terrain", "coverage", "soak")
    for c in cases:
        ci = c["i"]
        mf, ef = c["measure_frame"], c["end_frame"]
        if not mf or not ef:
            case_out.append({"name": c["name"], "skipped": True, "note": c.get("note", ""), "kind": c.get("kind")})
            continue
        meas = [f for f in range(mf, ef + 1) if f in frames and not frames[f]["flags"]]
        if c.get("kind") not in W3_KINDS:
            all_measured += meas   # the wave-2 headline (comparable with earlier runs) excludes the wave-3 scenarios
        cs = by_case.get(ci, [])
        first_fire = cs[0]["fire_frame"] if cs else (c["blast_frame"] or ef)
        quiet = [frames[f]["gt"] for f in meas if f < first_fire]
        quiet_w = [frames[f]["wall"] for f in meas if f < first_fire]
        if len(quiet) < 5:
            quiet = sorted(frames[f]["gt"] for f in meas)[: max(1, len(meas) // 5)]
            quiet_w = sorted(frames[f]["wall"] for f in meas)[: max(1, len(meas) // 5)]
        base = statistics.median(quiet) if quiet else 0.0
        base_w = statistics.median(quiet_w) if quiet_w else 0.0
        quiet_rt = [frames[f]["rt"] for f in meas if f < first_fire] or [frames[f]["rt"] for f in meas]
        base_rt = statistics.median(quiet_rt) if quiet_rt else 0.0
        for f in meas:
            frames[f]["rt_x"] = frames[f]["rt"] - base_rt   # render-thread excess over the case's quiet view
        mad = statistics.median([abs(x - base) for x in quiet]) if quiet else 0.0
        noise = max(0.3, 3.0 * mad)
        keys = c.get("keys", [])
        groups = {}
        for j, s in enumerate(cs):
            nxt = cs[j + 1]["fire_frame"] if j + 1 < len(cs) else ef + 1
            w = [f for f in range(s["fire_frame"], min(s["fire_frame"] + 45, max(nxt, s["fire_frame"] + 1))) if f in frames and not frames[f]["flags"]]
            peak = max((frames[f]["gt"] for f in w), default=None)
            peak_w = max((frames[f]["wall"] for f in w), default=None)
            work = sum(max(0.0, frames[f]["gt"] - base - noise) for f in w)
            imp = s["impact_frame"] or (s["fire_frame"] + 1)
            lat = None
            if s["geo_frame"]:
                lat = max(0, s["geo_frame"] - imp)
            through, stopped = parse_result(s.get("result", ""))
            contact = next((it for it in through if matches(it[0], keys)), None)
            stop_t = stopped is not None and matches(stopped, keys)
            perforated = contact is not None and not stop_t
            outcome = "perforated" if perforated else ("stopped" if stop_t else ("clear" if s.get("done") else "unknown"))
            so = {"case": c["name"], "w3": c.get("kind") in W3_KINDS, "group": s["group"], "gun": s["gun"], "label": s["label"], "n": s["n"], "gt_peak": r1(None if peak is None else peak - base),
                  "gt_abs": r1(peak), "gt_work": r1(work), "frame_peak": r1(peak_w), "frame_hitch": r1(None if peak_w is None else peak_w - base_w), "geo_lat": lat,
                  "geo_what": s.get("geo_what", ""), "outcome": outcome, "loss": (contact[3] - contact[4]) if contact else 0, "pre": s.get("pre", ""),
                  "tris_near": s.get("tris_near", 0), "result": s.get("result", "")[:300]}
            shot_out.append(so)
            groups.setdefault(s["group"], []).append(so)
            if c["name"].startswith(("sp_ar500", "cov_plate")) and s["gun"] != "m82" and perforated:
                ar500_viol.append("%s %s" % (s["gun"], s["label"]))
        # holes: per burst / dtap group run
        holes = {}
        for g in ("burst", "dtap"):
            gs = groups.get(g, [])
            if len(gs) < 2:
                continue
            first = gs[0]
            h = {"first": first["outcome"], "hole": 0, "rim": 0, "full": 0, "stopped": 0, "clear_unknown": 0, "pre_target": 0, "n": len(gs) - 1}
            if first["outcome"] == "perforated":
                l1 = max(1, first["loss"])
                for so in gs[1:]:
                    if so["pre"] == "target":
                        h["pre_target"] += 1
                    if so["outcome"] == "stopped":
                        h["stopped"] += 1
                        so["hole"] = "stopped"
                    elif so["outcome"] == "perforated":
                        k = "rim" if so["loss"] <= 0.5 * l1 else "full"
                        h[k] += 1
                        so["hole"] = k
                    else:
                        h["hole"] += 1
                        so["hole"] = "hole"
                for k in ("hole", "rim", "full", "stopped", "pre_target"):
                    hole_tot[k] += h[k]
                hole_tot["n"] += h["n"]
            holes[g] = h
        # blast
        bl = None
        if c.get("blast_frame"):
            bf = c["blast_frame"]
            win = [f for f in range(bf, ef + 1) if f in frames and not frames[f]["flags"]]
            bw = [frames[f]["wall"] for f in win]
            bg = [frames[f]["gt"] for f in win]
            bc = [frames[f]["gt"] for f in win]
            brx = [frames[f].get("rt_x", 0.0) for f in win]
            bl = {"case": c["name"], "kg": c.get("blast_kg"), "call_ms": r1(c.get("blast_ms")), "worst_frame": r1(max(bc, default=None)), "worst_gt": r1(max(bg, default=None)),
                  "worst_wall": r1(max(bw, default=None)), "over25": sum(1 for x in bc if x > 25.0), "over25_gt": sum(1 for x in bg if x > 25.0),
                  "over25_wall": sum(1 for x in bw if x > 25.0), "rt_spikes": sum(1 for x in brx if x > 8.0), "rt_excess_max": r1(max(brx, default=None)), "frames": len(win)}
            blasts.append(bl)
        mw = [frames[f]["gt"] for f in meas]
        mg = [frames[f]["gt"] for f in meas]
        mrx = [frames[f]["rt_x"] for f in meas]
        co = {"name": c["name"], "kind": c["kind"], "target": c.get("target", ""), "base_gt": r1(base), "base_frame": r1(base_w), "noise": r1(noise),
              "shots": len(cs), "gt_peak": stats([so["gt_peak"] for so in shot_out if so["case"] == c["name"]]),
              "worst_frame": r1(max(mw, default=None)), "worst_gt": r1(max(mg, default=None)), "over25": sum(1 for x in mw if x > 25.0),
              "over25_gt": sum(1 for x in mg if x > 25.0), "base_rt": r1(base_rt), "rt_spikes": sum(1 for x in mrx if x > 8.0), "rt_excess_max": r1(max(mrx, default=None)),
              "geo_lat": stats([so["geo_lat"] for so in shot_out if so["case"] == c["name"]]),
              "geo_none": sum(1 for so in shot_out if so["case"] == c["name"] and so["geo_lat"] is None),
              "outcomes": {}, "holes": holes, "tris": [c.get("tris_start", 0), c.get("tris_end", 0)], "blast": bl, "note": c.get("note", "")}
        for so in shot_out:
            if so["case"] == c["name"]:
                co["outcomes"][so["outcome"]] = co["outcomes"].get(so["outcome"], 0) + 1
        case_out.append(co)

    meas_w = [frames[f]["gt"] for f in all_measured]
    meas_rx = [frames[f].get("rt_x", 0.0) for f in all_measured]
    meas_g = [frames[f]["gt"] for f in all_measured]
    meas_wall = [frames[f]["wall"] for f in all_measured]
    log = parse_log(opt["--log"])
    mo = parse_meshops(opt["--meshops"])
    # stage stats
    stages = {}
    for d in log["brdest_hit"]:
        for k, v in d.items():
            if k not in ("case", "obj"):
                stages.setdefault("hit." + k, []).append(v)
    for d in log["brdest_deferred"]:
        for k in ("ops", "debris", "apply", "total"):
            stages.setdefault("deferred." + k, []).append(d[k])
    pipe_hit_gt = []      # BRPIPE hit: one line per fully resolved hit, gt = all GT ms attributable to it (PIPE 20:05)
    pipe_lat = []
    pipe_frame_gt = []    # BRPIPE frame: all destruction GT ms in that frame
    for ev in log["brpipe"]:
        for k, v in ev.items():
            if isinstance(v, float) and k not in ("shot", "id", "hit", "f", "n", "t", "tris", "pieces", "lat", "coal", "case", "hits", "applies", "queued", "objs", "jobs", "kg",
                                                  "dt", "span", "broken", "thrown", "converted", "skipped", "bodies", "cooks", "debrisWaiting", "capped", "tears",
                                                  "overflowFx", "frames"):
                wk = k in ("ops", "copy", "render", "query", "hull", "stress", "plastic", "worker", "w")
                stages.setdefault("pipe.%s%s.%s" % (ev["event"], ".W" if wk else "", k), []).append(v)
        if ev["event"] == "hit" and isinstance(ev.get("gt"), float):
            pipe_hit_gt.append(ev["gt"])
            if isinstance(ev.get("lat"), float):
                pipe_lat.append(ev["lat"])
        if ev["event"] == "frame" and isinstance(ev.get("gt"), float):
            pipe_frame_gt.append(ev["gt"])
    stage_stats = {k: stats(v) for k, v in stages.items()}
    # headline: GAME-THREAD stages only (worker stages ".W." and totals excluded)
    top = sorted(((k, v) for k, v in stage_stats.items() if v.get("n") and not k.endswith((".total", ".gt")) and ".W." not in k),
                 key=lambda kv: -(kv[1]["p99"] or 0))[:6]
    gt_peaks = [so["gt_peak"] for so in shot_out if so["gt_peak"] is not None and not so["w3"]]
    lats = [so["geo_lat"] for so in shot_out if so["geo_lat"] is not None and not so["w3"]]
    summary = {
        "tag": opt["--tag"], "mode": bench.get("mode"), "source": bench.get("source"), "final": bench.get("final"), "wall_s": bench.get("wall_s"),
        "cases": len([c for c in case_out if not c.get("skipped") and c.get("kind") not in W3_KINDS]), "shots": len([so for so in shot_out if not so["w3"]]),
        "hit_gt_peak": stats(gt_peaks), "hit_gt_work": stats([so["gt_work"] for so in shot_out if not so["w3"]]),
        "hit_frame_hitch": stats([so["frame_hitch"] for so in shot_out if not so["w3"]]),
        "by_group": {g: stats([so["gt_peak"] for so in shot_out if so["group"] == g]) for g in sorted(set(so["group"] for so in shot_out))},
        "frames": {"n": len(all_measured), "worst": r1(max(meas_w, default=None)), "worst_gt": r1(max(meas_g, default=None)),
                   "over25": sum(1 for x in meas_w if x > 25.0), "over25_gt": sum(1 for x in meas_g if x > 25.0), "over16_gt": sum(1 for x in meas_g if x > 16.7),
                   "median": r1(pct(meas_w, 50)), "median_gt": r1(pct(meas_g, 50)),
                   "rt_spikes": sum(1 for x in meas_rx if x > 8.0), "rt_excess_max": r1(max(meas_rx, default=None)),
                   "worst_wall": r1(max(meas_wall, default=None)), "over25_wall": sum(1 for x in meas_wall if x > 25.0), "median_wall": r1(pct(meas_wall, 50))},
        "blasts": blasts,
        "geo_latency": dict(stats(lats), none=sum(1 for so in shot_out if so["geo_lat"] is None), over3=sum(1 for x in lats if x > 3)),
        "holes": hole_tot, "ar500_violations": ar500_viol,
        "meshops": mo, "stages": stage_stats, "top_stages_p99": [[k, v["p99"], v["max"], v["n"]] for k, v in top],
        "pipe_hit_gt": stats(pipe_hit_gt) if pipe_hit_gt else None, "pipe_lat": stats(pipe_lat) if pipe_lat else None,
        "pipe_frame_gt": dict(stats(pipe_frame_gt), over2=sum(1 for x in pipe_frame_gt if x > 2.0), over8=sum(1 for x in pipe_frame_gt if x > 8.0)) if pipe_frame_gt else None,
        "log_errors": log["errors"][:10], "ensures": log["ensures"],
        "case_table": case_out, "shot_table": shot_out,
    }
    hp = summary["hit_gt_peak"]
    fr = summary["frames"]
    blw = max((b["worst_frame"] or 0 for b in blasts), default=None)
    blk = sum(b["over25"] for b in blasts) if blasts else None
    gl = summary["geo_latency"]
    hn = hole_tot["n"]
    ms = ("%d/%d" % (mo["pen_pass"], mo["pen_pass"] + mo["pen_fail"])) if mo else "n/a"
    if mo and mo["tests"]:
        ms += " tests %d/%d" % (sum(1 for v in mo["tests"].values() if v in ("Success", "Passed")), len(mo["tests"]))
    hb = {"burst": [0, 0], "dtap": [0, 0]}
    for c in case_out:
        for g, h in (c.get("holes") or {}).items():
            if h["first"] == "perforated":
                hb[g][0] += h["hole"] + h["rim"]
                hb[g][1] += h["n"]
    summary["holes_by_group"] = hb
    line = ("BENCH %s [%s] cases %d shots %d | GT/hit peak p50 %s p90 %s p99 %s max %s ms | worst GT frame %s ms, GT frames >25ms %d (>16.7 %d), "
            "RT spikes(+8ms) %d | blast1kg worst GT %s ms, >25ms %s | geo lat p50/p90/max %s/%s/%s fr (none %d) | through-hole: burst %d/%d, 1-frame double tap %d/%d "
            "(pre-trace blocked %d) | AR500 %s | meshops %s | top p99: %s") % (
        summary["tag"], summary["mode"], summary["cases"], summary["shots"], hp.get("p50"), hp.get("p90"), hp.get("p99"), hp.get("max"), fr["worst_gt"],
        fr["over25_gt"], fr["over16_gt"], fr["rt_spikes"], blw, blk, gl.get("p50"), gl.get("p90"), gl.get("max"), gl["none"], hb["burst"][0], hb["burst"][1],
        hb["dtap"][0], hb["dtap"][1], hole_tot["pre_target"], "ok" if not ar500_viol else "PERFORATED by %s" % ",".join(ar500_viol), ms,
        ", ".join("%s %s" % (k, p) for k, p, _, _ in summary["top_stages_p99"][:3]))
    bc = os.path.join(run, "bench_cmd.txt")
    if os.path.exists(bc):
        m = re.search(r"ue_processes=(\d+) free_gb=(\d+)", open(bc).read())
        if m:
            summary["load"] = {"ue_processes": int(m.group(1)), "free_gb": int(m.group(2))}
            line += " | load: %s UE procs, %s GB free" % (m.group(1), m.group(2))
    w3 = None
    if bench.get("w3_cases"):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import bench_w3
        w3 = bench_w3.analyse(bench, frames, shot_out, log["brpipe"])
        summary["w3"] = w3
        l3 = bench_w3.one_line(w3)
        if l3:
            line += " | W3: " + l3
        if not summary["cases"]:
            line = line.replace("cases 0 shots 0 | GT/hit peak p50 None p90 None p99 None max None ms | ", "")
    summary["line"] = line
    json.dump(summary, open(os.path.join(run, "bench_summary.json"), "w"), indent=1)
    if not quiet_out:
        print("%-22s %6s %6s %6s %6s | %6s %4s | %-9s | %s" % ("case", "base", "p50", "p99", "max", "worst", ">25", "geo p50/max", "outcomes / holes / notes"))
        for co in case_out:
            if co.get("skipped"):
                print("%-22s SKIPPED %s" % (co["name"], co.get("note", "")))
                continue
            gp, gl2 = co["gt_peak"], co["geo_lat"]
            hs = " ".join("%s:%s %d/%d" % (g, h["first"][:4], h["hole"] + h["rim"], h["n"]) for g, h in co["holes"].items())
            bl = co["blast"]
            extra = (" BLAST call %s ms worst %s >25 %d" % (bl["call_ms"], bl["worst_frame"], bl["over25"])) if bl else ""
            print("%-22s %6s %6s %6s %6s | %6s %4d | %3s/%-3s n%-2d | %s %s tris %s->%s%s %s" % (
                co["name"][:22], co["base_gt"], gp.get("p50"), gp.get("p99"), gp.get("max"), co["worst_frame"], co["over25"], gl2.get("p50"), gl2.get("max"), co["geo_none"],
                ",".join("%s%d" % (k[:4], v) for k, v in sorted(co["outcomes"].items())), hs, co["tris"][0], co["tris"][1], extra, co["note"][:60]))
        if w3:
            print()
            bench_w3.print_report(w3)
        print()
        print(line)
    else:
        print(line)
    if opt["--history"]:
        with open(opt["--history"], "a") as f:
            f.write(line + "\n")


if __name__ == "__main__":
    main()
