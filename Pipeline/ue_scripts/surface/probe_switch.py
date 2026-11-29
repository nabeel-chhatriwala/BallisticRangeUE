import unreal
MEL = unreal.MaterialEditingLibrary
m = unreal.load_asset("/Game/BRDestruction/Surface/M_BRS_Wrap_Default")
cls = {}
for e in MEL.get_material_expressions(m):
    c = e.get_class().get_name()
    cls[c] = cls.get(c, 0) + 1
    if "Static" in c or "Switch" in c:
        try:
            unreal.log("SWPROBE %s %s" % (c, e.get_editor_property("parameter_name")))
        except Exception as ex:
            unreal.log("SWPROBE %s (no name)" % c)
unreal.log("SWPROBE classes %s" % sorted(cls.items()))
for n in MEL.get_static_switch_parameter_names(m):
    unreal.log("SWPROBE default %s = %s" % (n, MEL.get_material_default_static_switch_parameter_value(m, n)))
