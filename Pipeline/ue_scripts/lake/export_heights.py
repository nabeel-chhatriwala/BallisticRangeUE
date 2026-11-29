# LAKE: export the current heights of both range landscapes (final + layer 0) for the basin carve.
import unreal, json
OUT = 'C:/Users/confido_employee/ue_scripts/lake/out'
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
lib = unreal.BRLakeEditorLibrary
info = {}
for lab, key in (('Landscape_RangeNear', 'near'), ('Landscape_Range', 'main')):
    # NOTE 'Landscape_Range' also matches '..Near' -> exact label check via describe
    d = lib.describe_landscape(world, lab)
    unreal.log('LAKE describe %s: %s' % (lab, d))
    r0 = lib.export_landscape_heights(world, lab, OUT + '/h_%s_final.r16' % key, True)
    r1 = lib.export_landscape_heights(world, lab, OUT + '/h_%s_l0.r16' % key, False)
    info[key] = {'describe': d, 'final': r0, 'layer0': r1}
    unreal.log('LAKE export %s: %s / %s' % (key, r0, r1))
json.dump(info, open(OUT + '/heights_info.json', 'w'), indent=1)
