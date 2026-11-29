# SURFACE: compile my masters with a real RHI and print the errors (read-only, saves nothing)
import unreal
MEL = unreal.MaterialEditingLibrary
for n in ("M_BRS_Interior", "M_BRS_Wrap_PBR", "M_BRS_ImpactDecal", "M_BRS_GlassMark", "M_BRS_Wrap_Default"):
    m = unreal.load_asset("/Game/BRDestruction/Surface/" + n)
    MEL.recompile_material(m)
    try:
        st = MEL.get_statistics(m)
        unreal.log("MATERR %s stats ps %d vs %d samplers %d" % (n, st.num_pixel_shader_instructions, st.num_vertex_shader_instructions, st.num_samplers))
    except Exception as ex:
        unreal.log("MATERR %s stats failed %s" % (n, ex))
unreal.log("MATERR done")
