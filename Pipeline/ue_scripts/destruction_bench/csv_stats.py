#!/usr/bin/env python3
"""CSV-profiler summary (agent QA): frame / game / render / GPU and the game thread's wait for Chaos (EventWait/EndPhysics).
usage: csv_stats.py <Profile.csv> [--json out.json]"""
import csv
import json
import math
import sys


def pct(a, p):
    a = sorted(a)
    if not a:
        return None
    k = max(0, min(len(a) - 1, int(math.ceil(p / 100.0 * len(a))) - 1))
    return round(a[k], 2)


rows = list(csv.reader(open(sys.argv[1], errors="replace")))
# UE CSV: first column = EVENTS (often empty); with [HasHeaderRowAtEnd] the FULL header is the row before the metadata row
# (the top header only has the stats known at the start; later rows can be longer)
if rows and rows[-1] and rows[-1][0] == "[HasHeaderRowAtEnd]":
    hdr = rows[-2]
    body = rows[1:-2]
else:
    hdr = rows[0]
    body = rows[1:]
data = [r for r in body if r and len(r) <= len(hdr) + 1 and not r[0].startswith("[")]


def col(name):
    if name not in hdr:
        return []
    i = hdr.index(name)
    out = []
    for r in data:
        try:
            out.append(float(r[i]))
        except (ValueError, IndexError):
            pass
    return out


res = {"frames": len(data)}
for n, k in (("FrameTime", "frame"), ("GameThreadTime", "game"), ("RenderThreadTime", "render"), ("GPUTime", "gpu"),
             ("Exclusive/GameThread/EventWait/EndPhysics", "physics_wait"), ("Exclusive/GameThread/Tickables", "tickables"),
             ("Exclusive/GameThread/EventWait", "event_wait")):
    a = col(n)
    if a:
        res[k] = {"mean": round(sum(a) / len(a), 2), "p50": pct(a, 50), "p90": pct(a, 90), "p99": pct(a, 99), "max": round(max(a), 2)}
print(json.dumps(res))
if "--json" in sys.argv:
    json.dump(res, open(sys.argv[sys.argv.index("--json") + 1], "w"), indent=1)
