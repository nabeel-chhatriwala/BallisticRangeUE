# LOOK: per-variant hair atlas = card columns (T_BRH2_HairCards_base.png, 4096x2048) + the MakeHuman painted proxy texture at x=1792
# usage: python3 compose_hair.py <variant id>   (reads manifest.json materials.hair.D_orig)
import sys, json
from PIL import Image
R = "/mnt/c/Users/confido_employee/ue_assets_human2/"
vid = sys.argv[1]
m = json.load(open(R + vid + "/manifest.json"))
orig = m["materials"]["hair"].get("D_orig")
base = Image.open(R + "tex/T_BRH2_HairCards_base.png").convert("RGBA")
if orig:
    mh = Image.open(R + "tex/" + orig).convert("RGBA").resize((2048, 2048), Image.LANCZOS)
    base.paste(mh, (1792, 0))
base.save(R + "tex/T_BRH2_Hair_%s_D.png" % vid)
print("hair atlas", vid, orig)
