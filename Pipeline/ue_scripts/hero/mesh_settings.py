# HERO weapons: viewmodel mesh settings for every /Game/BRWeapons/Hero/<id>/StaticMeshes mesh (re-runnable; also called
# at the end of import_hero.py / import_scan.py):
#  * Nanite OFF: Nanite picks coarse clusters for the first-person viewmodel (24-gon eyecups / faceted castle nut in
#    every capture, also after 160 warm-up frames); viewmodel guns are 50-180k tris -> classic static meshes are cheap.
#  * keep Blender's split normals (recompute_normals False), MikkTSpace tangents, full-precision UVs, no lightmap UVs.
# NOTE: in -run=pythonscript the StaticMeshEditorSubsystem is not registered (get_editor_subsystem -> None, and the
# deprecated EditorStaticMeshLibrary calls silently do nothing) -> use a constructed StaticMeshEditorSubsystem object.
# usage: HERO_IDS=ar15,m82 WSLENV=HERO_IDS ue-py mesh_settings.py   (default: all hero folders)
import os, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
SUB = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.StaticMeshEditorSubsystem()
ROOT = "/Game/BRWeapons/Hero"


def apply(m, nanite=False):
    bs = SUB.get_lod_build_settings(m, 0)
    for k, v in (("recompute_normals", False), ("recompute_tangents", True), ("use_mikk_t_space", True), ("use_full_precision_u_vs", True),
                 ("use_high_precision_tangent_basis", True), ("generate_lightmap_u_vs", False), ("remove_degenerates", False)):
        bs.set_editor_property(k, v)
    SUB.set_lod_build_settings(m, 0, bs)
    ns = m.get_editor_property("nanite_settings"); ns.enabled = nanite
    SUB.set_nanite_settings(m, ns, True)
    m.modify()
    eal.save_loaded_asset(m, False)
    L("HEROMESH %s nanite=%s recompute_normals=%s tris=%d" % (m.get_name(), m.get_editor_property("nanite_settings").enabled,
      SUB.get_lod_build_settings(m, 0).get_editor_property("recompute_normals"), m.get_num_triangles(0)))


if __name__ == "__main__":
    ids = [s for s in os.environ.get("HERO_IDS", "").split(",") if s]
    if not ids:
        ids = [p.rstrip("/").split("/")[-1] for p in eal.list_assets(ROOT, recursive=False, include_folder=True) if p.endswith("/") and "Textures" not in p]
    for gid in ids:
        for a in unreal.AssetRegistryHelpers.get_asset_registry().get_assets_by_path("%s/%s/StaticMeshes" % (ROOT, gid), recursive=False):
            m = a.get_asset()
            if isinstance(m, unreal.StaticMesh):
                apply(m)
    L("HEROMESH DONE %s" % ids)
