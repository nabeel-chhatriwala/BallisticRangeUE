import unreal
L = lambda s: unreal.log("MHCLOTH " + s)
L("MaterialProperty: " + ", ".join(n for n in dir(unreal.MaterialProperty) if n.startswith("MP_")))
L("WPIO: " + ", ".join(n for n in dir(unreal.WorldPositionIncludedOffsets) if n.startswith("WPT")))
e = unreal.MaterialExpressionWorldPosition
L("WP props: " + ", ".join(n for n in dir(e) if "position" in n.lower() or "offset" in n.lower()))
L("ScalarParam props: " + ", ".join(n for n in dir(unreal.MaterialExpressionScalarParameter) if "primitive" in n.lower()))
