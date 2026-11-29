# Probe: list gun/arms assets, target actors, player starts, world settings (read-only).
import unreal
L = unreal.log
ar = unreal.AssetRegistryHelpers.get_asset_registry()
for root in ["/Game/Imported/Guns", "/Game/Guns", "/Game/Imported/Arms", "/Game/Imported/Textures/guns", "/Game/FirstPerson", "/Game/Weapons"]:
    assets = ar.get_assets_by_path(root, recursive=True)
    L("PROBE root %s n=%d" % (root, len(assets)))
    for a in assets:
        cls = str(a.asset_class_path.asset_name)
        line = "PROBE  %s %s" % (cls, a.package_name)
        if cls in ("StaticMesh", "SkeletalMesh") and not root.endswith("Textures/guns"):
            o = a.get_asset()
            try:
                bb = o.get_bounding_box() if cls == "StaticMesh" else o.get_bounds().box_extent
                if cls == "StaticMesh":
                    line += " bb=(%.1f,%.1f,%.1f)-(%.1f,%.1f,%.1f)" % (bb.min.x, bb.min.y, bb.min.z, bb.max.x, bb.max.y, bb.max.z)
                    line += " mats=%s nanite=%s" % ([str(m.material_interface.get_path_name()) if m.material_interface else None for m in o.static_materials],
                                                     o.get_editor_property("nanite_settings").enabled)
            except Exception as e:
                line += " ERR %s" % e
        L(line)
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
ws = world.get_world_settings()
L("PROBE worldsettings gamemode=%s" % ws.get_editor_property("default_game_mode"))
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.PlayerStart):
    L("PROBE playerstart %s name=%s loc=%s rot=%s tag=%s" % (a.get_actor_label(), a.get_name(), a.get_actor_location(), a.get_actor_rotation(), a.get_editor_property("player_start_tag")))
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    f = str(a.get_folder_path())
    if "Target" in f or "Target" in a.get_actor_label():
        o, e = a.get_actor_bounds(False)
        coll = ""
        if isinstance(a, unreal.StaticMeshActor):
            c = a.static_mesh_component
            coll = "coll=%s prof=%s mob=%s mesh=%s" % (c.get_collision_enabled(), c.get_collision_profile_name(), c.mobility, c.static_mesh.get_path_name() if c.static_mesh else None)
        L("PROBE tgt %s | %s | name=%s o=(%.0f,%.0f,%.0f) e=(%.0f,%.0f,%.0f) %s" % (f, a.get_actor_label(), a.get_name(), o.x, o.y, o.z, e.x, e.y, e.z, coll))
L("PROBE DONE")
