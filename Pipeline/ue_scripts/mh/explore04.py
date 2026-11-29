# W9 MHGEN exploration 04 (Core Data installed): eye presets, groom catalog, skin synthesis + texture sampling smoke test.
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore
from mhlib import note, guard

mhlib.set_result_file("explore04.txt")
S = mhlib.sub()
ep = unreal.load_asset("/MetaHumanCharacter/Tools/EyePresets/EyePresets")
pres = guard(lambda: ep.get_editor_property("presets"))
out = {}
for i, p in enumerate(pres or []):
    out[str(i)] = guard(p.export_text)
mhlib.dump_json("eye_presets.json", out)
note("eye presets", n=len(out), names=list(out.keys()))
ar = unreal.AssetRegistryHelpers.get_asset_registry()
cat = {}
for sub in ["Hair", "Eyebrows", "Beards", "Mustaches", "Eyelashes", "Peachfuzz"]:
    f = unreal.ARFilter(package_paths=["/MetaHumanCharacter/Optional/Grooms/Bindings/%s" % sub], recursive_paths=True)
    cat[sub] = sorted(set(str(a.asset_name) + " | " + str(a.asset_class_path.asset_name) for a in ar.get_assets(f)))
mhlib.dump_json("groom_catalog_raw.json", cat)
note("grooms", n={k: len(v) for k, v in cat.items()})
f = unreal.ARFilter(package_paths=["/MetaHumanCharacter/Optional/Presets"], recursive_paths=True)
note("presets", a=sorted(set(str(a.package_name) for a in ar.get_assets(f)))[:80])
# skin synthesis smoke test on m01h
ch = unreal.load_asset("/Game/BRHumanMH/m01h/MHC_m01h")
if S.try_add_object_to_edit(ch):
    try:
        ss = ch.get_editor_property("skin_settings")
        S.commit_skin_settings(ch, ss)
        texs = ch.get_editor_property("synthesized_face_textures")
        note("synth textures", keys=[str(k) for k in texs.keys()], tex=[str(t.get_name()) + " %dx%d" % (t.blueprint_get_size_x(), t.blueprint_get_size_y()) for t in texs.values() if t])
        ul = unreal.GeometryScript_List.convert_array_to_uv_list([unreal.Vector2D(0.5, 0.5), unreal.Vector2D(0.3, 0.6)])
        for k, t in texs.items():
            r = guard(unreal.GeometryScript_TextureUtils.sample_texture2d_at_uv_positions, ul, t, unreal.GeometryScriptTextureSamplingOptions())
            note("sample %s" % k, r=str(r)[:300])
            if r:
                cl = [x for x in (r if isinstance(r, tuple) else (r,)) if isinstance(x, unreal.GeometryScriptColorList)]
                if cl:
                    note("colors", c=[[c.r, c.g, c.b] for c in unreal.GeometryScript_List.convert_color_list_to_array(cl[0])])
            break
    finally:
        S.remove_object_to_edit(ch)
note("DONE")
