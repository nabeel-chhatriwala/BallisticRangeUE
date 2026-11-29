# W9 MHGEN: list the parameters of the MetaHuman hair materials (to bake hair colour into the per-face groom MIs)
import sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, guard
mhlib.set_result_file("dump_hairmat.txt")
MEL = unreal.MaterialEditingLibrary
for p in ["/Game/BRHumanMH/Common/Materials/MI_Hair", "/Game/BRHumanMH/Common/Materials/MI_Hair_Cards", "/Game/BRHumanMH/Common/Materials/MI_Facial_Hair",
          "/Game/BRHumanMH/Common/Materials/MI_Hair_Helmet", "/Game/BRHumanMH/m01h/MH_m01h/Grooms/MI_WI_Hair_S_CurlyFade_Hair"]:
    m = unreal.load_asset(p)
    if not m:
        note("missing " + p); continue
    note(p, scalars=[str(x) for x in guard(MEL.get_scalar_parameter_names, m) or []], vectors=[str(x) for x in guard(MEL.get_vector_parameter_names, m) or []],
         statics=[str(x) for x in guard(MEL.get_static_switch_parameter_names, m) or []],
         parent=str(m.get_editor_property("parent").get_path_name()) if hasattr(m, "get_editor_property") and m.get_class().get_name() != "Material" else None,
         set_scalars={str(x.parameter_info.name): x.parameter_value for x in m.get_editor_property("scalar_parameter_values")} if m.get_class().get_name() != "Material" else None)
g = unreal.load_asset("/Game/BRHumanMH/m01h/MH_m01h/Grooms/Hair_S_CurlyFade")
if g:
    note("groom", props=[p for p in dir(g) if "card" in p.lower() or "lod" in p.lower() or "material" in p.lower()][:40])
    note("groom lods", lods=str(guard(lambda: g.get_editor_property("hair_groups_lod")))[:2000])
note("DONE")
