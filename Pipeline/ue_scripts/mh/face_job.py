# W9 MHGEN: per-variant finishing job in the FULL MHGen editor (ticks let texture synthesis / texture compiles finish).
#   mhgen_run.sh face_job.py --editor     args: out/args_face.json {"variants": [...], "stages": ["calib","grooms","rig","tex","build"], "opts": {}}
#   calib : grid search of the skin tone (u, v) so the synthesized face albedo in the neck band above the BR seam matches the
#           BR body's neck albedo (CIELAB dE76), + face_texture_index from mh_spec
#   grooms: hair / brows / beard / moustache / lashes / peach fuzz wardrobe items + hair colour
#   rig   : cloud auto-rig (JointsAndBlendShapes)      tex: 4K face texture sources (cloud) + local albedo synthesis
#   build : BuildMetaHuman (Optimized / High) into /Game/BRHumanMH/<v>/ (common /Game/BRHumanMH/Common)
import sys, json, os, math, time
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore, mhstages
from mhlib import note, step, guard

A = json.load(open(os.path.join(mhcore.OUT, "args_face.json")))
mhstages.OPTS.update(A.get("opts", {}))
S = mhstages.S
SPEC = mhstages.SPEC
GS = unreal.GeometryScript_AssetUtils
Q = unreal.GeometryScript_MeshQueries
L = unreal.GeometryScript_List


def _pick(r, typ):
    if isinstance(r, typ):
        return r
    for x in (r if isinstance(r, tuple) else ()):
        if isinstance(x, typ):
            return x
    return None


def lab(c):
    r, g, b = c
    X = 0.4124 * r + 0.3576 * g + 0.1805 * b; Y = 0.2126 * r + 0.7152 * g + 0.0722 * b; Z = 0.0193 * r + 0.1192 * g + 0.9505 * b
    f = lambda t: t ** (1 / 3) if t > 0.008856 else 7.787 * t + 16 / 116
    fx, fy, fz = f(X / 0.9505), f(Y), f(Z / 1.089)
    return [116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)]


def neck_band_uvs(ch, seam):
    actor = S.spawn_meta_human_actor(ch, True)
    face = None
    for c in actor.get_components_by_class(unreal.SkeletalMeshComponent):
        if c.get_num_bones() > 500:
            face = c.get_skeletal_mesh_asset()
    dm = unreal.DynamicMesh()
    rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = 0
    dm = _pick(GS.copy_mesh_from_skeletal_mesh(face, dm, unreal.GeometryScriptCopyMeshFromAssetOptions(), rl), unreal.DynamicMesh)
    P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(_pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
    U = L.convert_uv_list_to_array(_pick(unreal.GeometryScript_UVs.get_mesh_per_vertex_u_vs(dm, 0), unreal.GeometryScriptUVList))
    actor.destroy_actor()
    c = seam["center"]; n = seam["normal"]
    out = []
    for i, p in enumerate(P[:24049]):
        h = sum((p[j] - c[j]) * n[j] for j in range(3))
        if 1.0 <= h <= 4.0:
            out.append(U[i])
    return out


def region_uvs(ch, src):
    """UVs of face verts in wrinkle-prone regions (forehead, crow's feet, under-eye, nasolabial), BR frame (fitted face)."""
    actor = S.spawn_meta_human_actor(ch, True)
    face = None
    for c in actor.get_components_by_class(unreal.SkeletalMeshComponent):
        if c.get_num_bones() > 500:
            face = c.get_skeletal_mesh_asset()
    dm = unreal.DynamicMesh()
    rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = 0
    dm = _pick(GS.copy_mesh_from_skeletal_mesh(face, dm, unreal.GeometryScriptCopyMeshFromAssetOptions(), rl), unreal.DynamicMesh)
    P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(_pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
    U = L.convert_uv_list_to_array(_pick(unreal.GeometryScript_UVs.get_mesh_per_vertex_u_vs(dm, 0), unreal.GeometryScriptUVList))
    actor.destroy_actor()
    eL = src["eyes"]["L"]["center"]; eR = src["eyes"]["R"]["center"]
    cx = 0.5 * (eL[0] + eR[0]); ez = 0.5 * (eL[2] + eR[2]); ey = 0.5 * (eL[1] + eR[1])
    out = []
    for i, p in enumerate(P[:24049]):
        dx = abs(p[0] - cx); dz = p[2] - ez
        front = p[1] > ey - 1.0
        if not front:
            continue
        if (dx < 4.0 and 2.0 < dz < 6.0) or (4.2 < dx < 6.5 and -1.5 < dz < 1.0) or (1.5 < dx < 4.0 and -2.5 < dz < -1.2) or (2.0 < dx < 3.8 and -7.0 < dz < -4.0):
            out.append(U[i])
    return out


def texkey(ch, name):
    texs = ch.get_editor_property("synthesized_face_textures")
    for k, t in texs.items():
        if str(k).split(".")[-1].startswith(name + ":"):
            return t
    return None


def basecolor(ch):
    texs = ch.get_editor_property("synthesized_face_textures")
    for k, t in texs.items():
        if str(k).split(".")[-1].startswith("BASECOLOR:") or str(k).endswith("BASECOLOR: 0>"):
            return t
    return None


_RT = {}


def sample(tex, uvs, raw=False):
    """Mean linear colour of tex at uvs: draw the texture into a float render target (the sampler decodes sRGB), then
    sample the RT (GeometryScript reads RTs on the CPU; transient synthesized textures have no CPU source data)."""
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    RL = unreal.RenderingLibrary
    if "rt" not in _RT:
        _RT["rt"] = RL.create_render_target2d(world, 1024, 1024, unreal.TextureRenderTargetFormat.RTF_RGBA16F, unreal.LinearColor(0, 0, 0, 1), False)
    rt = _RT["rt"]
    r = RL.begin_draw_canvas_to_render_target(world, rt)
    canvas = r[0]; ctx = r[-1]
    canvas.draw_texture(tex, unreal.Vector2D(0, 0), unreal.Vector2D(1024, 1024), unreal.Vector2D(0, 0), unreal.Vector2D(1, 1),
                        unreal.LinearColor(1, 1, 1, 1), unreal.BlendMode.BLEND_OPAQUE, 0.0, unreal.Vector2D(0.5, 0.5))
    RL.end_draw_canvas_to_render_target(world, ctx)
    ul = L.convert_array_to_uv_list(uvs)
    res = unreal.GeometryScript_TextureUtils.sample_texture_render_target2d_at_uv_positions(ul, rt, unreal.GeometryScriptSampleTextureOptions())
    cl = _pick(res, unreal.GeometryScriptColorList)
    cs = L.convert_color_list_to_array(cl) if cl else []
    if not cs:
        # fallback: per-point readback
        cs = [RL.read_render_target_raw_uv(world, rt, u.x, u.y) for u in uvs[:200]]
    if not cs:
        return None
    if raw:
        return [[x.r, x.g, x.b] for x in cs]
    return [sum(getattr(x, a) for x in cs) / len(cs) for a in ("r", "g", "b")]


def job():
    for v in A["variants"]:
        mhlib.set_result_file("face_%s.txt" % v)
        sp = SPEC["variants"][v]
        seam = json.load(open(os.path.join(mhcore.MH, "src", v, "seam.json")))
        ch = unreal.load_asset("/Game/BRHumanMH/%s/MHC_%s" % (v, v))
        if ch is None or not S.try_add_object_to_edit(ch):
            note("cannot edit %s" % v); continue
        yield 1.0
        try:
            st = A["stages"]
            if "eyes" in st:
                step("eyes"); guard(mhstages.stage_eyes, ch, sp); guard(mhstages.stage_lashes, ch, sp); yield 1.0
            if "hf" in st:
                step("hf")
                src = mhcore.load_src(v)
                ruv = region_uvs(ch, src)
                scores = {}
                for idx in list(range(0, 153, 8)):
                    ss = ch.get_editor_property("skin_settings")
                    sk = ss.skin; sk.face_texture_index = idx; ss.skin = sk
                    S.commit_skin_settings(ch, ss)
                    vals = None
                    for _ in range(40):
                        yield 0.25
                        t = texkey(ch, "NORMAL")
                        if t is not None and t.blueprint_get_size_x() > 16:
                            vals = guard(sample, t, ruv, True)
                            if vals:
                                break
                    if not vals:
                        note("hf no sample", idx=idx); continue
                    import statistics
                    sc_ = statistics.pstdev([x[0] for x in vals]) + statistics.pstdev([x[1] for x in vals])
                    scores[idx] = sc_
                    note("hf try", idx=idx, score=round(sc_, 5))
                if scores:
                    age = sp["age"]
                    pct = min(0.92, max(0.08, (age - 20) / 45.0))  # 20 y -> 8th percentile, 58 y -> ~84th
                    order = sorted(scores, key=lambda k: scores[k])
                    pick = order[min(len(order) - 1, int(round(pct * (len(order) - 1))))]
                    sp.setdefault("skin", {})["face_texture_index"] = pick
                    note("HF pick", age=age, pct=round(pct, 2), idx=pick, score=round(scores[pick], 5), n=len(scores))
                    mhlib.dump_json("hf_%s.json" % v, {"pick": pick, "age": age, "scores": scores})
            if "calib" in st:
                step("calib")
                uvs = neck_band_uvs(ch, seam)
                tgt = seam["neck_albedo"]["linear"]; tl = lab(tgt)
                fti = sp.get("skin", {}).get("face_texture_index", 0)
                note("calib target", lin=tgt, lab=tl, uvs=len(uvs), face_texture_index=fti)
                tried = {}
                best = None
                grid = [(u, w) for u in (0.1, 0.3, 0.5, 0.7, 0.9) for w in (0.1, 0.3, 0.5, 0.7, 0.9)]
                queue = list(grid)
                refine = [0.1, 0.05, 0.025]
                while queue:
                    u, w = queue.pop(0)
                    key = (round(u, 3), round(w, 3))
                    if key in tried:
                        continue
                    ss = ch.get_editor_property("skin_settings")
                    sk = ss.skin; sk.u = key[0]; sk.v = key[1]; sk.face_texture_index = fti; ss.skin = sk
                    S.commit_skin_settings(ch, ss)
                    m = None
                    for _ in range(40):  # wait for the synthesis futures + texture
                        yield 0.25
                        t = basecolor(ch)
                        if t is not None and t.blueprint_get_size_x() > 16:
                            m = guard(sample, t, uvs)
                            if m:
                                break
                    if m is None and len(tried) < 2:
                        texs = ch.get_editor_property("synthesized_face_textures")
                        note("debug textures", items=[(str(k), t.get_name() if t else None, t.blueprint_get_size_x() if t else 0) for k, t in texs.items()])
                        t = basecolor(ch)
                        if t is not None:
                            r = guard(unreal.GeometryScript_TextureUtils.sample_texture2d_at_uv_positions, L.convert_array_to_uv_list(uvs[:3]), t, unreal.GeometryScriptSampleTextureOptions())
                            note("debug sample", r=str(r)[:400])
                    d = math.dist(lab(m), tl) if m else 1e9
                    tried[key] = (d, m)
                    note("try", u=key[0], v=key[1], lin=[round(x, 4) for x in m] if m else None, dE=round(d, 2))
                    if not queue and refine:
                        best = min(tried, key=lambda k: tried[k][0])
                        s_ = refine.pop(0)
                        queue = [(min(1, max(0, best[0] + a * s_)), min(1, max(0, best[1] + b * s_))) for a in (-1, 0, 1) for b in (-1, 0, 1)]
                best = min(tried, key=lambda k: tried[k][0])
                d, m = tried[best]
                note("BEST skin", u=best[0], v=best[1], dE=round(d, 2), mh_lin=m, br_lin=tgt)
                mhlib.dump_json("skin_%s.json" % v, {"u": best[0], "v": best[1], "dE76": d, "mh_lin": m, "br_lin": tgt,
                                                     "face_texture_index": fti, "tries": [[k[0], k[1], t_[0]] for k, t_ in tried.items()]})
                ss = ch.get_editor_property("skin_settings")
                sk = ss.skin; sk.u = best[0]; sk.v = best[1]; sk.face_texture_index = fti; ss.skin = sk
                fr = sp.get("freckles")
                if fr:
                    f_ = ss.freckles
                    f_.mask = getattr(unreal.MetaHumanCharacterFrecklesMask, fr["mask"])
                    for k in ("density", "strength", "saturation", "tone_shift"):
                        setattr(f_, k, fr[k])
                    ss.freckles = f_
                S.commit_skin_settings(ch, ss)
                yield 2.0
                unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
            if "grooms" in st:
                step("grooms"); guard(mhstages.stage_grooms, ch, sp); yield 2.0
                unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
            if "rig" in st:
                step("rig"); guard(mhstages.stage_rig, ch); yield 1.0
                unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
            if "tex" in st:
                step("tex")
                guard(mhstages.set_tex_resolutions, ch)
                yield 2.0
                guard(mhstages.stage_tex, ch)
                yield 5.0
                unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
            if "build" in st:
                step("build"); guard(mhstages.stage_build, ch, v); yield 5.0
                unreal.EditorAssetLibrary.save_directory("/Game/BRHumanMH/%s" % v, only_if_is_dirty=True, recursive=True)
                unreal.EditorAssetLibrary.save_directory("/Game/BRHumanMH/Common", only_if_is_dirty=True, recursive=True)
        finally:
            step(None)
            S.remove_object_to_edit(ch)
    note("DONE")


mhlib.set_result_file("face_job.txt")
note("face_job start", args=A)
mhlib.run_ticked(job, timeout_s=float(A.get("timeout_s", 5400)))
