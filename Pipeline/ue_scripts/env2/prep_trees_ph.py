# ENV2: Range_Veg species -> full Poly Haven Nanite tree meshes (SM_Env2_<species>), sized to the Godot LOD0 mesh height via the
# LOD0 build scale, leaves on an M_BR_Foliage MI (packed RGBA leaf texture), Nanite (voxelize preservation: used when the project
# enables r.Nanite.Foliage, plain Nanite otherwise), whole mesh resident.   ENV2_SPECIES=fir_a,fir_b,...   run.sh cpu prep_trees_ph.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *

PHT = ROOT + "/PH"
SPEC = {  # species: (PH mesh, leaf-slot keyword, packed leaf texture, leaf normal, tint, flutter)
    "broad_b": ("tree_small_02/tree_small_02/StaticMeshes/tree_small_02", "leaves", "T_tree_small_02_leaves_RGBA",
                "tree_small_02/tree_small_02/Textures/tree_small_02_leaves_nor_gl", (0.95, 0.97, 0.9, 1), 0.8),
    "fir_a": ("fir_tree_01/fir_tree_01/StaticMeshes/fir_tree_01_a_LOD0", "twig", "T_fir_tree_01_twig_RGBA",
              "fir_tree_01/fir_tree_01/Textures/fir_tree_01_twig_nor_gl", (0.92, 0.95, 0.9, 1), 0.35),
    "fir_b": ("fir_tree_01/fir_tree_01/StaticMeshes/fir_tree_01_b_LOD0", "twig", "T_fir_tree_01_twig_RGBA",
              "fir_tree_01/fir_tree_01/Textures/fir_tree_01_twig_nor_gl", (0.92, 0.95, 0.9, 1), 0.35),
    "broad_a": ("jacaranda_tree/jacaranda_tree/StaticMeshes/jacaranda_tree", "leaves", "T_jacaranda_tree_leaves_RGBA",
                "jacaranda_tree/jacaranda_tree/Textures/jacaranda_tree_leaves_nor_gl", (0.95, 0.97, 0.9, 1), 0.7),
}
DSTSUF = {"fir_b": "_v2"}      # fir_b v1 had the glTF node offset (6 m) baked in
ONLY = [s for s in os.environ.get("ENV2_SPECIES", "").split(",") if s] or list(SPEC)
ses = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.EditorStaticMeshLibrary
FOL = load(MAT + "/M_BR_Foliage")
for sp in ONLY:
    src, slot, rgba, nrm, tint, flut = SPEC[sp]
    srcp = PHT + "/" + src
    if not eal.does_asset_exist(srcp):
        L("ENV2PT %s: missing %s" % (sp, srcp)); continue
    ref = load("/Game/Range/Content/Veg/SM_BR_%s_LOD0" % sp)
    rb = ref.get_bounding_box()
    dst = ROOT + "/Trees/SM_Env2_" + sp + DSTSUF.get(sp, "")
    # (never delete: Range_Veg references these meshes)
    sm = load(dst) or eal.duplicate_asset(srcp, dst)
    b = load(srcp).get_bounding_box()
    k = (rb.max.z - rb.min.z) / max(b.max.z - b.min.z, 1.0)
    hcm = (b.max.z - b.min.z) * k          # final height cm (LPos in WPO is pre-build-scale? build scale bakes into vertices)
    cr = max(b.max.x - b.min.x, b.max.y - b.min.y) * 0.5 * k
    conifer = sp.startswith("fir") or sp.startswith("pine")
    mi = make_mi("MI_Env2_%s_leaves" % sp, FOL,
                 scalars={"Roughness": 0.55, "Specular": 0.35, "Flutter": flut, "FarAlphaBoost": 2.5 if conifer else 1.0, "NormalBlend": 0.35, "CrownZ": hcm * 0.6},
                 vectors={"BaseTint": tint, "WindPrm": (hcm, cr, 0.0, 6.0), "Crown": (hcm * 0.6, cr, hcm, 0.45),
                          "VarA": (0.84, 0.9, 0.8, 1), "VarB": (1.12, 1.07, 0.92, 1), "SubsurfaceTint": (0.75, 0.85, 0.35, 1)},
                 textures={"BaseColorTex": load(ROOT + "/Textures/" + rgba), "NormalTex": load(PHT + "/" + nrm)}, folder=ROOT + "/Trees", clip=0.33 if conifer else 0.45)
    for i, s in enumerate(sm.static_materials):
        n = str(s.material_slot_name) + " " + (s.material_interface.get_name() if s.material_interface else "")
        if slot in n:
            sm.set_material(i, mi)
    bs = ses.get_lod_build_settings(sm, 0)
    bs.set_editor_property("build_scale3d", unreal.Vector(k, k, k))
    ses.set_lod_build_settings(sm, 0, bs)
    ns = sm.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", True)
    ns.set_editor_property("shape_preservation", unreal.NaniteShapePreservation.VOXELIZE)
    ns.set_editor_property("target_minimum_residency_in_kb", 80000)
    sm.set_editor_property("nanite_settings", ns)
    save(sm)
    L("ENV2PT %s <- %s scale %.3f h=%.0f cm crownR=%.0f ref=(%.0f..%.0f, %.0f..%.0f) src=(%.0f..%.0f, %.0f..%.0f)" % (
        dst, src.split("/")[-1], k, hcm, cr, rb.min.x, rb.max.x, rb.min.y, rb.max.y, b.min.x * k, b.max.x * k, b.min.y * k, b.max.y * k))
L("ENV2PT DONE")
