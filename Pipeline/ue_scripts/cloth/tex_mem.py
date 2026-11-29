# W9 MHCLOTH: texture memory of /Game/BRHumanCloth from a game.log 'ListTextures' dump (max-allowed and currently resident KB).
#   python3 tex_mem.py <game.log>
import sys, re
rows = []
for ln in open(sys.argv[1], errors="ignore"):
    if "/Game/BRHumanCloth" not in ln or "KB" not in ln:
        continue
    kb = [float(x) for x in re.findall(r"\(([\d.]+) KB", ln)]
    name = re.search(r"(/Game/BRHumanCloth/\S+?)[, ]", ln)
    if kb and name:
        rows.append((name.group(1), kb[0], kb[1] if len(kb) > 1 else kb[0], "NO" in ln.split(name.group(1))[1][:12]))
grp = {}
for n, mx, cur, nostream in rows:
    g = n.split("/")[3]
    a = grp.setdefault(g, [0, 0.0, 0.0])
    a[0] += 1; a[1] += mx; a[2] += cur
tm = sum(r[1] for r in rows) / 1024; tc = sum(r[2] for r in rows) / 1024
for g, (n, mx, cur) in sorted(grp.items()):
    print("%-12s %3d textures  max %7.1f MB  resident %7.1f MB" % (g, n, mx / 1024, cur / 1024))
print("TOTAL        %3d textures  max %7.1f MB  resident %7.1f MB" % (len(rows), tm, tc))
