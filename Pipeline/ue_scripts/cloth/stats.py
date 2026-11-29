import unreal
L = lambda s: unreal.log("MHCLOTH " + s)
MEL = unreal.MaterialEditingLibrary
for p in ("/Game/BRHuman2/Materials/M_BRH_Cloth", "/Game/BRHuman/Materials/M_BRH_Cloth", "/Game/BRHuman/Slice/M_BRS_Cloth", "/Game/BRHumanCloth/Materials/M_BRHC_Cloth",
          "/Game/BRHuman2/Materials/M_BRH_Skin"):
    m = unreal.load_asset(p)
    st = MEL.get_statistics(m)
    L("%s: PS instr %s VS instr %s PS samples %s VS samples %s" % (p, st.num_pixel_shader_instructions, st.num_vertex_shader_instructions, st.num_pixel_texture_samples, st.num_vertex_texture_samples))
