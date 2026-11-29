# W8 FACE: switch the in-game variants' head (and severed head) to the face-rigged meshes in /Game/BRHuman3 (on), or back to
# the shipped ones (off). Data only: Config/BRData/Human/variants.json, sections[name=head].mesh + sever.neck.severedLimb.
#   python3 switch_faces.py <variants.json> on|off [ids...]
# Every other field (body, other sections, caps, PA, position maps, materials) is untouched, so blood / wound masks, gore caps
# and physics behave exactly as before.
import json, sys, os
path, mode = sys.argv[1], sys.argv[2]
ids = sys.argv[3:] or [l.strip() for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "face_list.txt")) if l.strip()]
d = json.load(open(path))
V = d["variants"]


def ship(vid):
    return ("/Game/BRHuman2/" if vid.endswith("h") else "/Game/BRHuman/") + vid


for vid in ids:
    v = V[vid]
    base = ("/Game/BRHuman3/" + vid) if mode == "on" else ship(vid)
    head = "%s/SKM_BRH_%s_head.SKM_BRH_%s_head" % (base, vid, vid)
    sev = "%s/Sev/SKM_BRH_%s_head_sev.SKM_BRH_%s_head_sev" % (base, vid, vid)
    n = 0
    for s in v["sections"]:
        if s["name"] == "head":
            s["mesh"] = head
            n += 1
    if "neck" in v.get("sever", {}):
        v["sever"]["neck"]["severedLimb"] = sev
    print(vid, mode, "head sections:", n, head)
open(path, "w").write(json.dumps(d, indent=1))
