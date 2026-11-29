import unreal
unreal.log("MPLIST " + " ".join(n for n in dir(unreal.MaterialProperty) if n.startswith("MP_")))
