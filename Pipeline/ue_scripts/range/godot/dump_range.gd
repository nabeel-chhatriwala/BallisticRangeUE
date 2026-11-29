extends SceneTree
## Headless dump of the Godot range's placed content for the UE port (run with br-godot-lin --script <this>).
## Writes into OUT: places.json (glb/gltf scene placements), proc_<cat>.glb (procedural meshes in WORLD space,
## material slots named by role), mm_meshes.glb + mm.json + mm_<k>.f32 (MultiMesh meshes + instance transforms),
## materials.json (role -> Godot material description), labels.json, decals.json, berms.json, stats.json.
## Transforms: 12 floats = basis x, basis y, basis z (columns), origin (Godot metres, y up, downrange -z).

const OUT := "/mnt/c/Users/confido_employee/ue_scripts/range/dump/"
const SKIP_TOP := ["Vegetation", "Canopy"]

var w: Node3D
var rs: Object
var proto_meshes: Dictionary = {}
var roles: Dictionary = {}          # material instance id -> role name
var role_info: Dictionary = {}      # role -> dict
var role_mat: Dictionary = {}       # role -> blank StandardMaterial3D used in the export
var proc: Dictionary = {}           # cat -> Array of [mesh, Transform3D, name]
var places: Array = []
var mm_meshes: Dictionary = {}      # mesh instance id -> k
var mm_list: Array = []             # {k, cat, name, count, file}
var mm_export: Array = []           # [mesh, name]
var mm_all := PackedFloat32Array()  # all MultiMesh instance transforms (12 floats each) -> mm.f32
var labels: Array = []
var decals: Array = []
var berms: Array = []
var stats: Dictionary = {}


func _initialize() -> void:
	OS.set_environment("BR_S_NO_SET", "1")
	_run.call_deferred()


func _xf(t: Transform3D) -> Array:
	var b := t.basis
	return [b.x.x, b.x.y, b.x.z, b.y.x, b.y.y, b.y.z, b.z.x, b.z.y, b.z.z, t.origin.x, t.origin.y, t.origin.z]


func _jv(v: Variant) -> Variant:
	if v is Vector3:
		return [v.x, v.y, v.z]
	if v is Vector2:
		return [v.x, v.y]
	if v is Color:
		return [v.r, v.g, v.b, v.a]
	if v is Transform3D:
		return _xf(v)
	if v is Array:
		var a := []
		for e in v:
			a.append(_jv(e))
		return a
	if v is Dictionary:
		var d := {}
		for k in v:
			d[str(k)] = _jv(v[k])
		return d
	if v is Resource:
		return (v as Resource).resource_path
	if v is Object:
		return str(v)
	return v


func _run() -> void:
	var t0 := Time.get_ticks_msec()
	w = (load("res://range/range.tscn") as PackedScene).instantiate()
	w.set_meta("br_puts", [])
	w.set_meta("br_multi", [])
	root.add_child(w)
	print("DUMP world built %d ms" % (Time.get_ticks_msec() - t0))
	# patched RangeSet: logs every put()/multi() before building it
	var src := FileAccess.get_file_as_string("res://range/range_set.gd")
	src = src.replace("class_name RangeSet\n", "")
	var a1 := "\tvar n := Node3D.new()\n\tn.name = \"%s_%d\" % [String(p[\"name\"]), stats[\"props\"]]\n"
	var a2 := "\tif p.is_empty() or xforms.is_empty():\n\t\treturn\n"
	if not src.contains(a1) or not src.contains(a2):
		print("DUMP ERROR patch anchors not found")
		quit(2)
		return
	src = src.replace(a1, "\tw.get_meta(\"br_puts\").append({\"id\": id, \"xf\": g.global_transform * xf, \"o\": o, \"g\": String(g.name)})\n" + a1)
	src = src.replace(a2, a2 + "\tw.get_meta(\"br_multi\").append({\"id\": id, \"xforms\": xforms.map(func(x): return g.global_transform * x), \"o\": o, \"g\": String(g.name)})\n")
	var gd := GDScript.new()
	gd.source_code = src
	var err := gd.reload()
	if err != OK:
		print("DUMP ERROR set script reload %d" % err)
		quit(2)
		return
	rs = gd.new()
	rs.build(w, w.get_node("Structures"))
	print("DUMP set built %d ms; puts %d multi %d" % [Time.get_ticks_msec() - t0, w.get_meta("br_puts").size(), w.get_meta("br_multi").size()])
	for id in rs.get("_protos"):
		var p: Dictionary = rs.get("_protos")[id]
		if p.is_empty():
			continue
		for part in p["parts"]:
			proto_meshes[(part["mesh"] as Mesh).get_instance_id()] = true
	var tops := []
	for c in w.get_children():
		tops.append("%s:%s" % [c.name, c.get_class()])
	print("DUMP tops ", tops)
	_walk(w, "")
	_set_places()
	_write()
	print("DUMP done %d ms" % (Time.get_ticks_msec() - t0))
	quit(0)


func _count(key: String, n: int = 1) -> void:
	stats[key] = int(stats.get(key, 0)) + n


func _walk(n: Node, top: String) -> void:
	for c in n.get_children():
		var t := top
		if n == w:
			t = String(c.name)
			if t in SKIP_TOP:
				continue
		if t == "Terrain":
			if c is MeshInstance3D and String(c.name).begins_with("B_"):
				berms.append({"name": String(c.name), "xf": _xf((c as Node3D).global_transform)})
			continue
		var vis := (c as Node3D).is_visible_in_tree() if c is Node3D else true
		if c is Node3D and (c as Node3D).scene_file_path.get_extension() in ["glb", "gltf"]:
			places.append({"file": (c as Node3D).scene_file_path, "xf": _xf((c as Node3D).global_transform), "cat": t,
				"name": String(c.name), "nodes": null, "visible": vis, "aabb": _world_aabb(c)})
			_count("place:" + t)
			continue
		if c is MeshInstance3D:
			var mi := c as MeshInstance3D
			if mi.mesh != null and not proto_meshes.has(mi.mesh.get_instance_id()):
				if vis:
					_add_proc(mi, t)
				else:
					_count("hidden_mesh:" + t)
		elif c is MultiMeshInstance3D:
			var mmi := c as MultiMeshInstance3D
			if mmi.multimesh and mmi.multimesh.mesh and not proto_meshes.has(mmi.multimesh.mesh.get_instance_id()):
				if vis:
					_add_mm(mmi, t)
				else:
					_count("hidden_mm:" + t)
		elif c is Label3D:
			var l := c as Label3D
			labels.append({"text": l.text, "xf": _xf(l.global_transform), "pixel_size": l.pixel_size, "font_size": l.font_size,
				"modulate": _jv(l.modulate), "cat": t, "font": l.font.resource_path if l.font else ""})
		elif c is Decal:
			var d := c as Decal
			if vis:
				decals.append({"xf": _xf(d.global_transform), "size": _jv(d.size), "tex": d.texture_albedo.resource_path if d.texture_albedo else "",
					"modulate": _jv(d.modulate), "upper_fade": d.upper_fade, "lower_fade": d.lower_fade, "cat": t})
		_walk(c, t)


func _world_aabb(n: Node) -> Array:
	var bb := AABB()
	var first := true
	for m in n.find_children("*", "MeshInstance3D", true, false):
		var mi := m as MeshInstance3D
		if mi.mesh == null or String(mi.name).ends_with("-colonly"):
			continue
		var b: AABB = mi.global_transform * mi.mesh.get_aabb()
		bb = b if first else bb.merge(b)
		first = false
	return [] if first else [bb.position.x, bb.position.y, bb.position.z, bb.end.x, bb.end.y, bb.end.z]


func _role(m: Material) -> String:
	if m == null:
		return "none"
	var key := m.get_instance_id()
	if roles.has(key):
		return roles[key]
	var info := {"class": m.get_class(), "name": m.resource_name, "path": m.resource_path}
	var hint := "mat"
	if m is ShaderMaterial:
		var sm := m as ShaderMaterial
		var sp := sm.shader.resource_path if sm.shader else ""
		info["shader"] = sp
		hint = sp.get_file().get_basename() if sp != "" else "shader"
		var params := {}
		if sm.shader:
			for u in sm.shader.get_shader_uniform_list():
				var nm: String = u["name"]
				var v: Variant = sm.get_shader_parameter(nm)
				if v == null or v is PackedVector2Array or v is PackedFloat32Array or v is Array:
					continue
				params[nm] = _jv(v)
		info["params"] = params
	elif m is BaseMaterial3D:
		var b := m as BaseMaterial3D
		hint = m.resource_name if m.resource_name != "" else "std"
		info["albedo"] = _jv(b.albedo_color)
		info["albedo_tex"] = b.albedo_texture.resource_path if b.albedo_texture else ""
		info["normal_tex"] = b.normal_texture.resource_path if (b.normal_enabled and b.normal_texture) else ""
		info["rough"] = b.roughness
		info["metal"] = b.metallic
		info["rough_tex"] = b.roughness_texture.resource_path if b.roughness_texture else ""
		info["rough_ch"] = b.roughness_texture_channel
		info["metal_tex"] = b.metallic_texture.resource_path if b.metallic_texture else ""
		info["ao_tex"] = b.ao_texture.resource_path if (b.ao_enabled and b.ao_texture) else ""
		info["triplanar"] = b.uv1_triplanar
		info["uv1_scale"] = _jv(b.uv1_scale)
		info["transparency"] = b.transparency
		info["cull"] = b.cull_mode
		info["emission"] = _jv(b.emission) if b.emission_enabled else null
		info["vertex_color"] = b.vertex_color_use_as_albedo
		info["shading"] = b.shading_mode
	var role := "%s_%d" % [hint.validate_node_name().replace(" ", "_").replace(".", "_").replace("-", "_"), role_info.size()]
	roles[key] = role
	role_info[role] = info
	var bm := StandardMaterial3D.new()
	bm.resource_name = role
	role_mat[role] = bm
	return role


func _export_mesh(src: Mesh, gi: GeometryInstance3D) -> ArrayMesh:
	var am := ArrayMesh.new()
	for s in src.get_surface_count():
		var arr := src.surface_get_arrays(s)
		if arr.is_empty() or arr[Mesh.ARRAY_VERTEX] == null or (arr[Mesh.ARRAY_VERTEX] as PackedVector3Array).is_empty():
			continue
		var m: Material = null
		if gi is MeshInstance3D:
			m = (gi as MeshInstance3D).get_active_material(s)
		else:
			m = gi.material_override if gi.material_override else src.surface_get_material(s)
		var role := _role(m)
		var c0: Variant = arr[Mesh.ARRAY_CUSTOM0]
		if c0 is PackedByteArray:
			c0 = (c0 as PackedByteArray).to_float32_array()
			arr[Mesh.ARRAY_CUSTOM0] = c0
		if role.begins_with("target_frame") and c0 is PackedFloat32Array and (c0 as PackedFloat32Array).size() == (arr[Mesh.ARRAY_VERTEX] as PackedVector3Array).size() * 4:
			_split_modes(am, arr, role)
			continue
		for ci in [Mesh.ARRAY_CUSTOM0, Mesh.ARRAY_CUSTOM1, Mesh.ARRAY_CUSTOM2, Mesh.ARRAY_CUSTOM3]:
			arr[ci] = null
		var prim := (src as ArrayMesh).surface_get_primitive_type(s) if src is ArrayMesh else Mesh.PRIMITIVE_TRIANGLES
		am.add_surface_from_arrays(prim, arr)
		am.surface_set_material(am.get_surface_count() - 1, role_mat.get(role))
	return am


## target_frame.gdshader picks the material per face from CUSTOM0.a (mode 0 enamel steel, 1 weld, 2 rebar, 3 board
## paint, 4 wood stake): one surface + role "<role>_m<mode>" per mode.
func _split_modes(am: ArrayMesh, arr: Array, role: String) -> void:
	var V: PackedVector3Array = arr[Mesh.ARRAY_VERTEX]
	var N: PackedVector3Array = arr[Mesh.ARRAY_NORMAL] if arr[Mesh.ARRAY_NORMAL] != null else PackedVector3Array()
	var U: PackedVector2Array = arr[Mesh.ARRAY_TEX_UV] if arr[Mesh.ARRAY_TEX_UV] != null else PackedVector2Array()
	var C: PackedFloat32Array = arr[Mesh.ARRAY_CUSTOM0]
	var I: PackedInt32Array = arr[Mesh.ARRAY_INDEX] if arr[Mesh.ARRAY_INDEX] != null else PackedInt32Array()
	var ntri := (I.size() if I.size() > 0 else V.size()) / 3
	var by_mode: Dictionary = {}
	for t in ntri:
		var ids := [t * 3, t * 3 + 1, t * 3 + 2]
		if I.size() > 0:
			ids = [I[t * 3], I[t * 3 + 1], I[t * 3 + 2]]
		var mode := int(C[ids[0] * 4 + 3] * 4.0 + 0.5)
		if not by_mode.has(mode):
			by_mode[mode] = [[], [], []]
		var b: Array = by_mode[mode]
		for k in ids:
			(b[0] as Array).append(V[k])
			if N.size() > 0:
				(b[1] as Array).append(N[k])
			if U.size() > 0:
				(b[2] as Array).append(U[k])
	for mode in by_mode:
		var b: Array = by_mode[mode]
		var na := []
		na.resize(Mesh.ARRAY_MAX)
		na[Mesh.ARRAY_VERTEX] = PackedVector3Array(b[0])
		if (b[1] as Array).size() > 0:
			na[Mesh.ARRAY_NORMAL] = PackedVector3Array(b[1])
		if (b[2] as Array).size() > 0:
			na[Mesh.ARRAY_TEX_UV] = PackedVector2Array(b[2])
		var r2 := "%s_m%d" % [role, mode]
		if not role_mat.has(r2):
			var bm := StandardMaterial3D.new()
			bm.resource_name = r2
			role_mat[r2] = bm
			role_info[r2] = {"class": "split", "of": role, "mode": mode}
		am.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, na)
		am.surface_set_material(am.get_surface_count() - 1, role_mat[r2])


func _add_proc(mi: MeshInstance3D, cat: String) -> void:
	var am := _export_mesh(mi.mesh, mi)
	if am.get_surface_count() == 0:
		return
	if not proc.has(cat):
		proc[cat] = []
	var nm := "P_%s_%03d_%s" % [cat, proc[cat].size(), String(mi.name).validate_node_name().left(24)]
	proc[cat].append([am, mi.global_transform, nm])
	_count("proc:" + cat)


func _add_mm(mmi: MultiMeshInstance3D, cat: String) -> void:
	var mm := mmi.multimesh
	var key := mm.mesh.get_instance_id()
	var cnt := mm.instance_count if mm.visible_instance_count < 0 else mm.visible_instance_count
	if cnt <= 0:
		return
	if not mm_meshes.has(key):
		var am := _export_mesh(mm.mesh, mmi)
		if am.get_surface_count() == 0:
			return
		mm_meshes[key] = mm_export.size()
		mm_export.append([am, "MM_%03d_%s" % [mm_export.size(), String(mm.mesh.resource_name if mm.mesh.resource_name != "" else mmi.name).validate_node_name().left(24)]])
	var k: int = mm_meshes[key]
	var buf := PackedFloat32Array()
	buf.resize(cnt * 12)
	var g := mmi.global_transform
	# headless (dummy RenderingServer): instances written with `mm.buffer = ...` only come back through mm.buffer
	var raw := mm.buffer
	var stride := 12 + (4 if mm.use_colors else 0) + (4 if mm.use_custom_data else 0)
	var from_buf := raw.size() >= cnt * stride
	_count("mm_from_buffer" if from_buf else "mm_from_get")
	for i in cnt:
		var it: Transform3D
		if from_buf:
			var o := i * stride
			it = Transform3D(Vector3(raw[o], raw[o + 4], raw[o + 8]), Vector3(raw[o + 1], raw[o + 5], raw[o + 9]),
				Vector3(raw[o + 2], raw[o + 6], raw[o + 10]), Vector3(raw[o + 3], raw[o + 7], raw[o + 11]))
		else:
			it = mm.get_instance_transform(i)
		var x: Array = _xf(g * it)
		for j in 12:
			buf[i * 12 + j] = x[j]
	var off := mm_all.size() / 12
	mm_all.append_array(buf)
	mm_list.append({"mesh": mm_export[k][1], "cat": cat, "name": String(mmi.name), "count": cnt, "offset": off,
		"shadow": mmi.cast_shadow, "vis_end": mmi.visibility_range_end})
	_count("mm_inst:" + cat, cnt)


## RangeSet put()/multi() logs -> glb placements (root transform + selected glTF node names), as RangeSet.proto() does.
func _set_places() -> void:
	var FIX: Dictionary = rs.get("FIX") if rs.get("FIX") != null else {}
	var sel_cache: Dictionary = {}
	var entries: Array = []
	for e in w.get_meta("br_puts"):
		entries.append([e["id"], [e["xf"]], e["o"], e["g"], "put"])
	for e in w.get_meta("br_multi"):
		entries.append([e["id"], e["xforms"], e["o"], e["g"], "multi"])
	for e in entries:
		var id: String = e[0]
		var o: Dictionary = e[2]
		var ck := id + "|" + str(o.get("prefix_exact", false)) + "|" + str(o.get("center", false)) + "|" + str(o.get("origin", ""))
		if not sel_cache.has(ck):
			sel_cache[ck] = _select(id, o, FIX)
		var s: Dictionary = sel_cache[ck]
		if s.is_empty():
			_count("set_missing:" + id)
			continue
		for x in e[1]:
			var xp: Transform3D = (x as Transform3D) * Transform3D(Basis.IDENTITY, s["shift"]) * Transform3D(Basis.from_scale(Vector3.ONE * float(s["scale"])), Vector3.ZERO)
			places.append({"file": s["file"], "xf": _xf(xp), "cat": "Set/" + String(e[3]), "name": id, "nodes": s["nodes"],
				"visible": true, "alb": s["alb"], "kind": e[4], "vis": o.get("vis", null)})
			_count("set_" + e[4])


func _select(id: String, o: Dictionary, FIX: Dictionary) -> Dictionary:
	var parts_id := id.split(":")
	var aid := parts_id[0]
	var sel := parts_id[1] if parts_id.size() > 1 else ""
	var path := ("res://range/models/structures/" + aid) if aid.ends_with(".glb") else ("res://range/models/props/" + aid + "/" + aid + ".gltf")
	if not ResourceLoader.exists(path):
		return {}
	var inst: Node = (load(path) as PackedScene).instantiate()
	var fx: Dictionary = FIX.get(aid, {})
	var sc: float = float(fx.get("scale", 1.0))
	var hide: Array = fx.get("hide", [])
	var nodes: Array = []
	var bb0 := AABB()
	var first := true
	for c in inst.find_children("*", "MeshInstance3D", true, false):
		var m := c as MeshInstance3D
		var nm := String(m.name)
		if m.mesh == null or nm in hide or nm.ends_with("-colonly"):
			continue
		if sel != "":
			if bool(o.get("prefix_exact", false)):
				if nm != sel:
					continue
			elif not nm.begins_with(sel):
				continue
		var xf: Transform3D = Transform3D(Basis.from_scale(Vector3.ONE * sc), Vector3.ZERO) * _xf_to(m, inst)
		nodes.append(nm)
		var b0: AABB = xf * m.mesh.get_aabb()
		bb0 = b0 if first else bb0.merge(b0)
		first = false
	inst.free()
	if nodes.is_empty():
		return {}
	var shift := Vector3.ZERO
	if o.has("origin"):
		shift = -(o["origin"] as Vector3)
	elif bool(o.get("center", false)):
		shift = Vector3(-bb0.get_center().x, 0.0, -bb0.get_center().z)
	return {"file": path, "nodes": nodes, "shift": shift, "scale": sc, "alb": float(fx.get("alb", 1.0))}


func _xf_to(n: Node3D, top: Node) -> Transform3D:
	var t := Transform3D.IDENTITY
	var c: Node = n
	while c != null and c != top:
		if c is Node3D:
			t = (c as Node3D).transform * t
		c = c.get_parent()
	return t


func _save_glb(items: Array, file: String, world_space: bool) -> void:
	var r := Node3D.new()
	r.name = "Root"
	for it in items:
		var mi := MeshInstance3D.new()
		mi.name = it[2] if world_space else it[1]
		mi.mesh = it[0]
		if world_space:
			mi.transform = it[1]
		r.add_child(mi)
	var doc := GLTFDocument.new()
	var st := GLTFState.new()
	var e1 := doc.append_from_scene(r, st)
	var e2 := doc.write_to_filesystem(st, OUT + file)
	print("DUMP glb %s nodes=%d err=%d/%d" % [file, items.size(), e1, e2])
	r.free()


func _store_json(file: String, data: Variant) -> void:
	var f := FileAccess.open(OUT + file, FileAccess.WRITE)
	f.store_string(JSON.stringify(_jv(data), " "))
	f.close()


func _write() -> void:
	for cat in proc:
		_save_glb(proc[cat], "proc_%s.glb" % String(cat).validate_node_name(), true)
	if not mm_export.is_empty():
		_save_glb(mm_export, "mm_meshes.glb", false)
	_store_json("places.json", places)
	_store_json("materials.json", role_info)
	_store_json("mm.json", mm_list)
	var fm := FileAccess.open(OUT + "mm.f32", FileAccess.WRITE)
	fm.store_buffer(mm_all.to_byte_array())
	fm.close()
	_store_json("labels.json", labels)
	_store_json("decals.json", decals)
	_store_json("berms.json", berms)
	_store_json("stats.json", stats)
	var layout_targets := []
	for t in w.call("targets"):
		layout_targets.append({"id": t.id, "xf": _xf(t.global_transform), "center": _jv(t.center), "w": t.width_m, "h": t.height_m, "type": t.type})
	_store_json("targets.json", layout_targets)
	print("DUMP stats ", stats)
