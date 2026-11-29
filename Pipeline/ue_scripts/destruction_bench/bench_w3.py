#!/usr/bin/env python3
"""Wave-3 sections of the destruction benchmark report (agent QA). Called by bench_report.py when bench.json has "w3_cases".

Per case kind (bench.json "cases"[i]["kind"]):
  recursion : per generation (= each shot at the largest remaining piece): piece size (bounds sphere radius r / max half
              extent / box volume), tris, pieces in the area before / after, outcome (changed | replaced | pulverized |
              unchanged), game-thread peak (bench frames) + PIPE gt / worker ms (BRPIPE hit shot=<n>), depth (BRPIPE depth=
              if CORE logs it, else the generation index). PASS: every hit on a piece with r >= frag.promoteCm changes it
              (changed / replaced / pulverized), depth >= 5 (melon >= 4), no unhittable simulating bodies.
  sustained : FPS avg / 1 % low (mean of the slowest 1 % frame times) / p01 FPS, wall / GT / RT / GPU p50 p90 p99, worst
              frame, frames > 50 ms outside blast windows (blast frame + 20), pieces / awake max + end, memory (working
              set) start / end / max / drift after the first 30 s, governor levels (min, timeline). PASS: 1 % low >= 30,
              governor level >= 1 always, no frame > 50 ms outside blast windows, memory drift < 400 MB.
  terrain   : probes (ground z / distance along the line of fire) over the 200 rounds + 5 blasts -> crater depth, per-hit
              GT, impact z of the first / last 20 rounds.
  coverage  : outcomes + res (top probe before / after, census before / after).
  soak      : res (restore check), frames, memory, ensures.
"""
import math
import re
import statistics


def pct(a, p):
    a = sorted(x for x in a if x is not None)
    if not a:
        return None
    k = max(0, min(len(a) - 1, int(math.ceil(p / 100.0 * len(a))) - 1))
    return a[k]


def r1(x):
    return None if x is None else round(x, 2)


def st(a):
    a = [x for x in a if x is not None]
    if not a:
        return {"n": 0}
    return {"n": len(a), "p50": r1(pct(a, 50)), "p90": r1(pct(a, 90)), "p99": r1(pct(a, 99)), "max": r1(max(a)), "mean": r1(sum(a) / len(a))}


def fnum(s, default=None):
    try:
        return float(s)
    except (TypeError, ValueError):
        return default


def frame_window(frames, mf, ef, skip_flags=True):
    return [f for f in range(mf, ef + 1) if f in frames and (not skip_flags or not (frames[f]["flags"] & 2))]


def analyse(bench, frames, shot_out, brpipe, log_lines=None):
    """frames: {frame: {...}} incl. optional gpu / glvl / clvl / budget / pieces / awake / mem keys."""
    w3c = {c["i"]: c for c in bench.get("w3_cases", [])}
    w3s = {s["n"]: s for s in bench.get("w3_shots", [])}
    pipe_by_shot = {}
    for ev in brpipe:
        if ev.get("event") == "hit" and isinstance(ev.get("shot"), float):
            pipe_by_shot.setdefault(int(ev["shot"]), []).append(ev)
    shots_by_case = {}
    for s in bench["shots"]:
        shots_by_case.setdefault(s["case"], []).append(s)
    so_by_n = {so["n"]: so for so in shot_out}
    out = {"recursion": [], "sustained": [], "terrain": [], "coverage": [], "soak": [], "govtest": [], "timeline": bench.get("perf_timeline", [])}
    for c in bench["cases"]:
        kind = c.get("kind")
        if kind not in ("recursion", "sustained", "terrain", "coverage", "soak", "govtest"):
            continue
        ci = c["i"]
        x = w3c.get(ci, {})
        res = x.get("res", {})
        mf, ef = c.get("measure_frame") or 0, c.get("end_frame") or 0
        cs = sorted(shots_by_case.get(ci, []), key=lambda s: (s["fire_frame"], s["n"]))
        base = {"name": c["name"], "kind": kind, "note": c.get("note", ""), "res": res}
        if not mf or not ef:
            base["skipped"] = True
            out[kind].append(base)
            continue
        if kind == "govtest":
            # per console switch: the worst frame / render / game / GPU ms in the 3 s after it vs the median of the 60 frames before
            steps = []
            for k, cmd in sorted(((int(k[5:]), v) for k, v in res.items() if k.startswith("exec_")), key=lambda kv: kv[0]):
                pre = [frames[f]["wall"] for f in range(k - 60, k) if f in frames]
                post = [f for f in range(k, k + 180) if f in frames]
                if not post:
                    continue
                worst = max(post, key=lambda f: frames[f]["wall"])
                steps.append({"cmd": cmd, "frame": k, "base_ms": r1(statistics.median(pre)) if pre else None, "worst_ms": r1(frames[worst]["wall"]),
                              "worst_rt": r1(frames[worst]["rt"]), "worst_gt": r1(frames[worst]["gt"]), "worst_gpu": r1(frames[worst].get("gpu")),
                              "over100": sum(1 for f in post if frames[f]["wall"] > 100.0), "after_ms": r1(statistics.median([frames[f]["wall"] for f in post[60:]])) if len(post) > 60 else None})
            for t in out["timeline"]:
                pass
            base.update({"steps": steps})
            out["govtest"].append(base)
            continue
        if kind == "recursion":
            promote = fnum(res.get("promoteCm"), -1.0)
            # the case material's family (melon_flesh -> melon: rind / flesh / watermelon pieces all count)
            fam = {"melon_flesh": "melon", "melon_rind": "melon"}.get(res.get("mat", ""), res.get("mat", ""))
            rows = []
            fails = []
            max_depth = 0
            for s in cs:
                w = w3s.get(s["n"], {})
                if w.get("gen", -1) < 0:
                    continue
                so = so_by_n.get(s["n"], {})
                pe = pipe_by_shot.get(s["n"], [])
                depth = max((e.get("depth") for e in pe if isinstance(e.get("depth"), float)), default=None)
                pulver = any(e.get("pulverized") == 1.0 or e.get("pulv") == 1.0 for e in pe)
                gen = w["gen"]
                # depth of the struck piece: CORE's BRPIPE depth= (record depth, 0 = intact object), else the harness's view of
                # CORE's table (GetPieces), else the shot index (an upper bound; marked est)
                hd = w.get("depth", -1)
                est = depth is None and (hd is None or hd < 0)
                d = int(depth) if depth is not None else (hd if hd is not None and hd >= 0 else gen)
                row = {"gen": gen, "n": s["n"], "gun": s["gun"], "piece": w.get("piece", "")[:60], "r": w.get("r"), "ext": w.get("ext"), "tris": w.get("tris"),
                       "sim": w.get("sim"), "before": w.get("before"), "after": w.get("after"), "unhittable": w.get("unhittable", 0), "under": w.get("under", 0),
                       "outcome": w.get("outcome", ""),
                       "geo": s.get("geo_what", ""), "pre": s.get("pre", ""), "gt_peak": so.get("gt_peak"), "gt_work": so.get("gt_work"),
                       "pipe_gt": r1(sum(e.get("gt", 0.0) for e in pe if isinstance(e.get("gt"), float))) if pe else None,
                       "worker": r1(sum(e.get("worker", 0.0) for e in pe if isinstance(e.get("worker"), float))) if pe else None,
                       "kind": ",".join(sorted(set(str(e.get("kind", "")) for e in pe))) if pe else "", "depth": d, "depth_est": est, "pulverized_log": pulver,
                       "result": s.get("result", "")[:140]}
                # CORE's log is the authority on dust: pulv=1 on the hit's BRPIPE line
                if pulver and row["outcome"] in ("", "unchanged"):
                    row["outcome"] = "pulverized"
                # the bullet never touched the piece (its only BRPIPE line is the ground behind it): a harness aim miss, not a
                # failure of the piece (the piece may still vanish meanwhile: hibernation swap / eviction)
                kinds = set(str(e.get("kind", "")) for e in pe)
                if pe and kinds <= {"soil", "terrain", "landscape"} and row["outcome"] != "changed" and "through" not in s.get("result", ""):
                    row["outcome"] = "miss"
                # the bullet went THROUGH something else (a scatter stone, grass clutter) and never touched the piece: no hit line
                # of the case's material for this shot and the piece unchanged -> a miss, not "piece unchanged"
                touched = any(fam and fam in str(e.get("mat", "")) for e in pe)
                if row["outcome"] in ("unchanged", "") and not touched and not ("melon" in fam and "target" in s.get("result", "")):
                    row["outcome"] = "miss"
                rows.append(row)
                if row["outcome"] in ("changed", "replaced", "split", "pulverized") and not est:
                    max_depth = max(max_depth, d)
                big = promote <= 0 or (row["r"] or 0) >= promote
                if big and row["outcome"] in ("unchanged", "") and row["outcome"] != "miss":
                    fails.append("gen %d: %s r %.1f cm unchanged (%s)" % (gen, row["piece"], row["r"] or 0, row["result"][:60]))
            need = 4 if "melon" in c["name"] else 5
            unhit = max((r["unhittable"] or 0 for r in rows), default=0)
            known = any(not r["depth_est"] for r in rows)
            if not known:
                max_depth = None   # no CORE depth data (the wave-2 baseline build): depth unknown
            ok = not fails and known and max_depth >= need and unhit == 0
            base.update({"promoteCm": promote, "rows": rows, "depth": max_depth, "need_depth": need, "fails": fails, "unhittable_max": unhit,
                         "misses": sum(1 for r in rows if r["outcome"] == "miss"), "under_max": max((r["under"] or 0 for r in rows), default=0),
                         "gt_peak": st([r["gt_peak"] for r in rows]), "worker": st([r["worker"] for r in rows]), "pipe_gt": st([r["pipe_gt"] for r in rows]),
                         "pass": ok})
            out[kind].append(base)
        elif kind in ("sustained", "soak"):
            win = frame_window(frames, mf, ef)
            # frame time without the harness's own game-thread work (piece scans / traces on shot frames) - the game's FPS;
            # the raw wall time is reported too (fps_avg_raw / fps_low1_raw)
            wall_raw = [frames[f]["wall"] for f in win]
            wall = [max(1.0, frames[f]["wall"] - frames[f]["h"]) for f in win]
            gt = [frames[f]["gt"] for f in win]
            rt = [frames[f]["rt"] for f in win]
            gpu = [frames[f].get("gpu") for f in win if frames[f].get("gpu") not in (None, 0.0)]
            bl = set()
            for bf in x.get("blast_frames", []):
                bl.update(range(bf, bf + 21))
            fps_avg = 1000.0 / (sum(wall) / len(wall)) if wall else None
            worst = sorted(wall, reverse=True)
            n1 = max(1, len(worst) // 100)
            low1 = 1000.0 / (sum(worst[:n1]) / n1) if worst else None
            p01 = 1000.0 / pct(wall, 99) if wall else None
            over50 = [(f, round(frames[f]["wall"] - frames[f]["h"], 1)) for f in win if frames[f]["wall"] - frames[f]["h"] > 50.0 and f not in bl]
            over50_cpu = [(f, round(max(frames[f]["gt"], frames[f]["rt"]), 1)) for f in win if max(frames[f]["gt"], frames[f]["rt"]) > 50.0 and f not in bl]
            # frames > 50 ms in the 5 s after a blast (outside the 20-frame blast window): the woken-pile Chaos storm (t_sus_med trace)
            bts = [frames[bf]["t"] for bf in x.get("blast_frames", []) if 0 <= bf < len(frames)]
            over50_post = [f for f, _ in over50 if any(0.0 < frames[f]["t"] - tb <= 5.0 for tb in bts)]
            lv = [min(frames[f].get("glvl", -1), frames[f].get("clvl", -1)) for f in win if frames[f].get("glvl", -1) >= 0]
            bud = [frames[f].get("budget") for f in win if frames[f].get("budget") is not None]
            pieces = [frames[f].get("pieces") for f in win if (frames[f].get("pieces") or -1) >= 0]
            awake = [frames[f].get("awake") for f in win if (frames[f].get("awake") or -1) >= 0]
            mem = [(frames[f]["t"], frames[f].get("mem")) for f in win if (frames[f].get("mem") or -1) > 0]
            t0 = frames[win[0]]["t"] if win else 0.0
            mem_after30 = [m for t, m in mem if t - t0 >= 30.0]
            drift = (mem_after30[-1] - mem_after30[0]) if len(mem_after30) > 1 else None
            worst_raw = sorted(wall_raw, reverse=True)
            low1_raw = 1000.0 / (sum(worst_raw[:n1]) / n1) if worst_raw else None
            fps_raw = 1000.0 / (sum(wall_raw) / len(wall_raw)) if wall_raw else None
            ok = (low1 is not None and low1 >= 30.0) and (not lv or min(lv) >= 1) and not over50 and (drift is None or drift < 400)
            # CORE's counters (br.dest.Stats tail "pieces=<n> awake=<n> records=<n> hib=<n> dust=<n> crushed=<n> promo=<n>", every 5 s)
            t_end = frames[win[-1]]["t"] if win else 0.0
            core = {}
            for line in bench.get("dest_stats", []):
                m = re.match(r"\s*([\d.]+) (.*)$", line)
                if not m or not (t0 - 1.0 <= float(m.group(1)) <= t_end + 1.0):
                    continue
                for k, v in re.findall(r"\b(pieces|awake|records|hib|dust|crushed|promo)=(\d+)", m.group(2)):
                    core.setdefault(k, []).append(int(v))
            base["core_stats"] = {k: {"max": max(v), "end": v[-1]} for k, v in core.items()}
            base.update({"frames": len(win), "secs": r1(frames[win[-1]]["t"] - t0) if win else None, "shots": len(cs), "blasts": len(x.get("blast_frames", [])),
                         "fps_avg": r1(fps_avg), "fps_low1": r1(low1), "fps_p01": r1(p01), "fps_avg_raw": r1(fps_raw), "fps_low1_raw": r1(low1_raw), "wall": st(wall), "gt": st(gt), "rt": st(rt), "gpu": st(gpu),
                         "worst_frame": r1(max(wall, default=None)), "over50": len(over50), "over50_postblast5s": len(over50_post), "over50_list": over50[:12], "over50_cpu": len(over50_cpu),
                         "level_min": min(lv) if lv else None, "level_max": max(lv) if lv else None, "budget_min": min(bud) if bud else None,
                         "pieces_max": max(pieces, default=None), "pieces_end": pieces[-1] if pieces else None, "awake_max": max(awake, default=None),
                         "mem_start": mem[0][1] if mem else None, "mem_end": mem[-1][1] if mem else None, "mem_max": max((m for _, m in mem), default=None),
                         "mem_drift_after30": drift, "pass": ok})
            # level timeline from the frames (changes only)
            tl = []
            last = None
            for f in win:
                k = (frames[f].get("glvl"), frames[f].get("clvl"), frames[f].get("budget"))
                if k != last:
                    tl.append([r1(frames[f]["t"] - t0), k[0], k[1], k[2]])
                    last = k
            base["level_timeline"] = tl[:60]
            if kind == "soak":
                base["restored"] = res.get("restored")
                base["mem_before_soak"] = fnum(res.get("before_mem_mb"))
                base["mem_before_H"] = fnum(res.get("beforeH_mem_mb"))
                base["mem_after_H"] = fnum(res.get("after_mem_mb"))
                base["pass"] = ok and res.get("restored") == "yes"
            out[kind].append(base)
        elif kind == "terrain":
            probes = x.get("probes", [])
            rows = [so for so in shot_out if so["case"] == c["name"]]
            imp = [s.get("impact") for s in cs if s.get("impact") and s["impact"] != [0, 0, 0]]
            first = [p[2] for p in imp[:20]]
            last = [p[2] for p in imp[-20:]]
            ground = "dist" not in str(res)
            p0 = probes[0] if probes else None
            depth = None
            if p0 is not None and len(probes) > 1:
                valid = [p for p in probes if p > -1e5]
                if valid:
                    # ground: z drops; berm: distance along the line of fire grows
                    depth = (p0 - min(valid)) if c["name"] == "ter_ground" else (max(valid) - p0)
            base.update({"probes": probes, "crater_depth_cm": r1(depth), "impact_z_first20": r1(statistics.mean(first)) if first else None,
                         "impact_z_last20": r1(statistics.mean(last)) if last else None, "gt_peak": st([so["gt_peak"] for so in rows]),
                         "shots": len(cs), "blasts": len(x.get("blast_frames", [])), "outcomes": {}})
            for so in rows:
                base["outcomes"][so["outcome"]] = base["outcomes"].get(so["outcome"], 0) + 1
            out[kind].append(base)
        else:   # coverage
            rows = [so for so in shot_out if so["case"] == c["name"]]
            base.update({"shots": len(cs), "gt_peak": st([so["gt_peak"] for so in rows]), "geo": {}, "outcomes": {}})
            for so in rows:
                base["outcomes"][so["outcome"]] = base["outcomes"].get(so["outcome"], 0) + 1
                g = so.get("geo_what") or "none"
                base["geo"][g] = base["geo"].get(g, 0) + 1
            tb, ta = fnum(res.get("probe_top_before")), fnum(res.get("probe_top_after"))
            base["top_drop_cm"] = r1(tb - ta) if tb is not None and ta is not None else None
            out["coverage"].append(base)
    return out


def print_report(w3):
    for r in w3["recursion"]:
        if r.get("skipped"):
            print("REC %-12s SKIPPED %s" % (r["name"], r.get("note", "")))
            continue
        print("REC %-12s %s depth %s (need %d) promoteCm %s unhittable %d misses %d | GT peak p50 %s max %s | worker p50 %s max %s" % (
            r["name"], "PASS" if r["pass"] else "FAIL", "n/a" if r["depth"] is None else r["depth"], r["need_depth"], r["promoteCm"], r["unhittable_max"], r.get("misses", 0), r["gt_peak"].get("p50"),
            r["gt_peak"].get("max"), r["worker"].get("p50"), r["worker"].get("max")))
        for row in r["rows"]:
            print("    g%-2d d%-2s%s %-4s r %5.1f ext %5.1f tris %6s %s pieces %3s->%-3s %-10s geo %-8s gt %5s pipe %5s wk %6s %-6s %s" % (
                row["gen"], row["depth"], "~" if row["depth_est"] else " ", row["gun"], row["r"] or 0, row["ext"] or 0, row["tris"], "sim" if row["sim"] else "st ",
                row["before"], row["after"], row["outcome"], row["geo"], row["gt_peak"], row["pipe_gt"], row["worker"], row["kind"][:6], row["piece"][:40]))
        for f in r["fails"][:6]:
            print("    FAIL", f)
    for r in w3["sustained"] + w3["soak"]:
        if r.get("skipped"):
            print("%s %s SKIPPED %s" % (r["kind"].upper()[:3], r["name"], r.get("note", "")))
            continue
        print("%s %-10s %s | %s shots %s blasts %.0f s | FPS avg %s 1%%low %s p01 %s | wall p50/p90/p99 %s/%s/%s | GT %s/%s/%s RT %s/%s/%s GPU %s/%s/%s | worst %s, >50ms (no blast) %d (%s within 5 s after a blast) | level min %s budget min %s | pieces max %s end %s awake max %s | mem %s->%s max %s drift %s MB%s" % (
            r["kind"].upper()[:3], r["name"], "PASS" if r["pass"] else "FAIL", r["shots"], r["blasts"], r["secs"] or 0, r["fps_avg"], r["fps_low1"], r["fps_p01"],
            r["wall"].get("p50"), r["wall"].get("p90"), r["wall"].get("p99"), r["gt"].get("p50"), r["gt"].get("p90"), r["gt"].get("p99"), r["rt"].get("p50"),
            r["rt"].get("p90"), r["rt"].get("p99"), r["gpu"].get("p50"), r["gpu"].get("p90"), r["gpu"].get("p99"), r["worst_frame"], r["over50"], r.get("over50_postblast5s", "-"), r["level_min"],
            r["budget_min"], r["pieces_max"], r["pieces_end"], r["awake_max"], r["mem_start"], r["mem_end"], r["mem_max"], r["mem_drift_after30"],
            (" | restored %s | working set MB: start %s, before key H %s, after key H %s" % (r.get("restored"), r.get("mem_before_soak"), r.get("mem_before_H"), r.get("mem_after_H")))
            if r["kind"] == "soak" else ""))
        if r.get("core_stats"):
            print("    CORE: " + " ".join("%s max %d end %d" % (k, v["max"], v["end"]) for k, v in sorted(r["core_stats"].items())))
        if r.get("level_timeline") and len(r["level_timeline"]) > 1:
            print("    levels (t, gpu, cpu, budget%%): %s" % " ".join("%s:%s/%s/%s" % tuple(x) for x in r["level_timeline"][:20]))
    for r in w3.get("govtest", []):
        print("GOV %s: scalability switch cost (worst frame in the 3 s after / median before / median after, ms)" % r["name"])
        for s in r.get("steps", []):
            print("    %-34s worst %7s (rt %7s gt %6s gpu %6s) >100ms %2d | before %5s after %5s" % (s["cmd"][:34], s["worst_ms"], s["worst_rt"], s["worst_gt"], s["worst_gpu"],
                                                                                         s["over100"], s["base_ms"], s["after_ms"]))
    for r in w3["terrain"]:
        if r.get("skipped"):
            print("TER %s SKIPPED %s" % (r["name"], r.get("note", "")))
            continue
        print("TER %-10s crater %s cm | probes %s | impact z first20 %s last20 %s | GT peak p50 %s p99 %s max %s | %s" % (
            r["name"], r["crater_depth_cm"], ",".join("%.0f" % p for p in r["probes"]), r["impact_z_first20"], r["impact_z_last20"], r["gt_peak"].get("p50"),
            r["gt_peak"].get("p99"), r["gt_peak"].get("max"), r["outcomes"]))
    for r in w3["coverage"]:
        if r.get("skipped"):
            print("COV %s SKIPPED %s" % (r["name"], r.get("note", "")))
            continue
        print("COV %-10s shots %d | geo %s | outcomes %s | top drop %s cm | GT peak p50 %s max %s | %s" % (
            r["name"], r["shots"], r["geo"], r["outcomes"], r["top_drop_cm"], r["gt_peak"].get("p50"), r["gt_peak"].get("max"),
            {k: v for k, v in r["res"].items() if k.startswith(("census", "before", "after"))}))


def one_line(w3):
    parts = []
    rec = [r for r in w3["recursion"] if not r.get("skipped")]
    if rec:
        parts.append("rec %d/%d pass (%s)" % (sum(1 for r in rec if r["pass"]), len(rec), ",".join("%s d%s" % (r["name"][4:], "?" if r["depth"] is None else r["depth"]) for r in rec)))
    for r in w3["sustained"]:
        if not r.get("skipped"):
            parts.append("sus %s: FPS %s 1%%low %s, >50ms %d, lvl min %s, mem drift %s" % ("PASS" if r["pass"] else "FAIL", r["fps_avg"], r["fps_low1"], r["over50"],
                                                                                       r["level_min"], r["mem_drift_after30"]))
    for r in w3["terrain"]:
        if not r.get("skipped"):
            parts.append("%s crater %s cm" % (r["name"], r["crater_depth_cm"]))
    for r in w3["soak"]:
        if not r.get("skipped"):
            parts.append("soak %s restored %s 1%%low %s" % ("PASS" if r["pass"] else "FAIL", r.get("restored"), r["fps_low1"]))
    return " | ".join(parts)
