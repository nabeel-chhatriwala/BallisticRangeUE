# W9 MHGEN stage functions (MetaHuman Creator settings, grooms, cloud rig/textures, assembly). Used by mh_build.py / face_job.py.
import json, os
import unreal, mhlib, mhcore
from mhlib import note, guard

MH = mhcore.MH
SPEC = json.load(open(os.path.join(MH, "mh_spec.json")))
OPTS = {}
S = mhlib.sub()
EAL = unreal.EditorAssetLibrary


def iris_props(base, name):
    ir = SPEC["iris"].get(name, {})
    for k, v in ir.items():
        if k.startswith("_"):
            continue
        if k == "pattern":
            base.pattern = getattr(type(base.pattern), v)
        else:
            setattr(base, k, v)
    return base


def stage_eyes(ch, sp):
    es = ch.get_editor_property("eyes_settings")
    for side in ("eye_left", "eye_right"):
        e = getattr(es, side)
        e.iris = iris_props(e.iris, sp["eyes"])
        setattr(es, side, e)
    guard(S.commit_eyes_settings, ch, es)
    note("eyes", iris=sp["eyes"])


def stage_lashes(ch, sp):
    hm = ch.get_editor_property("head_model_settings")
    el = hm.eyelashes
    el.type = getattr(unreal.MetaHumanCharacterEyelashesType, sp.get("eyelashes", "SHORT_FINE"))
    hm.eyelashes = el
    guard(S.commit_head_model_settings, ch, hm)
    note("lashes", t=sp.get("eyelashes"))


def stage_skin(ch, sp):
    ss = ch.get_editor_property("skin_settings")
    sk = ss.skin
    st = sp.get("skin", {})
    if "u" in st:
        sk.u = st["u"]; sk.v = st["v"]
    if "face_texture_index" in st:
        sk.face_texture_index = st["face_texture_index"]
    if "roughness" in st:
        sk.roughness = st["roughness"]
    ss.skin = sk
    fr = sp.get("freckles")
    if fr:
        f = ss.freckles
        f.mask = getattr(unreal.MetaHumanCharacterFrecklesMask, fr["mask"])
        for k in ("density", "strength", "saturation", "tone_shift"):
            setattr(f, k, fr[k])
        ss.freckles = f
    guard(S.commit_skin_settings, ch, ss)
    note("skin", u=sk.u, v=sk.v, face_tex=sk.face_texture_index, freckles=bool(fr))


GROOM_SLOTS = {"Hair": "Hair", "Eyebrows": "Eyebrows", "Beard": "Beards", "Mustache": "Mustaches", "Eyelashes": "Eyelashes", "Peachfuzz": "Peachfuzz"}


def groom_catalog():
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    guard(ar.scan_paths_synchronous, ["/MetaHumanCharacter/Optional/Grooms"], True)
    cat = {}
    for slot, sub in GROOM_SLOTS.items():
        f = unreal.ARFilter(package_paths=["/MetaHumanCharacter/Optional/Grooms/Bindings/%s" % sub], recursive_paths=True,
                            class_paths=[unreal.MetaHumanWardrobeItem.static_class().get_class_path_name()])
        cat[slot] = sorted([(str(a.asset_name), str(a.package_name)) for a in ar.get_assets(f)])
    mhlib.dump_json("groom_catalog.json", cat)
    return cat


def _choose(items, prefs):
    names = [n for n, _ in items]
    for p in prefs or []:
        for n, pk in items:
            if n.lower() == ("wi_" + p).lower() or n.lower() == p.lower():
                return pk
        toks = [t for t in p.lower().replace("-", "_").split("_") if t]
        for n, pk in items:
            if all(t in n.lower() for t in toks):
                return pk
    return None


def stage_grooms(ch, sp):
    cat = groom_catalog()
    note("groom catalog", n={k: len(v) for k, v in cat.items()})
    h = sp["hair"]
    want = {"Hair": h.get("groom_pref"), "Eyebrows": h.get("eyebrows"), "Eyelashes": [h["eyelashes_groom"]] if h.get("eyelashes_groom") else None, "Peachfuzz": [],
            "Beard": [h["beard"]] if h.get("beard", "none") != "none" else [], "Mustache": [h["mustache"]] if h.get("mustache", "none") != "none" else []}
    pc = S.get_preview_collection(ch)
    keys = {}
    for slot, prefs in want.items():
        if prefs is None or not cat.get(slot):
            continue
        pk = _choose(cat[slot], prefs) if prefs else None
        if not pk:
            guard(pc.default_instance.set_single_slot_selection, slot_name=slot, item_key=unreal.MetaHumanPaletteItemKey())
            note("groom none (slot cleared)", slot=slot, prefs=prefs)
            continue
        wi = unreal.load_asset(pk)
        key = pc.try_add_item_from_wardrobe_item(slot_name=slot, wardrobe_item=wi)
        if key is None:
            note("groom add failed", slot=slot, pk=pk); continue
        ok_ = guard(pc.default_instance.set_single_slot_selection, slot_name=slot, item_key=key)
        if ok_ is False:
            note("groom select failed", slot=slot, pk=pk); continue
        keys[slot] = key
        note("groom", slot=slot, item=pk)
    S.on_edit_preview_collection(ch)
    S.assemble_for_preview(ch)
    # hair colour from the BR tint (sRGB): melanin from luminance, redness from r/g, grey for the older variants
    t = h.get("tint_srgb", [0.1, 0.08, 0.06])
    lum = 0.2126 * t[0] + 0.7152 * t[1] + 0.0722 * t[2]
    grey = h.get("grey", 0.0)
    # MetaHuman hair melanin: ~0.15 blond, ~0.4 light-medium brown, ~0.7 dark brown, 0.9+ black (LEAD review 07:1x: 0.62
    # read near-black for m01h's light-medium brown). sRGB luminance of the BR tint: 0.24 -> 0.42, 0.087 -> 0.82, 0.04 -> 0.95
    mel = max(0.08, min(1.0, 1.05 - 2.6 * lum))
    red = max(0.0, min(1.0, (t[0] - t[2]) / max(0.05, t[0]) * 0.55))
    if grey > 0:  # grey hair: the BR tint is the mixed colour; keep a mid-brown base and whiten it
        mel = 0.55; red = 0.1
    pvals = {"Melanin": mel, "Redness": red, "Whiteness": grey, "SaltAndPepper": grey}
    if h.get("melanin") is not None:
        pvals["Melanin"] = h["melanin"]
    for slot, key in keys.items():
        params = pc.default_instance.get_instance_parameters(item_path=unreal.MetaHumanPaletteItemPath(item_key=key))
        names = [str(p.name) for p in params]
        for p in params:
            n = str(p.name)
            if n in pvals and p.type == unreal.MetaHumanCharacterInstanceParameterType.FLOAT:
                p.set_float(value=pvals[n])
        note("groom params", slot=slot, names=names, set={k: round(v, 3) for k, v in pvals.items() if k in names})
    S.on_edit_preview_collection(ch)


def stage_rig(ch):
    p = unreal.MetaHumanCharacterAutoRiggingRequestParams()
    p.blocking = True
    p.report_progress = False
    p.rig_type = getattr(unreal.MetaHumanRigType, OPTS.get("rig", SPEC["common"]["rig"]))
    S.request_auto_rigging(ch, p)
    note("rig requested+returned", can_build=S.can_build_meta_human(ch, False))


def set_tex_resolutions(ch, face="4", body="1"):
    """Face maps at 4K (brief: no 8K), body maps at the lowest (the BR body is used, not the MetaHuman body)."""
    ss = ch.get_editor_property("skin_settings")
    r = ss.desired_texture_sources_resolutions
    E = type(r.face_albedo)
    names = [n for n in dir(E) if n.isupper()]
    def pick(tag):
        c = [n for n in names if tag in n.replace("_", "")]
        return getattr(E, c[0]) if c else None
    f = pick(face + "K"); b = pick(body + "K") or pick("1K") or pick("2K")
    for k in ("face_albedo", "face_normal", "face_cavity", "face_animated_maps"):
        if f is not None:
            setattr(r, k, f)
    for k in ("body_albedo", "body_normal", "body_cavity", "body_masks"):
        if b is not None:
            setattr(r, k, b)
    ss.desired_texture_sources_resolutions = r
    ch.set_editor_property("skin_settings", ss) if False else None
    S.commit_skin_settings(ch, ss)
    note("tex resolutions", enum=names, face=str(f), body=str(b))


def stage_tex(ch):
    p = unreal.MetaHumanCharacterTextureRequestParams()
    p.blocking = True
    p.report_progress = False
    S.request_texture_sources(ch, p)
    note("textures", high_res=ch.get_editor_property("has_high_resolution_textures"))


def stage_build(ch, v):
    b = unreal.MetaHumanCharacterEditorBuildParameters()
    c = SPEC["common"]["build"]
    b.pipeline_type = getattr(unreal.MetaHumanDefaultPipelineType, OPTS.get("pipeline", c["pipeline"]))
    b.pipeline_quality = getattr(unreal.MetaHumanQualityLevel, OPTS.get("quality", c["quality"]))
    b.absolute_build_path = "/Game/BRHumanMH/%s" % v
    b.common_folder_path = c["common_folder"]
    b.name_override = "MH_%s" % v
    b.enable_wardrobe_item_validation = False
    ok = S.can_build_meta_human(ch, True)
    note("can_build=%s" % ok)
    old = "/Game/BRHumanMH/%s/MH_%s" % (v, v)
    if ok and EAL.does_directory_exist(old):
        note("clean previous assembly", deleted=EAL.delete_directory(old))
    if ok:
        S.build_meta_human(ch, b)
        note("build done")


