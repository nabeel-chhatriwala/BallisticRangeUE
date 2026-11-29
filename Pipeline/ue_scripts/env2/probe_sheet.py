# ENV2: find the stretched sheet near godot (-11.5,1.2,-12)->(-10.6,0,-17): components/instances with bounds in that region
import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
# region in UE cm: godot x -25..-2 , z -10..-40  ->  UE X 1000..4000, Y -2500..-200 ; height above 250 cm
X0, X1, Y0, Y1 = 900, 4200, -2600, -100
n = 0
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lvl = a.get_outer().get_outermost().get_name() if a.get_outer() else "?"
    for c in a.get_components_by_class(unreal.PrimitiveComponent):
        try:
            o, e, r = unreal.SystemLibrary.get_component_bounds(c)
        except Exception:
            continue
        if o.x + e.x < X0 or o.x - e.x > X1 or o.y + e.y < Y0 or o.y - e.y > Y1:
            continue
        mx = o.z + e.z
        mesh = ""
        if isinstance(c, unreal.StaticMeshComponent) and c.static_mesh:
            mesh = c.static_mesh.get_path_name()
        if isinstance(c, unreal.InstancedStaticMeshComponent):
            cnt = c.get_instance_count()
            hits = []
            for i in range(cnt):
                t = c.get_instance_transform(i, True)
                p = t.translation
                if X0 <= p.x <= X1 and Y0 <= p.y <= Y1:
                    s = t.scale3d
                    if max(abs(s.x), abs(s.y), abs(s.z)) > 3.0 or abs(s.z) / max(1e-3, min(abs(s.x), abs(s.y))) > 4:
                        hits.append((i, [round(p.x), round(p.y), round(p.z)], [round(s.x, 2), round(s.y, 2), round(s.z, 2)]))
            near = sum(1 for i in range(cnt) if X0 <= c.get_instance_transform(i, True).translation.x <= X1 and Y0 <= c.get_instance_transform(i, True).translation.y <= Y1)
            L("ENV2P ISMALL %s | %s | %s | n=%d near=%d mats=%s" % (lvl, a.get_actor_label(), mesh.split('/')[-1], cnt, near, [m.get_name() for m in c.get_materials() if m]))
            if hits:
                L("ENV2P ISM %s | %s | %s | n=%d odd=%d %s" % (lvl, a.get_actor_label(), mesh, cnt, len(hits), hits[:6]))
            continue
        mats = []
        try:
            mats = [m.get_name() for m in c.get_materials() if m]
        except Exception:
            pass
        if True:
            L("ENV2P %s | %s | %s | %s | o=%s e=%s" % (lvl, a.get_actor_label(), c.get_class().get_name(), mesh.split('/')[-1] + str(mats),
                                                     [round(o.x), round(o.y), round(o.z)], [round(e.x), round(e.y), round(e.z)]))
            n += 1
L("ENV2P DONE %d" % n)
