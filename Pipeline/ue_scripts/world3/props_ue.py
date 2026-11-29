# WORLD3 Poly Haven props: swap the 1K glTF textures of the Range_Structures prop MIs (MI_BR_<model>_*) for the same CC0
# Poly Haven maps at 2K/4K (fetch.py phmodeltex; same UVs -> same meshes). ARM = Poly Haven *_arm (R AO, G rough, B metal),
# normal = *_nor_gl with green flipped (M_BR_PBR expects DirectX).  Old values -> props_backup.json (revert_props.py).
# run.sh cpu props_ue.py
import json, os, re, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *

DL = "C:/Users/confido_employee/ue_assets_world/dl"
PLAN = json.load(open(HERE + "/ph_props_plan.json"))
INV = json.load(open(HERE + "/inv.json"))
BK = HERE + "/props_backup.json"
backup = json.load(open(BK)) if os.path.exists(BK) else {}
SKIP_SMALL = 0.3            # m: props smaller than this keep their textures (1K = 3000+ px/m already)
size = {}
mis = {}
for k, e in INV["meshes"].items():
    if "/Models/props/" not in k:
        continue
    pid = k.split("/Models/props/")[1].split("/")[0]
    size[pid] = max(size.get(pid, 0), max(e["size_cm"]) / 100.0)
    for m in e["mats"]:
        if m and m.get("tex"):
            mis.setdefault(pid, {})[m["path"].split(".")[0]] = m["tex"]
_tex = {}


def new_tex(pid, fname, kind):
    key = (pid, fname)
    if key in _tex:
        return _tex[key]
    dest = HERO + "/PropTex/" + pid
    stem = "T_" + os.path.splitext(fname)[0]
    path = dest + "/" + stem
    if not eal.does_asset_exist(path):
        imp(DL + "/" + pid + "/" + fname, dest, name=stem, save=False)
    t = eal.load_asset(path)
    if kind == "arm":
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    elif kind == "nrm":
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property("flip_green_channel", True)
    eal.save_loaded_asset(t)
    _tex[key] = t
    return t


def find(pid, base, kind, res):
    """Poly Haven file for an old texture base name, e.g. Barrel_01_explosive_diff -> Barrel_01_explosive_diff_2k.jpg"""
    files = os.listdir(DL + "/" + pid) if os.path.isdir(DL + "/" + pid) else []
    cands = [base, re.sub(r"\d+$", "", base)]
    for c in cands:
        for f in files:
            if f.startswith(c + "_" + res + ".") or f == c + "_" + res + ".jpg" or f == c + "_" + res + ".png":
                return f
    return None


first = True
n_mi = n_tex = 0
for pid, mm in sorted(mis.items()):
    if pid not in PLAN or size.get(pid, 0) < SKIP_SMALL:
        L("W3PROP skip %s (size %.2f m)" % (pid, size.get(pid, 0)))
        continue
    res = PLAN[pid]
    for mip, tex in mm.items():
        mi = eal.load_asset(mip)
        if mi is None:
            continue
        ch = {}
        for param, old in tex.items():
            if not old:
                continue
            on = old.split(".")[-1]
            if "-" in on and ("alpha" in on or "opacity" in on):
                continue                                   # diffuse+alpha combos: keep
            if param == "BaseColorTex":
                f = find(pid, on, "diff", res)
                kind = "diff"
            elif param == "NormalTex":
                f = find(pid, on, "nrm", res)
                kind = "nrm"
            elif param == "ARMTex":
                pre = re.split(r"_(metallic|metal|roughness|rough)(\d*)(-|$)", on)[0]
                f = find(pid, pre + "_arm", "arm", res) or find(pid, re.sub(r"\d+$", "", pre) + "_arm", "arm", res)
                kind = "arm"
            else:
                continue
            if not f:
                L("W3PROP WARN %s %s: no %s file for %s" % (pid, mi.get_name(), param, on))
                continue
            if first:
                ot = eal.load_asset(old.split(".")[0])
                L("W3PROP ref old %s srgb=%s comp=%s flip=%s" % (on, ot.get_editor_property("srgb"), ot.get_editor_property("compression_settings"),
                                                                 ot.get_editor_property("flip_green_channel")))
                first = False
            ch[param] = (new_tex(pid, f, kind), old.split(".")[0])
        if not ch:
            continue
        for param, (t, old) in ch.items():
            backup.setdefault(mip, {}).setdefault(param, old)
            MEL.set_material_instance_texture_parameter_value(mi, param, t)
            n_tex += 1
        if "ARMTex" in ch:
            backup.setdefault(mip, {}).setdefault("_scalars", {"UseARM": 1.0, "AOStrength": 1.0})
            MEL.set_material_instance_scalar_parameter_value(mi, "UseARM", 1.0)
            MEL.set_material_instance_scalar_parameter_value(mi, "AOStrength", 1.0)
        MEL.update_material_instance(mi)
        eal.save_loaded_asset(mi)
        n_mi += 1
        L("W3PROP %s %s <- %s" % (pid, mi.get_name(), {k: v[0].get_name() for k, v in ch.items()}))
json.dump(backup, open(BK, "w"), indent=1)
L("W3PROP DONE mis=%d textures=%d" % (n_mi, n_tex))
