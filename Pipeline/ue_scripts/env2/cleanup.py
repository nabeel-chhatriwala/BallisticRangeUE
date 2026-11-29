import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
for p in (ROOT + "/Test",):
    if eal.does_directory_exist(p):
        L("ENV2C delete dir %s %s" % (p, eal.delete_directory(p)))
for a in (ROOT + "/Trees/SM_Env2_fir_b", ROOT + "/Trees/SM_Env2_tree_small_02", ROOT + "/Trees/MI_Env2_tree_small_02_leaves"):
    if eal.does_asset_exist(a):
        refs = unreal.EditorAssetLibrary.find_package_referencers_for_asset(a, False)
        L("ENV2C %s referencers %s" % (a, refs))
        if not refs:
            L("ENV2C delete %s %s" % (a, eal.delete_asset(a)))
