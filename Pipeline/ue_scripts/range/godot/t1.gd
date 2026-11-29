extends SceneTree
func _initialize() -> void:
	print("T1 start; Fx autoload=", root.has_node("Fx"))
	var n := Node3D.new()
	n.name = "R"
	var mi := MeshInstance3D.new()
	mi.name = "box_frame"
	var bm := BoxMesh.new()
	bm.size = Vector3(1, 2, 3)
	var st := SurfaceTool.new()
	st.create_from(bm, 0)
	var am := st.commit()
	var mat := StandardMaterial3D.new()
	mat.resource_name = "role_x"
	am.surface_set_material(0, mat)
	mi.mesh = am
	n.add_child(mi)
	print("T1 arrays verts=", (am.surface_get_arrays(0)[Mesh.ARRAY_VERTEX] as PackedVector3Array).size())
	var doc := GLTFDocument.new()
	var state := GLTFState.new()
	var e := doc.append_from_scene(n, state)
	var e2 := doc.write_to_filesystem(state, "/mnt/c/Users/confido_employee/ue_scripts/range/dump/t1.glb")
	print("T1 export ", e, " ", e2)
	quit()
