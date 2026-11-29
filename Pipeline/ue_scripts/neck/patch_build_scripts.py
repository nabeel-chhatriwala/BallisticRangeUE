# W9 NECK patch for brh_post.py + build_variant.py (human/ = v1 set, human2/ = h set): patch.py <dir> <v1|v2> [outroot]
import sys, re
d, kind = sys.argv[1], sys.argv[2]
OUTROOT = sys.argv[3] if len(sys.argv) > 3 else None
p = f"{d}/brh_post.py"; s = open(p).read()
old_sig = 'def resolve_layers(layers, gap_garment=0.006, gap_skin=0.006, reach=0.04):'
assert old_sig in s
s = s.replace(old_sig, 'def resolve_layers(layers, gap_garment=0.006, gap_skin=0.006, reach=0.04, skin_guard=None):')
doc_end = '    an outer garment\'s open border (hems, cuffs, collars) are ignored so nothing dents just past a hem."""'
assert doc_end in s
s = s.replace(doc_end, doc_end[:-3] + '''
    skin_guard (W9 NECK 2026-11-29): {"region": set of skin vertex indices, "max_move": m, "min_dot": d}. A move of a skin
    vertex in the region counts as a real poke-through fix only when the garment face is roughly parallel to the skin
    (face normal . vertex normal >= min_dot), the vertex does not move outward along its own normal and the move is at most
    max_move. Any other move still happens here (so weights, sections, caps and position maps stay exactly as built
    before), but the vertex's pre-move position is recorded in skin_guard["natural"] and build_variant.py puts it back on
    the exported TORSO section (natural_twin / store_natural_delta / apply_natural_delta). Without that, neck skin next to
    a stand-up or folded collar (jacket lapel, roll neck, polo collar) is dragged up to the 4 cm reach onto the collar's
    back face and becomes the spike shards around the neck that the old BR head hid and a MetaHuman face does not.''' + '"""')
old_loop = """        for ii in range(oi):
            inner = layers[ii]
            gap = gap_skin if ii == 0 else gap_garment
            cnt = 0
            for v in inner.data.vertices:"""
assert old_loop in s
s = s.replace(old_loop, """        for ii in range(oi):
            inner = layers[ii]
            gap = gap_skin if ii == 0 else gap_garment
            cnt = 0
            guard = skin_guard if (ii == 0 and skin_guard is not None) else None
            if guard is not None:
                inner.data.update()
                vnrm = [v.normal.copy() for v in inner.data.vertices]
                nat = guard.setdefault("natural", {})
            for v in inner.data.vertices:""")
old_mv = """                if s > -gap:
                    v.co = loc - n * gap
                    cnt += 1"""
assert old_mv in s
s = s.replace(old_mv, """                if s > -gap:
                    new = loc - n * gap
                    if guard is not None and v.index in guard["region"]:
                        mv = new - v.co; vn = vnrm[v.index]
                        if (n.dot(vn) < guard.get("min_dot", 0.3) or mv.dot(vn) > 0.0005
                                or mv.length > guard.get("max_move", 0.01)):
                            nat.setdefault(v.index, v.co.copy())
                    v.co = new
                    cnt += 1""")
s += '''

# ------------------------------------------------------------------------------------------------ W9 NECK: natural neck skin
# resolve_layers(skin_guard=...) records the neck skin it dragged onto a collar; the TORSO section is exported with that
# skin back on the body surface (brh_natd = natural - built position, a generic point attribute that survives the join and
# the section split), while every other output (weights, sections, head, caps, severed parts, position maps, physics)
# stays exactly as built from the dragged layout.
NATD = "brh_natd"


def natural_twin(obj, skin_guard):
    """a temporary copy of obj (same modifiers) with the guarded skin at its natural position, or None. For the h set the
    twin is subdivided like obj so the natural positions of the subdivided surface are exact."""
    nat = skin_guard.get("natural", {}) if skin_guard else {}
    if not nat:
        return None
    tw = obj.copy(); tw.data = obj.data.copy(); tw.name = obj.name + "_nat"
    bpy.context.scene.collection.objects.link(tw)
    for i, co in nat.items():
        tw.data.vertices[i].co = co
    tw.data.update()
    return tw


def store_natural_delta(obj, twin):
    """brh_natd on obj = twin position - obj position (same vertex count / order). Removes the twin. Returns (n, max m)."""
    me = obj.data
    a = me.attributes.get(NATD) or me.attributes.new(NATD, "FLOAT_VECTOR", "POINT")
    n = 0; mx = 0.0
    if twin is not None:
        tv = twin.data.vertices
        assert len(tv) == len(me.vertices), "natural twin topology differs"
        for i, v in enumerate(me.vertices):
            dl = tv[i].co - v.co
            if dl.length > 1e-6:
                a.data[i].vector = dl; n += 1; mx = max(mx, dl.length)
            else:
                a.data[i].vector = (0.0, 0.0, 0.0)
        md = twin.data
        bpy.data.objects.remove(twin)
        bpy.data.meshes.remove(md)
    else:
        for i in range(len(me.vertices)):
            a.data[i].vector = (0.0, 0.0, 0.0)
    return n, mx


def apply_natural_delta(sec, ALL, fsec, sname="torso", other="head"):
    """move the vertices of section object `sec` by brh_natd and rebuild its custom normals from the natural geometry of
    ALL. Returns (moved verts, of them on the `other` section's boundary, max cm)."""
    me = sec.data
    if NATD not in me.attributes or "brh_orig" not in me.attributes:
        return 0, 0, 0.0
    nd = me.attributes[NATD].data; oi = me.attributes["brh_orig"].data
    sv = {}
    for p in ALL.data.polygons:
        for vi in p.vertices:
            sv.setdefault(vi, set()).add(fsec[p.index])
    shared = {vi for vi, ss in sv.items() if sname in ss and other in ss}
    moved = sh = 0; mx = 0.0
    for i, v in enumerate(me.vertices):
        dl = nd[i].vector
        if dl.length < 1e-7:
            continue
        v.co = v.co + dl; moved += 1; mx = max(mx, dl.length)
        sh += oi[i].value in shared
    me.update()
    if moved:
        tmp = ALL.data.copy()
        an = ALL.data.attributes[NATD].data
        for i, v in enumerate(tmp.vertices):
            v.co = v.co + an[i].vector
        tmp.update()
        VNn = [v.normal.copy() for v in tmp.vertices]
        bpy.data.meshes.remove(tmp)
        set_custom_normals_from(sec, "brh_orig", VNn)
    return moved, sh, mx * 100.0


def drop_attr(objs, name=NATD):
    for o in objs:
        if o is not None and o.type == "MESH" and name in o.data.attributes:
            o.data.attributes.remove(o.data.attributes[name])
'''
open(p, "w").write(s)

p = f"{d}/build_variant.py"; s = open(p).read()
if OUTROOT:
    s = re.sub(r'^OUTROOT = .*$', 'OUTROOT = "%s"' % OUTROOT, s, flags=re.M)
old = "lay = BP0.resolve_layers([bm] + order)"
assert old in s
s = s.replace(old, """# W9 NECK: layering moves of neck / collar skin (above the MakeHuman neck01 joint - 10 cm) that are no real poke-through
# fix (skin dragged onto a stand-up / folded collar) are undone on the exported torso only (brh_post skin_guard)
_zc = rig.data.bones["neck01"].head_local.z - 0.10
NECK_GUARD = {"region": {v.index for v in bm.data.vertices if v.co.z >= _zc}, "max_move": 0.01, "min_dot": 0.3}
lay = BP0.resolve_layers([bm] + order, skin_guard=NECK_GUARD)
_ntwin = BP0.natural_twin(bm, NECK_GUARD)
log("layering neck guard: %d of %d neck-region skin verts dragged onto a collar" % (len(NECK_GUARD.get("natural", {})), len(NECK_GUARD["region"])))""" +
("""
_nd = BP0.store_natural_delta(bm, _ntwin)
log("natural neck skin delta: %d verts, max %.1f cm" % (_nd[0], _nd[1] * 100))""" if kind == "v1" else ""))
if kind == "v2":
    old = "subdivide(bm, SUBDIV)\n"
    assert old in s
    s = s.replace(old, """subdivide(bm, SUBDIV)
if _ntwin is not None:
    subdivide(_ntwin, SUBDIV)   # W9 NECK: exact natural positions of the subdivided neck skin
_nd = BP0.store_natural_delta(bm, _ntwin)
log("natural neck skin delta: %d verts, max %.1f cm" % (_nd[0], _nd[1] * 100))
""", 1)
old = "K.to_centimetres(arm, [o for _, o in EXPORTS])"
assert old in s
s = s.replace(old, """# W9 NECK: the torso gets its natural neck skin back (brh_post.apply_natural_delta); everything else as built
_nr = BP.apply_natural_delta(FILES["torso"], ALL, fsec)
log("neck skin restored on the torso: %d verts (%d on the head ring), max %.1f cm" % _nr)
BP.drop_attr([o for _, o in EXPORTS] + [ALL])
K.to_centimetres(arm, [o for _, o in EXPORTS])""")
open(p, "w").write(s)
print("patched", d, kind)
