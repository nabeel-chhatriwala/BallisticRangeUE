import unreal
mel = unreal.MaterialEditingLibrary
m = unreal.load_asset("/Game/BRHuman/Materials/M_BRH_Cap")
for prop in (unreal.MaterialProperty.MP_NORMAL, unreal.MaterialProperty.MP_BASE_COLOR, unreal.MaterialProperty.MP_ROUGHNESS):
    n = mel.get_material_property_input_node(m, prop)
    unreal.log("SLICEPROBE %s -> %s" % (prop, n.get_name() if n else None))
    if n and hasattr(n, "get_editor_property"):
        try:
            unreal.log("SLICEPROBE   param %s" % n.get_editor_property("parameter_name"))
        except Exception:
            pass
for e in mel.get_used_textures(m) if hasattr(mel, "get_used_textures") else []:
    unreal.log("SLICEPROBE tex " + e.get_name())
unreal.log("SLICEPROBE tex params: %s" % [str(x) for x in mel.get_texture_parameter_names(m)])
