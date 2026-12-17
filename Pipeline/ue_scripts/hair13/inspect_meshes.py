# W13 HAIR: the cards / helmet static meshes next to each MH groom (assigned or not): tris, bounds, sections, materials, source model
import unreal, re
OUT = r"C:\Users\confido_employee\ue_scripts\hair13\inspect_meshes.txt"
lines = []
def P(*a):
    s = " ".join(str(x) for x in a); lines.append(s); unreal.log("W13HAIR " + s)
reg = unreal.AssetRegistryHelpers.get_asset_registry()
assets = reg.get_assets_by_path("/Game/BRHumanMH", recursive=True)
sms = [a for a in assets if str(a.asset_class_path.asset_name) == "StaticMesh" and "/Grooms/" in str(a.package_name)]
sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
for a in sorted(sms, key=lambda x: str(x.package_name)):
    m = unreal.load_asset(str(a.package_name))
    try:
        b = m.get_bounding_box()
        ext = b.max - b.min
        bb = "min (%.1f %.1f %.1f) ext (%.1f %.1f %.1f)" % (b.min.x, b.min.y, b.min.z, ext.x, ext.y, ext.z)
    except Exception as e: bb = "bounds err %s" % e
    try: tris = m.get_num_triangles(0)
    except Exception: tris = "?"
    try: nsec = m.get_num_sections(0)
    except Exception: nsec = "?"
    try: lods = m.get_num_lods()
    except Exception: lods = "?"
    try: uvch = m.get_num_uv_channels(0)
    except Exception: uvch = "?"
    try:
        mats = [ (sm.material_slot_name, sm.material_interface.get_path_name() if sm.material_interface else None) for sm in m.get_editor_property("static_materials")]
    except Exception as e: mats = "err %s" % e
    try: hasdesc = m.is_source_model_valid(0) if hasattr(m, "is_source_model_valid") else "?"
    except Exception as e: hasdesc = "err"
    P(str(a.package_name).split("/")[-1], "tris", tris, "lods", lods, "sec", nsec, "uv", uvch, bb, "mats", mats, "src", hasdesc)
open(OUT, "w").write("\n".join(lines) + "\n")
P("DONE")
