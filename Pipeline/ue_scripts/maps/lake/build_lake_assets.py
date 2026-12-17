# W14 LAKE step 2 (ue-py-gpu): terrain textures, texture arrays (layer 7 = beach sand) and the landscape material.
#   /Game/BRMaps/Lake/Terrain/Textures/T_Lake_{splat,s2}_{near,mid,far}, T_Lake_env_near, T_Lake_canopy, Slices/T_Lake_{alb,nrao}_7
#   /Game/BRMaps/Lake/Terrain/TA_Lake_AlbedoH, TA_Lake_NRAO   (slices 0-6 = Range_Main's terrain layers, read-only)
#   /Game/BRMaps/Lake/Terrain/M_BRTerrain_Landscape_Lake = duplicate of /Game/BRTerrain/M_BRTerrain_Landscape whose Custom nodes
#       are re-framed for Campaign_Lake (hlsl_lake.py: splat rects, paths, track, parking, sand, grass rect, dig-mask frames)
#   MI_M_BRTerrain_Landscape_Lake_Near / _Far (IsFar 0 / 1: no landscape grass on the far landscape)
# The names keep "M_BRTerrain_Landscape" (terrain.json content.landscapeMaterialKey) so the dig accepts them.
import sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/lake")
import importlib, lakelib, hlsl_lake
importlib.reload(lakelib); importlib.reload(hlsl_lake)
from lakelib import *

TEX = TERR + "/Textures"
for d in (LAKE, TERR, TEX, TEX + "/Slices"):
    ensure_dir(d)
M = meta()

# ---------------------------------------------------------------- data textures
tx = {}
for n in ("splat_near", "s2_near", "splat_mid", "s2_mid", "splat_far", "env_near", "canopy"):
    tx[n] = import_tex("%s/%s.png" % (DATA, n), TEX, "T_Lake_" + n, False, True)
s2_far = tx["s2_mid"]   # the shader has no far s2 (S2 far = 0 outside the mid rect)
L("LAKE textures %s" % sorted(tx))

# ---------------------------------------------------------------- texture arrays: Range_Main layers 0-6 + sand as 7
alb7 = import_tex(DATA + "/alb_7.png", TEX + "/Slices", "T_Lake_alb_7", True, False)
nrao7 = import_tex(DATA + "/nrao_7.png", TEX + "/Slices", "T_Lake_nrao_7", False, False)
for t_ in (alb7, nrao7):
    t_.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
alb = [unreal.load_asset("/Game/Range/Terrain/Textures/Slices/T_alb_%d" % i) for i in range(7)] + [alb7]
nrao = [unreal.load_asset("/Game/Range/Terrain/Textures/Slices/T_nrao_%d" % i) for i in range(7)] + [nrao7]
lib = unreal.RangeTerrainEditorLibrary
ta_alb = lib.create_texture_array(alb, TERR + "/TA_Lake_AlbedoH", True, False)
ta_nrao = lib.create_texture_array(nrao, TERR + "/TA_Lake_NRAO", False, True)
L("LAKE arrays %s %s" % (ta_alb, ta_nrao))
assert ta_alb and ta_nrao

# ---------------------------------------------------------------- landscape material + dig patch material
TEXMAP = {"Tex_Alb": ta_alb, "Tex_Nrao": ta_nrao, "Tex_SN": tx["splat_near"], "Tex_SM": tx["splat_mid"], "Tex_SF": tx["splat_far"],
          "Tex_S2N": tx["s2_near"], "Tex_S2M": tx["s2_mid"], "Tex_Can": tx["canopy"], "Tex_Env": tx["env_near"]}


def lake_material(src, dst, need):
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    m = eal.duplicate_asset(src, dst)
    assert m, "duplicate failed " + dst
    m = unreal.load_asset(dst)
    nodes = {}
    kinds = {}
    for e in material_expressions(m):
        if isinstance(e, unreal.MaterialExpressionCustom):
            k = hlsl_lake.kind_of(e.get_editor_property("description"))
            if not k:
                L("LAKE %s: custom node kept: %s" % (dst, e.get_editor_property("description"))); continue
            code, log = hlsl_lake.lakeify(e.get_editor_property("code"), k, M)
            e.set_editor_property("code", code)
            kinds[k] = kinds.get(k, 0) + 1
            nodes[k] = e
            L("LAKE %s custom %s: %s" % (dst, k, log))
        elif isinstance(e, unreal.MaterialExpressionTextureObjectParameter):
            pn = str(e.get_editor_property("parameter_name"))
            if pn in TEXMAP:
                e.set_editor_property("texture", TEXMAP[pn])
            else:
                L("LAKE WARN %s texture param %s kept" % (dst, pn))
    for k in need:
        assert kinds.get(k) == 1, (dst, kinds)
    return m, nodes


for p in (TERR + "/MI_M_BRTerrain_Landscape_Lake_Near", TERR + "/MI_M_BRTerrain_Landscape_Lake_Far"):
    if eal.does_asset_exist(p):
        eal.delete_asset(p)
DST = TERR + "/M_BRTerrain_Landscape_Lake"
m, nodes = lake_material("/Game/BRTerrain/M_BRTerrain_Landscape", DST, ("main", "grass", "dig"))
# IsFar -> the grass node's HoleMat input (1 = no landscape grass)
isfar = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -2600, 2400)
isfar.set_editor_property("parameter_name", "IsFar")
isfar.set_editor_property("default_value", 0.0)
ok = MEL.connect_material_expressions(isfar, "", nodes["grass"], "HoleMat")
L("LAKE IsFar -> HoleMat %s" % ok)
MEL.recompile_material(m)
save(m)
st = MEL.get_statistics(m)
L("LAKE material %s ps=%s samplers=%s" % (DST, st.num_pixel_shader_instructions, st.num_samplers))
mp, _ = lake_material("/Game/BRTerrain/M_BRTerrain_Patch", TERR + "/M_BRTerrain_Patch_Lake", ("main",))
MEL.recompile_material(mp)
save(mp)
L("LAKE patch material %s" % mp.get_path_name())


def mi(name, far):
    a = AT.create_asset(name, TERR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(a, m)
    MEL.set_material_instance_scalar_parameter_value(a, "IsFar", 1.0 if far else 0.0)
    save(a)
    return a


mi_near = mi("MI_M_BRTerrain_Landscape_Lake_Near", False)
mi_far = mi("MI_M_BRTerrain_Landscape_Lake_Far", True)
lib.finish_all_compilation()
for t_ in list(tx.values()) + [alb7, nrao7, ta_alb, ta_nrao]:
    save(t_)
L("LAKE_ASSETS_DONE")
