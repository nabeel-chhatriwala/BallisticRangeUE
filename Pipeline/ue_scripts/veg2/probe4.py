import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
for g in ("Lawn", "Meadow", "Weeds", "Forest", "Gravel"):
    lg = eal.load_asset("/Game/Range/Content/Veg2/Grass/LGT_V2_" + g)
    for v in lg.get_editor_property("grass_varieties"):
        sm = v.get_editor_property("grass_mesh")
        b = sm.get_bounding_box()
        L("P4 %s %s size=%.1f,%.1f,%.1f dens=%s scale=%s align=%s" % (g, sm.get_name(), b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z,
          v.get_editor_property("grass_density").default, v.get_editor_property("scale_x"), v.get_editor_property("align_to_surface")))
L("P4 DONE")
