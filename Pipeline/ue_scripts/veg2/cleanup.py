import unreal
eal = unreal.EditorAssetLibrary
for d in ("/Game/Range/Content/Veg2/Test",):
    if eal.does_directory_exist(d):
        ok = eal.delete_directory(d)
        unreal.log("VEG2C deleted %s ok=%s" % (d, ok))
unreal.log("VEG2C DONE")
