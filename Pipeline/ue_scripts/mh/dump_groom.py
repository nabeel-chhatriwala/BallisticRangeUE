# W9 MHGEN: dump groom LOD / cards / material setup (why long-hair grooms render as red planes in game)
import sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, guard
mhlib.set_result_file("dump_groom.txt")
for p in ["/Game/BRHumanMH/f02/MH_f02/Grooms/Hair_M_BobStraight", "/Game/BRHumanMH/f03h/MH_f03h/Grooms/Hair_S_LowPonytail",
          "/Game/BRHumanMH/m01h/MH_m01h/Grooms/Hair_S_CurlyFade"]:
    g = unreal.load_asset(p)
    if not g:
        note("missing " + p); continue
    for prop in ["hair_groups_lod", "hair_groups_cards", "hair_groups_meshes", "hair_groups_materials", "hair_groups_rendering", "lod_mode", "auto_lod_bias", "enable_simulation_cache", "hair_groups_info"]:
        v = guard(lambda: g.get_editor_property(prop))
        if isinstance(v, (list, tuple)) or hasattr(v, "__len__") and not isinstance(v, str):
            try:
                v = [x.export_text() for x in v]
            except Exception:
                pass
        note("%s %s" % (p.split("/")[-1], prop), v=str(v)[:2500])
note("DONE")
