# ENV2: list Range_Structures / Range_Terrain components whose materials derive from a WPO master (foliage/grass/bark)
import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)


def root(m):
    seen = 0
    while isinstance(m, unreal.MaterialInstance) and seen < 10:
        m = m.get_editor_property("parent"); seen += 1
    return m.get_name() if m else "?"


cnt = {}
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lvl = a.get_outer().get_outermost().get_name() if a.get_outer() else "?"
    if lvl.endswith("Range_Veg"):
        continue
    for c in a.get_components_by_class(unreal.MeshComponent):
        try:
            mats = [m for m in c.get_materials() if m]
        except Exception:
            continue
        roots = [root(m) for m in mats]
        for r in roots:
            cnt[r] = cnt.get(r, 0) + 1
        if any(r in ("M_BR_Foliage", "M_BR_Grass", "M_BR_VegBark") or "Wind" in r or "Flag" in r for r in roots):
            o, e, rr = unreal.SystemLibrary.get_component_bounds(c)
            mesh = c.static_mesh.get_name() if isinstance(c, unreal.StaticMeshComponent) and c.static_mesh else ""
            L("ENV2W %s | %s | %s | %s | %s | o=%s e=%s n=%s" % (lvl.split('/')[-1], a.get_actor_label(), mesh, [m.get_name() for m in mats], roots,
                                                           [round(o.x), round(o.y), round(o.z)], [round(e.x), round(e.y), round(e.z)],
                                                           c.get_instance_count() if isinstance(c, unreal.InstancedStaticMeshComponent) else 1))
L("ENV2W roots %s" % sorted(cnt.items()))
L("ENV2W DONE")
