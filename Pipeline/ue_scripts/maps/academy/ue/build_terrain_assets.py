# W14 ACADEMY step 2a (ue-py-gpu): terrain data textures + the map's own landscape / patch materials under /Game/BRMaps/Academy/Terrain.
#   T_ACA_SN/SM/SF/S2N/S2M (splats), T_ACA_Can (canopy), T_ACA_Env (near env mask: wetness / wear / ruts / long grass)
#   M_BRTerrain_Landscape_Academy  duplicate of /Game/BRTerrain/M_BRTerrain_Landscape, Custom nodes re-framed by hlsl_academy.py
#                                  (contract 5 amendment 14:10; the name keeps the dig key "M_BRTerrain_Landscape"); texture
#                                  objects -> Academy splats (the albedo / NRAO arrays stay Range_Main's, read-only)
#   M_BRTerrain_Patch_Academy      duplicate of /Game/BRTerrain/M_BRTerrain_Patch, same edits (profile terrain.patchMaterial)
#   MI_M_BRTerrain_Landscape_Academy      parent M_BRTerrain_Landscape_Academy (near + far landscape)
#   MI_M_BRTerrain_LandscapeHole_Academy  parent /Game/BRTerrain/M_BRTerrain_LandscapeHole: only the far landscape's ONE hole
#                                  component uses it, and that component is entirely hole (= the near rect) -> never visible
#   MI_ACA_Berm                           parent /Game/Range/Materials/MI_RangeBerm (static berm meshes, same look)
import importlib, json, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy")
import acalib as K
import hlsl_academy as H
importlib.reload(H)
import unreal
from acalib import L, eal, MEL

T = K.ASSETS + "/Terrain"
tex = {}
for key, fn in (("SN", "splat_near"), ("SM", "splat_mid"), ("SF", "splat_far"), ("S2N", "splat2_near"), ("S2M", "splat2_mid"),
                ("Can", "canopy"), ("Env", "envmask")):
    tex[key] = K.import_tex(K.DATA + "/%s.png" % fn, T, "T_ACA_" + key, data=True)
    L("ACA tex %s %s" % (key, tex[key].get_path_name()))
TEXMAP = {"Tex_" + k: v for k, v in tex.items()}
META = H.mask_meta()


def expressions(m):
    if hasattr(MEL, "get_material_expressions"):
        return list(MEL.get_material_expressions(m))
    return list(m.get_editor_property("expressions"))


def academy_material(src, dst, need):
    assert K.owned(dst)
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    assert eal.duplicate_asset(src, dst), "duplicate failed " + dst
    m = unreal.load_asset(dst)
    kinds = {}
    for e in expressions(m):
        if isinstance(e, unreal.MaterialExpressionCustom):
            k = H.kind_of(e.get_editor_property("description"))
            if not k:
                L("ACA %s custom node kept: %s" % (dst, e.get_editor_property("description"))); continue
            code, log = H.academify(e.get_editor_property("code"), k, META)
            e.set_editor_property("code", code)
            kinds[k] = kinds.get(k, 0) + 1
            L("ACA %s custom %s: %s" % (dst, k, log))
        elif isinstance(e, unreal.MaterialExpressionTextureObjectParameter):
            pn = str(e.get_editor_property("parameter_name"))
            if pn in TEXMAP:
                e.set_editor_property("texture", TEXMAP[pn])
            else:
                L("ACA %s texture param %s kept (%s)" % (dst, pn, e.get_editor_property("texture").get_path_name()))
    for k in need:
        assert kinds.get(k) == 1, (dst, kinds)
    MEL.recompile_material(m)
    K.save_asset(m)
    st = MEL.get_statistics(m)
    L("ACA material %s ps=%s samplers=%s" % (dst, st.num_pixel_shader_instructions, st.num_samplers))
    return m


for n in ("MI_M_BRTerrain_Landscape_Academy",):
    if eal.does_asset_exist(T + "/" + n):
        eal.delete_asset(T + "/" + n)
    K._cache.pop(T + "/" + n, None)
m_land = academy_material("/Game/BRTerrain/M_BRTerrain_Landscape", T + "/M_BRTerrain_Landscape_Academy", ("main", "grass", "dig"))
m_patch = academy_material("/Game/BRTerrain/M_BRTerrain_Patch", T + "/M_BRTerrain_Patch_Academy", ("main",))
K.make_mi("MI_M_BRTerrain_Landscape_Academy", m_land, T, textures=TEXMAP)
K.make_mi("MI_M_BRTerrain_LandscapeHole_Academy", "/Game/BRTerrain/M_BRTerrain_LandscapeHole", T, textures=TEXMAP)
K.make_mi("MI_ACA_Berm", "/Game/Range/Materials/MI_RangeBerm", T, textures=TEXMAP)
try:
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
except Exception as ex:
    L("ACA finish_all_compilation: %s" % ex)
L("ACA_TERRAIN_ASSETS_DONE")
