import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
sms = unreal.EditorStaticMeshLibrary
for p in ["/Game/Imported/Range/Models/structures/shed/StaticMeshes/shed_roof", "/Game/Imported/Range/Models/structures/shed/StaticMeshes/shed_purlins"]:
    sm = eal.load_asset(p)
    L("PROBE4 %s verts=%s tris=%s nanite=%s" % (p, sms.get_number_verts(sm, 0), sm.get_num_triangles(0) if hasattr(sm, "get_num_triangles") else "?",
        sm.get_editor_property("nanite_settings").get_editor_property("enabled")))
mi = eal.load_asset("/Game/Range/Content/MI/MI_BR_shed_shed_galv")
for k in ("UseBaseTex", "UseARM", "Roughness", "Metallic", "UseAlpha", "Opacity", "NormalStrength"):
    L("PROBE4 galv %s=%s" % (k, unreal.MaterialEditingLibrary.get_material_instance_scalar_parameter_value(mi, k)))
L("PROBE4 galv tint=%s base=%s" % (unreal.MaterialEditingLibrary.get_material_instance_vector_parameter_value(mi, "BaseTint"),
    unreal.MaterialEditingLibrary.get_material_instance_texture_parameter_value(mi, "BaseColorTex")))
src = eal.load_asset("/Game/Imported/Range/Models/structures/shed/Materials/shed_galv")
for p in src.get_editor_property("scalar_parameter_values"):
    L("PROBE4 src scalar %s=%s" % (p.parameter_info.name, p.parameter_value))
for p in src.get_editor_property("vector_parameter_values"):
    L("PROBE4 src vec %s=%s" % (p.parameter_info.name, p.parameter_value))
L("PROBE4 DONE")
