# W14 TOWN step 7 (ue-py): Town_Veg = lime trees (the range's broadleaf assets SM_Env2_broad_a / _b, used as they are)
# along Station Avenue, Lime Walk and the park (town_layout.tree_spots), plus a backdrop band of trees on the hills.
# Trees are HISM components on 'Veg_' actors (the destruction system's tree path: mesh name 'broad', instance bodies,
# card-leaf conversion). Corridor-checked in town_layout (trees never stand inside an AI corridor).
import json, math, random, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
import townlib as K
import town_layout as T

L = K.L
TREES = ['/Game/Range/Content/Env2/Trees/SM_Env2_broad_a', '/Game/Range/Content/Env2/Trees/SM_Env2_broad_b']


def add_component(actor, cls, name):
    so = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    root = so.k2_gather_subobject_data_for_instance(actor)[0]
    h, fail = so.add_new_subobject(unreal.AddNewSubobjectParams(parent_handle=root, new_class=cls))
    so.rename_subobject(h, unreal.Text(name))
    return unreal.SubobjectDataBlueprintFunctionLibrary.get_object(unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h))


w = K.open_level('Town_Veg')
K.clear(only_tag=False)
meshes = [unreal.load_asset(p) for p in TREES]
hts = []
for m in meshes:
    b = m.get_bounds()
    hts.append(b.box_extent.z * 2.0 / 100.0)
    L('TOWNV mesh %s height %.1f m extent %s mats %s' % (m.get_name(), hts[-1], b.box_extent,
                                                       [s.material_interface.get_name() if s.material_interface else None for s in m.static_materials]))
r = random.Random(1414)
spots = [(k, x, y) for (k, x, y) in T.tree_spots()]
# backdrop: scattered trees on the hill ring outside the town core (no collision bodies needed this far out, but they
# keep them so shots that reach the hills behave like the range's trees)
cx0, cx1, cy0, cy1 = T.TOWN_CORE
n = 0
while n < 420:
    x = r.uniform(T.LS_ORIGIN[0] + 4, T.LS_ORIGIN[0] + T.LS_EXTENT - 4)
    y = r.uniform(T.LS_ORIGIN[1] + 4, T.LS_ORIGIN[1] + T.LS_EXTENT - 4)
    d = max(cx0 - x, x - cx1, cy0 - y, y - cy1)
    if d < 12.0:
        continue
    # clumps: accept with a probability from a coarse noise
    if (math.sin(x * 0.045) * math.cos(y * 0.038) + math.sin((x + y) * 0.021)) < 0.15:
        continue
    spots.append(('hill', x, y)); n += 1
groups = {0: [], 1: []}
for k, x, y in spots:
    mi = 0 if k in ('avenue', 'limewalk') else r.randint(0, 1)
    target = {'avenue': r.uniform(11.0, 13.0), 'limewalk': r.uniform(12.0, 14.5), 'park': r.uniform(10.0, 15.0),
              'hill': r.uniform(9.0, 16.0)}[k]
    s = target / hts[mi]
    z = K.gz(x, y) - 0.1
    xf = unreal.Transform(K.cm(x, y, z), unreal.Rotator(0, 0, r.uniform(0, 360)), unreal.Vector(s, s, s))
    groups[mi].append(xf)
a = K.eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
K.tagged(a, 'Veg_TownLime', 'Town/Veg')
for mi, xfs in groups.items():
    if not xfs:
        continue
    c = add_component(a, unreal.HierarchicalInstancedStaticMeshComponent, 'Lime%d' % mi)
    c.set_static_mesh(meshes[mi])
    c.set_editor_property('mobility', unreal.ComponentMobility.STATIC)
    c.set_editor_property('cast_shadow', True)
    c.set_editor_property('instance_end_cull_distance', 60000)
    c.add_instances(xfs, False, True)
    L('TOWNV component %d instances %d' % (mi, len(xfs)))
K.save_level('Town_Veg')
L('TOWNV_DONE trees=%d' % len(spots))
