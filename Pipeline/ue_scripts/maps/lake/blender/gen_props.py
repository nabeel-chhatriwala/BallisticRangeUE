# W14 LAKE props: regenerate the Map C "Elstrand Lake" prop GLBs + manifest (+ validation and preview sheets).
#   ~/tools/bin/blender -b --factory-startup --python /mnt/c/Users/confido_employee/ue_scripts/maps/lake/blender/gen_props.py -- [names...] [--no-preview]
# names: mesh names without the SM_Lake_ prefix (Reed_A, RowingBoat, ...) or groups (reeds, boats, fountain, railing,
# tents, flag, land, all). No names = all. Output: ue_assets_w14/lake/gen/SM_Lake_<Name>.glb + manifest.json;
# previews: ~/.cache/ue_destruction/wave14/lake/shots/blender_props.jpg + blender_reeds.jpg (lake_preview.py).
import sys, os, subprocess, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bpy
import lake_props_lib as L
import lake_veg as VEG
import lake_boats as BOATS
import lake_props as PROPS

FRAME = ("Blender frame: metres, Z up, length along +X (bounds/size below are in this frame). glTF export is Y-up; "
         "Unreal's glTF import mirrors Y (Blender +Y -> UE -Y). Materials are named slots only (flat base colour). "
         "UV0 world scale (1 UV = 1 m) on hard-surface meshes unless the notes say otherwise; grain/planks along u.")

BUILDERS = {
    "Reed_A": VEG.reed_a, "Reed_B": VEG.reed_b, "Reed_C": VEG.reed_c,
    "HayBale": VEG.hay_bale,
    "RowingBoat": BOATS.rowing_boat, "Dinghy": BOATS.dinghy, "Launch": BOATS.launch,
    "Mower": PROPS.mower, "Caravan": PROPS.caravan,
    "Tent_Ridge": PROPS.tent_ridge, "Tent_Dome": PROPS.tent_dome,
    "Flag": PROPS.flag, "FlagPole_6m": PROPS.flag_pole,
    "Railing_2m5": PROPS.railing_panel, "Railing_Post": PROPS.railing_post,
    "Fountain_RimSeg": PROPS.fountain_rim, "Fountain_Centre": PROPS.fountain_centre,
    "Fountain_Floor": PROPS.fountain_floor, "Fountain_Water": PROPS.fountain_water,
    "Buoy": PROPS.buoy,
}
GROUPS = {
    "reeds": ["Reed_A", "Reed_B", "Reed_C"],
    "boats": ["RowingBoat", "Dinghy", "Launch", "Buoy"],
    "fountain": ["Fountain_RimSeg", "Fountain_Centre", "Fountain_Floor", "Fountain_Water"],
    "railing": ["Railing_2m5", "Railing_Post"],
    "tents": ["Tent_Ridge", "Tent_Dome"],
    "flag": ["Flag", "FlagPole_6m"],
    "land": ["HayBale", "Mower", "Caravan"],
}


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    preview = "--no-preview" not in argv
    names = []
    for a in argv:
        if a.startswith("--"):
            continue
        a = a[len("SM_Lake_"):] if a.startswith("SM_Lake_") else a
        if a == "all":
            names += list(BUILDERS)
        elif a in GROUPS:
            names += GROUPS[a]
        elif a in BUILDERS:
            names.append(a)
        else:
            raise SystemExit("unknown prop %s (known: %s, groups %s)" % (a, ", ".join(BUILDERS), ", ".join(GROUPS)))
    names = list(dict.fromkeys(names)) or list(BUILDERS)
    recs = {}
    t0 = time.time()
    for n in names:
        t = time.time()
        full, rec = BUILDERS[n]()
        recs[full] = rec
        print("BUILT %s in %.1fs" % (full, time.time() - t))
    L.write_manifest(recs, FRAME)
    print("MANIFEST %s (%d meshes built in %.1fs)" % (L.MANIFEST, len(recs), time.time() - t0))
    if preview:
        cmd = [bpy.app.binary_path, "-b", "--factory-startup", "--python", os.path.join(HERE, "lake_preview.py"), "--"]
        subprocess.run(cmd, check=False)


if __name__ == "__main__":
    main()
