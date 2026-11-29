import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
for p in ["/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_normal", "/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_orm",
          "/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_albedo", "/Game/Imported/Textures/range/targets/rust_coarse_01_nor_gl",
          "/Game/Imported/Textures/range/targets/rust_coarse_01_arm", "/Game/Imported/Range/Models/veg/fir_a_lod0/Textures/fir_a_leaf_albedo"]:
    t = eal.load_asset(p)
    if not t:
        L("PROBE2 missing %s" % p); continue
    L("PROBE2 %s srgb=%s comp=%s flip=%s size=%dx%d" % (p, t.get_editor_property("srgb"), t.get_editor_property("compression_settings"),
        t.get_editor_property("flip_green_channel"), t.blueprint_get_size_x(), t.blueprint_get_size_y()))
# parents used by imported materials
pars = {}
for a in eal.list_assets("/Game/Imported/Range/Models", recursive=True, include_folder=False):
    if "/Materials/" not in a:
        continue
    m = eal.load_asset(a.split(".")[0])
    if isinstance(m, unreal.MaterialInstance):
        par = m.get_editor_property("parent")
        k = par.get_path_name() if par else "None"
        pars.setdefault(k, []).append(a.split("/")[-1].split(".")[0])
for k, v in pars.items():
    L("PROBE2 parent %s n=%d e.g. %s" % (k, len(v), v[:12]))
# HISM via SubobjectDataSubsystem
w = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
a = eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
sds = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
handles = sds.k2_gather_subobject_data_for_instance(a)
L("PROBE2 handles %d" % len(handles))
p = unreal.AddNewSubobjectParams(parent_handle=handles[0], new_class=unreal.HierarchicalInstancedStaticMeshComponent, blueprint_context=None)
h, fail = sds.add_new_subobject(p)
L("PROBE2 add fail=%s" % fail)
data = unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h)
comp = unreal.SubobjectDataBlueprintFunctionLibrary.get_object(data)
L("PROBE2 comp %s" % comp)
comps = a.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent)
L("PROBE2 comps %s" % comps)
L("PROBE2 ism methods %s" % [m for m in dir(unreal.InstancedStaticMeshComponent) if "instance" in m.lower()][:60])
L("PROBE2 esml %s" % [m for m in dir(unreal.EditorStaticMeshLibrary) if "lod" in m.lower()])
L("PROBE2 sms %s" % [m for m in dir(unreal.StaticMeshEditorSubsystem) if "lod" in m.lower() or "nanite" in m.lower()])
L("PROBE2 mip %s" % [m for m in dir(unreal.MaterialInstanceBasePropertyOverrides) if not m.startswith("_")])
L("PROBE2 DONE")
