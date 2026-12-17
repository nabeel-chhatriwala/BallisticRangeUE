# W14 ACADEMY: drop the dangling hard references of the part meshes to the Interchange importer materials that build_parts.py
# deletes (the game logged "LoadErrors ... dependent package .../Materials/<role> was not available"). Loading a mesh nulls the
# missing imports; modify + save persists that. Also re-checks that every slot uses an Academy MI. Re-run safe.
import sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import acalib as K
import unreal
from acalib import L

AR = unreal.AssetRegistryHelpers.get_asset_registry()
OPT = unreal.AssetRegistryDependencyOptions(include_soft_package_references=False, include_hard_package_references=True,
                                             include_searchable_names=False, include_soft_management_references=False,
                                             include_hard_management_references=False)


def deps(pkg):
    try:
        return [str(d) for d in (AR.get_dependencies(pkg, OPT) or [])]
    except Exception as ex:
        return ["?%s" % ex]


MATS = K.ASSETS + "/Materials/"
ROLE = {"concrete": "MI_ACA_Concrete", "galv": "MI_ACA_Galv_Corrugated", "steel": "MI_ACA_Steel_Painted", "steel_y": "MI_ACA_Steel_Yellow",
        "white": "MI_ACA_Steel_PaintWhite", "redpaint": "MI_ACA_Steel_PaintRed", "timber": "MI_ACA_Timber_Planks", "plywood": "MI_ACA_Plywood",
        "cladding": "MI_ACA_Metal_Cladding", "rust": "MI_ACA_Metal_Rust", "burnt": "MI_ACA_Metal_Burnt", "stone": "MI_ACA_Stone_Drywall",
        "glass": "MI_ACA_Glass", "rubber": "MI_ACA_Rubber", "orange": "MI_ACA_Plastic_Orange", "numbers": "MI_ACA_Plywood_SignNumbers",
        "honours": "MI_ACA_Hardwood_Honours", "flag_a": "MI_ACA_Flag_a", "flag_b": "MI_ACA_Flag_b", "flag_c": "MI_ACA_Flag_c",
        "red_glow": "MI_ACA_Light_Red"}
ROLE_MI = {k: K.load(MATS + v) for k, v in ROLE.items()}
ROLE_MI["berm"] = K.load(K.ASSETS + "/Terrain/MI_ACA_Berm")
for k, v in ROLE_MI.items():
    if v is None:
        unreal.log_warning("ACA FIX role %s: MI missing" % k)
fixed = bad_slots = 0
for a in K.eal.list_assets(K.ASSETS + "/Meshes", recursive=True, include_folder=False):
    p = a.split(".")[0]
    if "/StaticMeshes/" not in p:
        continue
    sm = K.eal.load_asset(p)
    if not isinstance(sm, unreal.StaticMesh):
        continue
    own = p.rsplit("/StaticMeshes/", 1)[0]
    before = [d for d in deps(p) if d.startswith(own)]
    changed = False
    for i, m in enumerate(list(sm.get_editor_property("static_materials"))):
        slot = str(m.get_editor_property("material_slot_name"))
        want = ROLE_MI.get(slot.split(".")[0])
        mi = m.get_editor_property("material_interface")
        if want is None:
            bad_slots += 1
            unreal.log_warning("ACA FIX %s slot %s: no role MI (uses %s)" % (p, slot, mi.get_path_name() if mi else None)); continue
        if mi is None or mi.get_path_name() != want.get_path_name():
            sm.set_material(i, want)
            changed = True
    after_mats = [(str(m.get_editor_property("material_slot_name")), (m.get_editor_property("material_interface").get_name() if m.get_editor_property("material_interface") else None))
                  for m in sm.get_editor_property("static_materials")]
    if changed or before:
        sm.modify()
        K.save_asset(sm)
        after = [d for d in deps(p) if d.startswith(own)]
        fixed += 1
        L("ACA FIX %s: own deps %s -> %s; slots %s" % (p.split("/")[-1], [d.split("/")[-1] for d in before], [d.split("/")[-1] for d in after], after_mats))
L("ACA_FIX_PARTS_DONE fixed=%d bad_slots=%d" % (fixed, bad_slots))
