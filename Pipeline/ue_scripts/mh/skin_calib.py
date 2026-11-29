# W9 MHGEN: pick the MetaHuman skin tone (u, v) of each variant so the synthesized face albedo in the neck band just above
# the BR seam matches the BR body's albedo at the neck (src/<v>/head_skin.json neck_albedo; BR skin MIs use Tint = 1).
# Needs "MetaHuman Creator Core Data" (texture synthesis). Grid 5x5 then two refinements; writes out/skin_<v>.json and
# commits the best settings (+ face_texture_index from mh_spec) to the character. args: out/args_skin.json {"variants": [...]}
import sys, json, os, math
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore
from mhlib import note, step, guard

A = json.load(open(os.path.join(mhcore.OUT, "args_skin.json")))
SPEC = json.load(open(os.path.join(mhcore.MH, "mh_spec.json")))
S = mhlib.sub()
GS = unreal.GeometryScript_AssetUtils
Q = unreal.GeometryScript_MeshQueries
L = unreal.GeometryScript_List


def _pick(r, typ):
    if isinstance(r, typ):
        return r
    for x in (r if isinstance(r, tuple) else ()):
        if isinstance(x, typ):
            return x
    raise TypeError(typ.__name__)


def neck_band_uvs(ch, seam):
    """UVs (UV0) of face-mesh vertices 1-4 cm above the BR ring, front and sides (not under the jaw shadow)."""
    actor = S.spawn_meta_human_actor(ch, True)
    face = None
    for c in actor.get_components_by_class(unreal.SkeletalMeshComponent):
        skm = c.get_skeletal_mesh_asset()
        if skm and c.get_num_bones() > 500:
            face = skm
    dm = unreal.DynamicMesh()
    rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = 0
    dm = _pick(GS.copy_mesh_from_skeletal_mesh(face, dm, unreal.GeometryScriptCopyMeshFromAssetOptions(), rl), unreal.DynamicMesh)
    P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(_pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
    uvr = unreal.GeometryScript_UVs.get_mesh_per_vertex_u_vs(dm, 0)
    U = L.convert_uv_list_to_array(_pick(uvr, unreal.GeometryScriptUVList))
    actor.destroy_actor()
    c = seam["center"]; n = seam["normal"]
    sel = []
    for i, p in enumerate(P[:24049]):
        h = sum((p[j] - c[j]) * n[j] for j in range(3))
        if 1.0 <= h <= 4.0:
            sel.append(U[i])
    return sel


def srgb(l):
    return [12.92 * x if x <= 0.0031308 else 1.055 * (x ** (1 / 2.4)) - 0.055 for x in l]


def lab(rgb_lin):  # D65 CIELAB from linear sRGB
    r, g, b = rgb_lin
    X = 0.4124 * r + 0.3576 * g + 0.1805 * b; Y = 0.2126 * r + 0.7152 * g + 0.0722 * b; Z = 0.0193 * r + 0.1192 * g + 0.9505 * b
    def f(t): return t ** (1 / 3) if t > 0.008856 else 7.787 * t + 16 / 116
    fx, fy, fz = f(X / 0.9505), f(Y), f(Z / 1.089)
    return [116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)]


def measure(ch, uvs, u, v, base):
    ss = ch.get_editor_property("skin_settings")
    sk = ss.skin; sk.u = u; sk.v = v; sk.face_texture_index = base["face_texture_index"]; ss.skin = sk
    S.commit_skin_settings(ch, ss)
    texs = ch.get_editor_property("synthesized_face_textures")
    tex = None
    for k, t in texs.items():
        if "BASECOLOR" == str(k).split(".")[-1].split(":")[0].strip("<> ").upper() or str(k).upper().endswith("BASECOLOR: 0>"):
            tex = t
    if tex is None:
        tex = list(texs.values())[0] if texs else None
    if tex is None:
        return None
    ul = L.convert_array_to_uv_list(uvs)
    r = unreal.GeometryScript_TextureUtils.sample_texture2d_at_uv_positions(ul, tex, unreal.GeometryScriptTextureSamplingOptions())
    cl = L.convert_color_list_to_array(_pick(r, unreal.GeometryScriptColorList))
    m = [sum(getattr(x, ch_) for x in cl) / len(cl) for ch_ in ("r", "g", "b")]
    return m


for v in A["variants"]:
    mhlib.set_result_file("skin_%s.txt" % v)
    seam = json.load(open(os.path.join(mhcore.MH, "src", v, "seam.json")))
    target_lin = seam["neck_albedo"]["linear"]
    tl = lab(target_lin)
    sp = SPEC["variants"][v]
    base = {"face_texture_index": sp.get("skin", {}).get("face_texture_index", 0)}
    ch = unreal.load_asset("/Game/BRHumanMH/%s/MHC_%s" % (v, v))
    if not S.try_add_object_to_edit(ch):
        note("cannot edit"); continue
    try:
        uvs = neck_band_uvs(ch, seam)
        note("band uvs", n=len(uvs), target_lin=target_lin, target_lab=tl)
        tried = {}

        def ev(u, w):
            key = (round(u, 3), round(w, 3))
            if key not in tried:
                m = measure(ch, uvs, key[0], key[1], base)
                d = math.dist(lab(m), tl) if m else 1e9
                tried[key] = (d, m)
                note("try", u=key[0], v=key[1], lin=m, dE=round(d, 2))
            return tried[key][0]
        grid = [0.1, 0.3, 0.5, 0.7, 0.9]
        best = min(((u, w) for u in grid for w in grid), key=lambda k: ev(*k))
        for stp in (0.1, 0.05, 0.025):
            cands = [(min(1, max(0, best[0] + du * stp)), min(1, max(0, best[1] + dv * stp))) for du in (-1, 0, 1) for dv in (-1, 0, 1)]
            best = min(cands, key=lambda k: ev(*k))
        d, m = tried[(round(best[0], 3), round(best[1], 3))]
        note("BEST", u=best[0], v=best[1], dE=round(d, 2), lin=m)
        mhlib.dump_json("skin_%s.json" % v, {"u": best[0], "v": best[1], "dE76": d, "mh_lin": m, "br_lin": target_lin,
                                             "tries": [[k[0], k[1], t[0]] for k, t in tried.items()]})
        measure(ch, uvs, best[0], best[1], base)
        unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
    finally:
        S.remove_object_to_edit(ch)
note("DONE")
