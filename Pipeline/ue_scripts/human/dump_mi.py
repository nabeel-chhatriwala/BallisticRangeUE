# HUMANASSET debug: dump parameter values of a few material instances (read-only)
import unreal
MEL = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
for p in ["/Game/BRHuman/m03/Materials/MI_BRH_m03_cloth_maleworksuit01", "/Game/BRHuman/m01/Materials/MI_BRH_m01_cloth_malecasualsuit06"]:
    mi = eal.load_asset(p)
    t = MEL.get_material_instance_vector_parameter_value(mi, "Tint")
    r = MEL.get_material_instance_scalar_parameter_value(mi, "Recolor")
    b = MEL.get_material_instance_texture_parameter_value(mi, "BaseColorTex")
    unreal.log("HUMANASSET MI %s Tint=%s Recolor=%s Base=%s srgb=%s comp=%s" % (p.split("/")[-1], t, r, b.get_name() if b else None, b.get_editor_property("srgb") if b else None, b.get_editor_property("compression_settings") if b else None))
m = eal.load_asset("/Game/BRHuman/Materials/M_BRH_Cloth")
for e in MEL.get_material_expressions(m) if hasattr(MEL, "get_material_expressions") else []:
    unreal.log("HUMANASSET expr %s" % e.get_name())
