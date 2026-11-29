# Shared helpers for the ENV2 (environment detail round 2) UE scripts.
import math, unreal

L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MP = unreal.MaterialProperty
HERE = "C:/Users/confido_employee/ue_scripts/env2"
PH = "C:/Users/confido_employee/ue_assets_env2/polyhaven"
PACKED = "C:/Users/confido_employee/ue_assets_env2/packed"
ROOT = "/Game/Range/Content/Env2"
MAT = "/Game/Range/Materials"
SHOTS = "C:/Users/confido_employee/ue_shots/env2"
V = unreal.Vector


def g2u(x, y, z):
    """Godot metres -> UE cm (X = -z, Y = x, Z = y)."""
    return V(-z * 100.0, x * 100.0, y * 100.0)


def load(p):
    return eal.load_asset(p) if eal.does_asset_exist(p) else None


def editor_world(map_path="/Game/Maps/Range_Main"):
    unreal.EditorLoadingAndSavingUtils.load_map(map_path)
    w = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    unreal.GameplayStatics.flush_level_streaming(w)
    return w


def make_mi(name, parent, scalars=None, vectors=None, textures=None, folder=ROOT + "/MI", blend=None, two_sided=None, clip=None):
    path = folder + "/" + name
    mi = load(path)
    if mi is None:
        mi = AT.create_asset(name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent if not isinstance(parent, str) else load(parent))
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in (textures or {}).items():
        if v is not None:
            MEL.set_material_instance_texture_parameter_value(mi, k, v if not isinstance(v, str) else load(v))
    bpo = mi.get_editor_property("base_property_overrides")
    if blend is not None:
        bpo.set_editor_property("override_blend_mode", True)
        bpo.set_editor_property("blend_mode", blend)
    if clip is not None:
        bpo.set_editor_property("override_opacity_mask_clip_value", True)
        bpo.set_editor_property("opacity_mask_clip_value", clip)
    if two_sided is not None:
        bpo.set_editor_property("override_two_sided", True)
        bpo.set_editor_property("two_sided", two_sided)
    mi.set_editor_property("base_property_overrides", bpo)
    MEL.update_material_instance(mi)
    save(mi)
    return mi


def set_nanite(sm, on, preserve=None):
    ns = sm.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", on)
    if preserve is not None:
        try:
            ns.set_editor_property("shape_preservation", preserve)
        except Exception as ex:
            L("ENV2 shape_preservation n/a: %s" % ex)
    sm.set_editor_property("nanite_settings", ns)


def save(a, tries=20, wait=15.0):
    """save a loaded asset, retrying while another UE process holds the package file open"""
    import time
    for i in range(tries):
        if eal.save_loaded_asset(a, False):
            return True
        L("ENV2 save retry %d %s" % (i, a.get_path_name()))
        time.sleep(wait)
    L("ENV2 SAVE FAILED %s" % a.get_path_name())
    return False
