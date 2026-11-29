# W7 SLICE: M_BRS_Wet - glossy wet tissue (bowel, incision insert): BaseTex + Roughness params, two-sided.
import unreal
mel = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
dst = "/Game/BRHuman/Slice/M_BRS_Wet"
if not eal.does_directory_exist("/Game/BRHuman/Slice"):
    eal.make_directory("/Game/BRHuman/Slice")
if eal.does_asset_exist(dst):
    eal.delete_asset(dst)
tools = unreal.AssetToolsHelpers.get_asset_tools()
m = tools.create_asset("M_BRS_Wet", "/Game/BRHuman/Slice", unreal.Material, unreal.MaterialFactoryNew())
m.set_editor_property("two_sided", True)
tx = mel.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -600, 0)
tx.set_editor_property("parameter_name", "BaseTex")
tx.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture"))
mel.connect_material_property(tx, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
ro = mel.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -600, 300)
ro.set_editor_property("parameter_name", "Roughness")
ro.set_editor_property("default_value", 0.18)
mel.connect_material_property(ro, "", unreal.MaterialProperty.MP_ROUGHNESS)
sp = mel.create_material_expression(m, unreal.MaterialExpressionConstant, -600, 420)
sp.set_editor_property("r", 0.65)
mel.connect_material_property(sp, "", unreal.MaterialProperty.MP_SPECULAR)
mel.recompile_material(m)
eal.save_asset(dst)
unreal.log("SLICE wet material built")
