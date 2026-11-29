import unreal
L = unreal.log
mel = unreal.MaterialEditingLibrary
for n in dir(mel):
    if not n.startswith("_"):
        L("BRBPROBE MEL %s" % n)
f = unreal.EditorAssetLibrary.load_asset("/Game/BRHuman/Blood/MF_BRB_ClothLayersV2")
for n in dir(f):
    if not n.startswith("_") and n not in dir(unreal.Object):
        L("BRBPROBE MF %s" % n)
