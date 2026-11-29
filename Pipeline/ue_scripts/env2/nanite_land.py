# ENV2: Nanite on the 0.25 m near landscape (Landscape_RangeNear) so the M_RangeLandscape displacement tessellates it.
#   needs URangeEnv2Library (shadow build until the lead rebuilds).  ENV2_NANITE=0 turns it off again.
#   run.sh shadow nanite_land.py   (saves /Game/Maps/Range_Terrain)
import os, sys, time, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
ON = os.environ.get("ENV2_NANITE", "1") == "1"
MAPP = "/Game/Maps/Range_Terrain"
unreal.EditorLoadingAndSavingUtils.load_map(MAPP)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
lib = unreal.RangeEnv2Library
L("ENV2NL before: %s" % lib.describe_landscapes(world))
if os.environ.get("ENV2_SMOOTH", "1") == "1":
    ok_h = lib.set_landscape_heights_from_raw(world, "RangeNear", "C:/Users/confido_employee/ue_assets_env2/packed_data/near_smooth.r16", 1017)
    L("ENV2NL smoothed near heights (prep_smooth.py, +-1 cm, seam exact): %s" % ok_h)
n = lib.set_landscape_nanite(world, "RangeNear", ON, 16.0)
L("ENV2NL set nanite=%s on %d proxies" % (ON, n))
if ON:
    t0 = time.time()
    k = lib.build_landscape_nanite(world, True)
    L("ENV2NL built %d up-to-date proxies in %.1fs" % (k, time.time() - t0))
L("ENV2NL after: %s" % lib.describe_landscapes(world))
for i in range(20):
    ok = unreal.EditorLoadingAndSavingUtils.save_map(world, MAPP)
    if ok:
        break
    L("ENV2NL save retry %d" % i); time.sleep(15)
L("ENV2NL saved %s ok=%s" % (MAPP, ok))
L("ENV2NL DONE")
