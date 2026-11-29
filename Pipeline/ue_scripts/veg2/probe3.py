import unreal
L = unreal.log
L("P3 MEL %s" % [n for n in dir(unreal.MaterialEditingLibrary) if not n.startswith('_')])
m = unreal.load_asset("/Game/Range/Materials/M_RangeLandscape")
eod = m.get_editor_property("editor_only_data")
L("P3 eod %s %s" % (type(eod), [n for n in dir(eod) if not n.startswith('_')][:80]))
L("P3 DONE")
