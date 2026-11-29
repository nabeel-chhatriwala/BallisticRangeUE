# W7 SLICE: duplicate the human masters into /Game/BRHuman/Slice with three world-space clip planes (vector params
# SlicePlaneA/B/C: xyz = normal, w = d; a pixel is kept while dot(worldPos,n)+d >= 0 for every plane; default (0,0,0,1) = keep).
import unreal
mel = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
MAP = {
 "/Game/BRHuman/Materials/M_BRH_Skin": "/Game/BRHuman/Slice/M_BRS_Skin",
 "/Game/BRHuman/Materials/M_BRH_Cloth": "/Game/BRHuman/Slice/M_BRS_Cloth",
}
if not eal.does_directory_exist("/Game/BRHuman/Slice"):
    eal.make_directory("/Game/BRHuman/Slice")
for src, dst in MAP.items():
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    m = eal.duplicate_asset(src, dst)
    if not m:
        unreal.log_error("SLICE duplicate failed " + src); continue
    wp = mel.create_material_expression(m, unreal.MaterialExpressionWorldPosition, -1400, 600)
    one = mel.create_material_expression(m, unreal.MaterialExpressionConstant, -1400, 760)
    one.set_editor_property("r", 1.0)
    app = mel.create_material_expression(m, unreal.MaterialExpressionAppendVector, -1200, 650)
    mel.connect_material_expressions(wp, "", app, "A")
    mel.connect_material_expressions(one, "", app, "B")
    keep = None
    for i, nm in enumerate(["SlicePlaneA", "SlicePlaneB", "SlicePlaneC"]):
        vp = mel.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -1400, 900 + i * 200)
        vp.set_editor_property("parameter_name", nm)
        vp.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, 1))
        pa = mel.create_material_expression(m, unreal.MaterialExpressionAppendVector, -1200, 900 + i * 200)
        mel.connect_material_expressions(vp, "RGB", pa, "A")
        mel.connect_material_expressions(vp, "A", pa, "B")
        dt = mel.create_material_expression(m, unreal.MaterialExpressionDotProduct, -1000, 800 + i * 200)
        mel.connect_material_expressions(app, "", dt, "A")
        mel.connect_material_expressions(pa, "", dt, "B")
        if keep is None:
            keep = dt
        else:
            mn = mel.create_material_expression(m, unreal.MaterialExpressionMin, -800, 800 + i * 200)
            mel.connect_material_expressions(keep, "", mn, "A")
            mel.connect_material_expressions(dt, "", mn, "B")
            keep = mn
    # mask = d >= 0 ? 1 : 0   (If node: A>=B -> 1)
    one2 = mel.create_material_expression(m, unreal.MaterialExpressionConstant, -800, 1500); one2.set_editor_property("r", 1.0)
    zero = mel.create_material_expression(m, unreal.MaterialExpressionConstant, -800, 1560); zero.set_editor_property("r", 0.0)
    iff = mel.create_material_expression(m, unreal.MaterialExpressionIf, -600, 1300)
    mel.connect_material_expressions(keep, "", iff, "A")
    mel.connect_material_expressions(zero, "", iff, "B")
    mel.connect_material_expressions(one2, "", iff, "A > B")
    mel.connect_material_expressions(one2, "", iff, "A == B")
    mel.connect_material_expressions(zero, "", iff, "A < B")
    existing = mel.get_material_property_input_node(m, unreal.MaterialProperty.MP_OPACITY_MASK)
    if existing:
        mul = mel.create_material_expression(m, unreal.MaterialExpressionMultiply, -400, 1300)
        mel.connect_material_expressions(existing, mel.get_material_property_input_node_output_name(m, unreal.MaterialProperty.MP_OPACITY_MASK), mul, "A")
        mel.connect_material_expressions(iff, "", mul, "B")
        mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_OPACITY_MASK)
    else:
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        mel.connect_material_property(iff, "", unreal.MaterialProperty.MP_OPACITY_MASK)
    mel.recompile_material(m)
    eal.save_asset(dst)
    unreal.log("SLICE clip master built: " + dst)
