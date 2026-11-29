# W4 BLOOD: compile my materials with a real RHI and print errors + statistics (read-only, saves nothing)
import unreal
MEL = unreal.MaterialEditingLibrary
for n in ("M_BRB_Drop", "M_BRB_Stain", "M_BRB_Pool", "M_BRB_Zone", "M_BRB_Dot", "M_BRB_Splat", "M_BRB_WoundPlug", "M_BRB_TestSkin"):
    m = unreal.load_asset("/Game/BRHuman/Blood/" + n)
    if not m:
        unreal.log("BRBCHK %s missing" % n)
        continue
    MEL.recompile_material(m)
    try:
        st = MEL.get_statistics(m)
        unreal.log("BRBCHK %s ps %d vs %d samplers %d pixel-tex-samples %d vertex-tex-samples %d" % (n, st.num_pixel_shader_instructions, st.num_vertex_shader_instructions,
                   st.num_samplers, st.num_pixel_texture_samples, st.num_vertex_texture_samples))
    except Exception as ex:
        unreal.log("BRBCHK %s stats failed %s" % (n, ex))
unreal.log("BRBCHK done")
