# W14 KIT (ue-py): blockout master material + one classifiable MI per material role (/Game/BRMaps/Kit/Blockout).
import sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
import unreal
import kitlib as K

F = K.KIT + "/Blockout"
REBUILD = "--rebuild" in sys.argv or globals().get("KIT_BLOCKOUT_REBUILD", False)
mat = K.load(F + "/M_KitBlockout")
if mat is not None and REBUILD:
    # fix in place (published asset: same object / path): wipe the graph and rebuild it below
    K.MEL.delete_all_material_expressions(mat)
    unreal.log("KIT M_KitBlockout graph rebuilt in place")
if mat is None or REBUILD:
    if mat is None:
        mat = K.AT.create_asset("M_KitBlockout", F, unreal.Material, unreal.MaterialFactoryNew())
    col = K.MEL.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -600, -100)
    col.set_editor_property("parameter_name", "Color")
    col.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
    rough = K.MEL.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 150)
    rough.set_editor_property("parameter_name", "Roughness")
    rough.set_editor_property("default_value", 0.85)
    met = K.MEL.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 300)
    met.set_editor_property("parameter_name", "Metallic")
    met.set_editor_property("default_value", 0.0)
    # faint 1 m world grid so blockout scale reads in stills
    wp = K.MEL.create_material_expression(mat, unreal.MaterialExpressionWorldPosition, -1200, -300)
    div = K.MEL.create_material_expression(mat, unreal.MaterialExpressionDivide, -1000, -300)
    div.set_editor_property("const_b", 100.0)
    frac = K.MEL.create_material_expression(mat, unreal.MaterialExpressionFrac, -850, -300)
    K.MEL.connect_material_expressions(wp, "", div, "A")
    K.MEL.connect_material_expressions(div, "", frac, "")
    sub = K.MEL.create_material_expression(mat, unreal.MaterialExpressionSubtract, -700, -300)
    sub.set_editor_property("const_b", 0.5)
    K.MEL.connect_material_expressions(frac, "", sub, "A")
    ab = K.MEL.create_material_expression(mat, unreal.MaterialExpressionAbs, -550, -300)
    K.MEL.connect_material_expressions(sub, "", ab, "")
    mx = K.MEL.create_material_expression(mat, unreal.MaterialExpressionComponentMask, -420, -300)
    for f in ("r", "g", "b", "a"):
        mx.set_editor_property(f, f != "a")
    K.MEL.connect_material_expressions(ab, "", mx, "")
    # max over xyz -> line where any coordinate is near a whole metre
    # every mask flag set explicitly (a new ComponentMask is not all-false: the old graph made float2 masks and the
    # Max nodes failed to compile, "Invalid input types: float2, float2")
    ms = []
    for i, ch in enumerate(("r", "g", "b")):
        m = K.MEL.create_material_expression(mat, unreal.MaterialExpressionComponentMask, -300, -380 + 80 * i)
        for f in ("r", "g", "b", "a"):
            m.set_editor_property(f, f == ch)
        ms.append(m)
    m1, m2, m3 = ms
    for m in (m1, m2, m3):
        K.MEL.connect_material_expressions(mx, "", m, "")
    mxa = K.MEL.create_material_expression(mat, unreal.MaterialExpressionMax, -180, -340)
    K.MEL.connect_material_expressions(m1, "", mxa, "A"); K.MEL.connect_material_expressions(m2, "", mxa, "B")
    mxb = K.MEL.create_material_expression(mat, unreal.MaterialExpressionMax, -80, -300)
    K.MEL.connect_material_expressions(mxa, "", mxb, "A"); K.MEL.connect_material_expressions(m3, "", mxb, "B")
    st = K.MEL.create_material_expression(mat, unreal.MaterialExpressionStep, 40, -300)
    st.set_editor_property("const_y", 0.485)   # Step(Y=0.485, X=value)
    K.MEL.connect_material_expressions(mxb, "", st, "X")
    lerp = K.MEL.create_material_expression(mat, unreal.MaterialExpressionLinearInterpolate, 160, -150)
    K.MEL.connect_material_expressions(col, "", lerp, "A")
    dk = K.MEL.create_material_expression(mat, unreal.MaterialExpressionMultiply, 40, -150)
    dk.set_editor_property("const_b", 0.8)
    K.MEL.connect_material_expressions(col, "", dk, "A")
    K.MEL.connect_material_expressions(dk, "", lerp, "B")
    K.MEL.connect_material_expressions(st, "", lerp, "Alpha")
    K.MEL.connect_material_property(lerp, "", unreal.MaterialProperty.MP_BASE_COLOR)
    K.MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    K.MEL.connect_material_property(met, "", unreal.MaterialProperty.MP_METALLIC)
    for f in ("used_with_nanite", "used_with_instanced_static_meshes"):
        try:
            mat.set_editor_property(f, True)
        except Exception as ex:
            K.W("KIT flag %s: %s" % (f, ex))
    K.MEL.recompile_material(mat)
    K.save(mat)

ROLES = {  # name: (srgb colour, roughness, metallic)
    "Plaster": ("#D8CDB4", 0.9, 0.0), "Stone": ("#C2B08F", 0.85, 0.0), "Slate": ("#3E4348", 0.7, 0.0),
    "RoofTile": ("#8E4A32", 0.8, 0.0), "Concrete": ("#A8A49C", 0.9, 0.0), "CopperMetal": ("#6E9C8A", 0.5, 0.6),
    "Metal": ("#3A3A3C", 0.45, 0.9), "Glass": ("#2C3A40", 0.08, 0.0), "Wood": ("#7A5434", 0.75, 0.0),
    "Brick": ("#8B4A36", 0.85, 0.0), "Asphalt": ("#2A2A2A", 0.9, 0.0), "Fabric": ("#9A3A30", 0.9, 0.0),
    "Plastic": ("#5A5E62", 0.5, 0.0), "Rubber": ("#1E1E1E", 0.9, 0.0),
}
for n, (hexc, r, m) in ROLES.items():
    K.make_mi("MI_KitBlock_%s" % n, mat, F, {"Roughness": r, "Metallic": m}, {"Color": K.srgb_hex(hexc)})
unreal.log("KIT setup_blockout done: %d MIs" % len(ROLES))
