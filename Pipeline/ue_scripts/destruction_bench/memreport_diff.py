#!/usr/bin/env python3
"""memreport diff (agent QA): what holds memory between snapshots (soak start / before key H / after key H).

usage: memreport_diff.py A.memreport B.memreport [C.memreport] [--top 30]
Parses the "obj list" class table (Class, Count, NumKB, MaxKB, ResExcKB ...), the process memory lines and the RHI / texture
totals, prints the largest per-class growth A->B, B->C and A->C with the owning area (by class name)."""
import re
import sys

AREA = [("CORE (pieces / records)", ("DynamicMesh", "BodySetup", "DynamicMeshComponent", "ChaosPhysicalMaterial")),
        ("physics", ("Chaos", "Physics", "Aggregate", "Convex", "TriMesh", "HeightField")),
        ("FX", ("Niagara", "Particle", "Decal", "FxSubsystem")),
        ("materials", ("MaterialInstance", "Material")),
        ("ISM / foliage", ("InstancedStaticMesh", "Foliage", "HierarchicalInstanced")),
        ("textures / RT", ("Texture", "RenderTarget")),
        ("BOOM", ("Boom", "Melon")),
        ("TERRAIN", ("Terrain", "Landscape")),
        ("COVERAGE", ("Coverage",))]


def area(c):
    for a, ks in AREA:
        if any(k.lower() in c.lower() for k in ks):
            return a
    return "other"


def sections(txt):
    out = {}
    for m in re.finditer(r'MemReport: Begin command "([^"]+)"\n(.*?)MemReport: End command', txt, re.S):
        out.setdefault(m.group(1), m.group(2))
    return out


def parse(path):
    txt = open(path, errors="replace").read()
    sec = sections(txt)
    cls = {}
    for m in re.finditer(r"^\s*(\S+)\s+(\d+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s*$",
                         sec.get("obj list -resourcesizesort", ""), re.M):
        cls[m.group(1)] = (int(m.group(2)), float(m.group(3)), float(m.group(5)))   # count, NumKB, ResExcKB
    stats = {}
    for key in ("Mem FromReport", "rhi.DumpMemory"):
        for m in re.finditer(r"^\s*([\d.]+)MB\s+-\s+(.+?)\s+-\s+(STAT_\w+|MCR_\w+)\s+-\s+STATGROUP_(\w+)", sec.get(key, ""), re.M):
            stats["%s [%s]" % (m.group(2), m.group(4))] = float(m.group(1))
    rtp = re.findall(r"([\d.]+)\s*MB", sec.get("r.DumpRenderTargetPoolMemory", ""))
    proc = re.findall(r"Process Physical Memory:\s*([\d.]+)\s*MB used", txt)
    return {"classes": cls, "stats": stats, "rtpool": rtp[-1] if rtp else None, "proc_mb": float(proc[0]) if proc else None,
            "counted": sec.get("LogCountedInstances", ""), "actors": sec.get("ListSpawnedActors", "")}


def diff(a, b, top, title):
    print("== %s: process %s -> %s MB, RT pool %s -> %s MB" % (title, a["proc_mb"], b["proc_mb"], a["rtpool"], b["rtpool"]))
    rows = []
    for c in set(a["classes"]) | set(b["classes"]):
        ca, na, ra = a["classes"].get(c, (0, 0.0, 0.0))
        cb, nb, rb = b["classes"].get(c, (0, 0.0, 0.0))
        d = (nb + rb) - (na + ra)
        rows.append((d, c, cb - ca, (nb + rb) / 1024.0, ca, cb))
    rows.sort(key=lambda r: -abs(r[0]))
    print("  UObjects (obj list: NumKB + ResExcKB)")
    print("  %-46s %-24s %9s %8s %8s %9s" % ("class", "area", "dMB", "count A", "count B", "now MB"))
    for d, c, dc, now, ca, cb in rows[:top]:
        if abs(d) < 1024 and abs(dc) < 50:
            continue
        print("  %-46s %-24s %9.1f %8d %8d %9.1f" % (c[:46], area(c), d / 1024.0, ca, cb, now))
    print("  stats (stat memory / rhi.DumpMemory)")
    srows = sorted(((b["stats"].get(k, 0.0) - a["stats"].get(k, 0.0), k) for k in set(a["stats"]) | set(b["stats"])), key=lambda r: -abs(r[0]))
    for d, k in srows[:top]:
        if abs(d) < 4.0:
            break
        print("  %-70s %9.1f MB  (now %.1f)" % (k[:70], d, b["stats"].get(k, 0.0)))


def main():
    args = sys.argv[1:]
    files = [x for i, x in enumerate(args) if not x.startswith("--") and not (i > 0 and args[i - 1] == "--top")]
    top = int(sys.argv[sys.argv.index("--top") + 1]) if "--top" in sys.argv else 30
    reps = [parse(f) for f in files[:3]]
    if "--llm" in sys.argv:
        # live heap next to the working set: FMalloc used = FMalloc (LLMPlatform) - FMalloc Unused (LLMFULL)
        names = ["start", "before key H", "after key H"]
        def g(r, k):
            return r["stats"].get(k)
        rows = []
        for i, r in enumerate(reps):
            fm, un = g(r, "FMalloc [LLMPlatform]"), g(r, "FMalloc Unused [LLMFULL]")
            rows.append((names[i] if i < 3 else str(i), g(r, "WorkingSetSize [LLMFULL]"), (fm - un) if fm is not None and un is not None else None, un,
                         g(r, "Textures [LLMFULL]"), g(r, "Physics [LLMFULL]"), g(r, "ChaosAcceleration [LLMFULL]")))
        for n, ws, used, un, tx, ph, ca in rows:
            print("LLM %-13s WS %s MB | live FMalloc used %s MB | FMalloc unused %s | Textures %s | Physics %s | ChaosAcceleration %s" % (
                n, ws, round(used, 1) if used is not None else None, un, tx, ph, ca))
        if len(rows) == 3 and rows[0][2] is not None and rows[2][2] is not None:
            print("LLM delta after H - start: WS %+.0f MB, live heap %+.0f MB" % ((rows[2][1] or 0) - (rows[0][1] or 0), rows[2][2] - rows[0][2]))
    if len(reps) >= 2:
        diff(reps[0], reps[1], top, "start -> before key H")
    if len(reps) == 3:
        diff(reps[1], reps[2], top, "before key H -> after key H")
        diff(reps[0], reps[2], top, "start -> after key H (what key H does not give back)")


if __name__ == "__main__":
    main()
