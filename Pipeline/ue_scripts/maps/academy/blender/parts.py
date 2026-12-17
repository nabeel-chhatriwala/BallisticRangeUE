# W14 ACADEMY: parametric range / campus parts -> data/glb/<SM name>.glb  (one mesh per part, UE axes, metres, pivot = part origin)
#   ~/tools/bin/blender -b --factory-startup -P blender/parts.py -- [name ...]
# Geometry is authored in UE coordinates (X fwd, Y right, Z up); converted to Blender (y -> -y) on output. UVs are world metres
# (box projection per face); the UE materials scale them (UVScale). Material slot names are the ROLE names (concrete, galv, ...),
# mapped to /Game/BRMaps/Academy/Materials MIs by ue/import_parts.py (classifier-friendly names).
import json, math, os, random, sys
import bpy, bmesh

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = HERE + "/data/glb"
os.makedirs(OUT, exist_ok=True)
NUM_UV = json.load(open(HERE + "/data/tex/numbers_uv.json"))
ROLE_COL = {"concrete": (0.55, 0.55, 0.52), "galv": (0.6, 0.62, 0.64), "steel": (0.18, 0.2, 0.2), "steel_y": (0.8, 0.6, 0.05),
            "timber": (0.4, 0.28, 0.16), "plywood": (0.6, 0.5, 0.35), "cladding": (0.35, 0.42, 0.38), "glass": (0.1, 0.12, 0.13),
            "rust": (0.3, 0.15, 0.08), "stone": (0.5, 0.48, 0.44), "white": (0.85, 0.85, 0.83), "red_glow": (1, 0, 0),
            "rubber": (0.05, 0.05, 0.05), "numbers": (1, 1, 1), "honours": (1, 1, 1), "flag_a": (1, 1, 1), "flag_b": (1, 1, 1),
            "flag_c": (1, 1, 1), "orange": (0.9, 0.3, 0.02), "berm": (0.3, 0.4, 0.2), "redpaint": (0.5, 0.05, 0.04), "burnt": (0.05, 0.045, 0.04)}


class Part:
    def __init__(self, name):
        self.name = name
        self.v = []            # (x, y, z) UE metres
        self.f = []            # (indices, role, uvs or None)

    # ------------------------------------------------------------------ primitives
    def face(self, pts, role, uvs=None):
        i0 = len(self.v)
        self.v.extend(pts)
        self.f.append((list(range(i0, i0 + len(pts))), role, uvs))

    def box(self, x0, x1, y0, y1, z0, z1, role, skip=()):
        P = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
        F = {"-z": (0, 3, 2, 1), "+z": (4, 5, 6, 7), "-y": (0, 1, 5, 4), "+y": (2, 3, 7, 6), "-x": (3, 0, 4, 7), "+x": (1, 2, 6, 5)}
        for k, q in F.items():
            if k in skip:
                continue
            self.face([P[i] for i in q], role)

    def obox(self, c, size, role, yaw=0.0, pitch=0.0, roll=0.0):
        """oriented box centred at c (UE rotator degrees: yaw about Z, pitch about Y (nose up +), roll about X)"""
        sx, sy, sz = [s * 0.5 for s in size]
        corners = [(-sx, -sy, -sz), (sx, -sy, -sz), (sx, sy, -sz), (-sx, sy, -sz), (-sx, -sy, sz), (sx, -sy, sz), (sx, sy, sz), (-sx, sy, sz)]
        P = [add(c, rot(p, yaw, pitch, roll)) for p in corners]
        for q in ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (2, 3, 7, 6), (3, 0, 4, 7), (1, 2, 6, 5)):
            self.face([P[i] for i in q], role)

    def beam(self, a, b, w, h, role, up=(0, 0, 1)):
        """box beam from point a to b, cross-section w (horizontal) x h"""
        d = sub(b, a); L = norm(d)
        yaw = math.degrees(math.atan2(d[1], d[0])); pitch = math.degrees(math.asin(max(-1, min(1, d[2] / L))))
        self.obox(mid(a, b), (L, w, h), role, yaw, pitch, 0.0)

    def cyl(self, cx, cy, z0, z1, r, role, seg=12, cap=True, r1=None):
        r1 = r if r1 is None else r1
        ring0 = [(cx + r * math.cos(2 * math.pi * k / seg), cy + r * math.sin(2 * math.pi * k / seg), z0) for k in range(seg)]
        ring1 = [(cx + r1 * math.cos(2 * math.pi * k / seg), cy + r1 * math.sin(2 * math.pi * k / seg), z1) for k in range(seg)]
        circ = 2 * math.pi * max(r, r1)
        for k in range(seg):
            k2 = (k + 1) % seg
            u0 = circ * k / seg; u1 = circ * (k + 1) / seg
            self.face([ring0[k], ring0[k2], ring1[k2], ring1[k]], role, [(u0, z0), (u1, z0), (u1, z1), (u0, z1)])
        if cap:
            self.face(list(reversed(ring0)), role)
            if r1 > 0.001:
                self.face(ring1, role)

    def tube(self, a, b, r, role, seg=8):
        """cylinder between two points"""
        d = sub(b, a); L = norm(d)
        z = scale(d, 1.0 / L)
        x = cross((0, 0, 1) if abs(z[2]) < 0.95 else (1, 0, 0), z); x = scale(x, 1.0 / norm(x)); y = cross(z, x)
        r0 = [add(a, add(scale(x, r * math.cos(2 * math.pi * k / seg)), scale(y, r * math.sin(2 * math.pi * k / seg)))) for k in range(seg)]
        r1 = [add(p, d) for p in r0]
        circ = 2 * math.pi * r
        for k in range(seg):
            k2 = (k + 1) % seg
            self.face([r0[k], r0[k2], r1[k2], r1[k]], role, [(circ * k / seg, 0), (circ * (k + 1) / seg, 0), (circ * (k + 1) / seg, L), (circ * k / seg, L)])

    def sheet(self, x0, x1, y0, y1, z0, z1, role, pitch=0.076, amp=0.019, th=0.002, under=None):
        """corrugated roof sheet: corrugations run along x (the slope), wave across y; z linear from z0 at x0 to z1 at x1"""
        n = max(2, int(round((y1 - y0) / pitch * 4)))
        ys = [y0 + (y1 - y0) * k / n for k in range(n + 1)]
        def zz(x, y):
            return z0 + (z1 - z0) * (x - x0) / (x1 - x0) + amp * math.sin(2 * math.pi * (y - y0) / pitch)
        Lx = math.hypot(x1 - x0, z1 - z0)
        for k in range(n):
            ya, yb = ys[k], ys[k + 1]
            top = [(x0, ya, zz(x0, ya)), (x0, yb, zz(x0, yb)), (x1, yb, zz(x1, yb)), (x1, ya, zz(x1, ya))]
            self.face(top, role, [(ya, 0), (yb, 0), (yb, Lx), (ya, Lx)])
            bot = [(p[0], p[1], p[2] - th) for p in reversed(top)]
            self.face(bot, under or role, [(yb, Lx), (yb, 0), (ya, 0), (ya, Lx)][::-1])
        # edges (front / back strips)
        for xe, sgn in ((x0, -1), (x1, 1)):
            for k in range(n):
                ya, yb = ys[k], ys[k + 1]
                a = (xe, ya, zz(xe, ya)); b = (xe, yb, zz(xe, yb))
                q = [a, b, (b[0], b[1], b[2] - th), (a[0], a[1], a[2] - th)]
                self.face(q if sgn > 0 else q[::-1], role)

    def wall_sheet(self, x, y0, y1, z0, z1, role, face_dir=-1, pitch=0.2, amp=0.018, th=0.003):
        """vertical profiled cladding in the YZ plane at x (ribs vertical); face_dir = side the outer face looks at (-1: -X)"""
        n = max(2, int(round((y1 - y0) / pitch * 4)))
        for k in range(n):
            ya = y0 + (y1 - y0) * k / n; yb = y0 + (y1 - y0) * (k + 1) / n
            xa = x + face_dir * amp * max(0.0, math.sin(2 * math.pi * (ya - y0) / pitch)); xb = x + face_dir * amp * max(0.0, math.sin(2 * math.pi * (yb - y0) / pitch))
            q = [(xa, ya, z0), (xb, yb, z0), (xb, yb, z1), (xa, ya, z1)]
            if face_dir > 0:
                q = q[::-1]
            self.face(q, role, [(ya, z0), (yb, z0), (yb, z1), (ya, z1)] if face_dir < 0 else [(ya, z1), (yb, z1), (yb, z0), (ya, z0)][::-1])
            qb = [(p[0] - face_dir * th, p[1], p[2]) for p in reversed(q)]
            self.face(qb, role)

    def board(self, x, y0, y1, z0, z1, role, uv, th=0.03, face_dir=-1, edge="white"):
        """flat sign board in the YZ plane, front face looks at face_dir X; front UVs = atlas rect (u0, v0 top, u1, v1 bottom)"""
        xf = x + face_dir * th * 0.5; xb = x - face_dir * th * 0.5
        u0, v0, u1, v1 = uv
        if face_dir < 0:      # viewer at -X: left = y0
            self.face([(xf, y1, z0), (xf, y0, z0), (xf, y0, z1), (xf, y1, z1)], role, [(u1, v1), (u0, v1), (u0, v0), (u1, v0)])
        else:                 # viewer at +X: left = y1
            self.face([(xf, y0, z0), (xf, y1, z0), (xf, y1, z1), (xf, y0, z1)], role, [(u1, v1), (u0, v1), (u0, v0), (u1, v0)])
        self.box(min(xf, xb), max(xf, xb), y0, y1, z0, z1, edge, skip=("-x",) if face_dir < 0 else ("+x",))

    # ------------------------------------------------------------------ output
    def write(self):
        me = bpy.data.meshes.new(self.name)
        bm = bmesh.new()
        uvl = bm.loops.layers.uv.new("UVMap")
        verts = [bm.verts.new((p[0], -p[1], p[2])) for p in self.v]
        roles = []
        for idx, role, uvs in self.f:
            if role not in roles:
                roles.append(role)
            try:
                f = bm.faces.new([verts[i] for i in reversed(idx)])       # y mirror flips winding
            except ValueError:
                continue
            f.material_index = roles.index(role)
            pts = [self.v[i] for i in reversed(idx)]
            if uvs is not None:
                uu = list(reversed(uvs))
            else:
                nrm = newell(pts)
                ax = max(range(3), key=lambda i: abs(nrm[i]))
                if ax == 0:
                    uu = [(p[1] * (1 if nrm[0] > 0 else -1), p[2]) for p in pts]
                elif ax == 1:
                    uu = [(p[0] * (-1 if nrm[1] > 0 else 1), p[2]) for p in pts]
                else:
                    uu = [(p[0], p[1]) for p in pts]
            for lp, uv in zip(f.loops, uu):
                lp[uvl].uv = (uv[0], 1.0 - uv[1]) if role in ("numbers", "honours") or role.startswith("flag") else (uv[0], uv[1])
        bm.normal_update()
        bm.to_mesh(me); bm.free()
        ob = bpy.data.objects.new(self.name, me)
        bpy.context.scene.collection.objects.link(ob)
        for r in roles:
            m = bpy.data.materials.get(r) or bpy.data.materials.new(r)
            c = ROLE_COL.get(r, (0.5, 0.5, 0.5))
            m.diffuse_color = (c[0], c[1], c[2], 1.0)
            me.materials.append(m)
        # auto smooth by angle: flat shading except cylinders (faces share no verts -> flat anyway)
        bpy.ops.object.select_all(action="DESELECT")
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.mode_set(mode="EDIT"); bpy.ops.mesh.select_all(action="SELECT")
        bpy.ops.mesh.remove_doubles(threshold=0.0005); bpy.ops.object.mode_set(mode="OBJECT")
        path = OUT + "/" + self.name + ".glb"
        bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", use_selection=True, export_apply=True, export_yup=True,
                                  export_materials="EXPORT", export_image_format="NONE")
        bpy.data.objects.remove(ob); bpy.data.meshes.remove(me)
        print("PART", self.name, len(self.v), "verts", len(self.f), "faces", roles)


# ---------------------------------------------------------------------- math
def add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def scale(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def mid(a, b): return ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5, (a[2] + b[2]) * 0.5)
def norm(a): return math.sqrt(a[0] ** 2 + a[1] ** 2 + a[2] ** 2)
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def newell(pts):
    n = [0.0, 0.0, 0.0]
    for i in range(len(pts)):
        a, b = pts[i], pts[(i + 1) % len(pts)]
        n[0] += (a[1] - b[1]) * (a[2] + b[2]); n[1] += (a[2] - b[2]) * (a[0] + b[0]); n[2] += (a[0] - b[0]) * (a[1] + b[1])
    return n


def rot(p, yaw, pitch, roll):
    x, y, z = p
    r = math.radians(roll)
    y, z = y * math.cos(r) - z * math.sin(r), y * math.sin(r) + z * math.cos(r)
    pt = math.radians(pitch)
    x, z = x * math.cos(pt) - z * math.sin(pt), x * math.sin(pt) + z * math.cos(pt)
    yw = math.radians(yaw)
    x, y = x * math.cos(yw) - y * math.sin(yw), x * math.sin(yw) + y * math.cos(yw)
    return (x, y, z)


# ---------------------------------------------------------------------- parts
PARTS = {}


def part(fn):
    PARTS[fn.__name__] = fn
    return fn


@part
def SM_ACA_AxisTest():
    p = Part("SM_ACA_AxisTest")
    p.box(0, 2, 0, 1, 0, 0.5, "white")       # +X 2 m, +Y 1 m, +Z 0.5 m
    p.box(1.8, 2.0, 0.8, 1.0, 0.5, 1.5, "redpaint")   # marker at the (+X, +Y) corner
    return p


# ----- rifle firing shed (shed frame = world: x -6..0.5, y -16.5..16.5) -----
SHED_BAY = 3.3


@part
def SM_ACA_ShedSlab():
    p = Part("SM_ACA_ShedSlab")
    p.box(-6.3, 0.8, -16.8, 16.8, -0.3, 0.10, "concrete")
    return p


def post(name, h, s=0.15, role="steel", plate=True):
    p = Part(name)
    p.box(-s / 2, s / 2, -s / 2, s / 2, 0, h, role)
    if plate:
        p.box(-0.15, 0.15, -0.15, 0.15, 0, 0.012, role)
        p.box(-s / 2 - 0.01, s / 2 + 0.01, -s / 2 - 0.01, s / 2 + 0.01, h - 0.01, h, role)
    return p


@part
def SM_ACA_PostSHS_2p4(): return post("SM_ACA_PostSHS_2p4", 2.4)
@part
def SM_ACA_PostSHS_2p8(): return post("SM_ACA_PostSHS_2p8", 2.8)
@part
def SM_ACA_PostSHS_3p0(): return post("SM_ACA_PostSHS_3p0", 3.0)
@part
def SM_ACA_PostSHS_3p2(): return post("SM_ACA_PostSHS_3p2", 3.2)
@part
def SM_ACA_PostSHS_4p5(): return post("SM_ACA_PostSHS_4p5", 4.5, s=0.2)


@part
def SM_ACA_ShedRoofBay():
    """one 3.3 m bay of the shed roof: rafter at y 0 (the post line), purlins, corrugated sheet; spans x -6.4..1.0 (z 2.88 -> 2.44)"""
    p = Part("SM_ACA_ShedRoofBay")
    x0, x1, z0, z1 = -6.4, 1.0, 2.80 + 0.1, 2.40 + 0.06
    def zr(x): return z0 + (z1 - z0) * (x - x0) / (x1 - x0)
    p.beam((x0, 0.0, zr(x0) - 0.14), (x1, 0.0, zr(x1) - 0.14), 0.1, 0.2, "steel")              # rafter on the post line
    for xp in (-6.1, -4.6, -3.1, -1.6, -0.1, 0.85):
        p.box(xp - 0.04, xp + 0.04, -0.02, SHED_BAY + 0.02, zr(xp) - 0.10, zr(xp) - 0.02, "steel")   # purlins (Z top just under the sheet)
    p.sheet(x0, x1, -0.02, SHED_BAY + 0.02, z0, z1, "galv")
    p.box(x1 - 0.02, x1 + 0.03, -0.02, SHED_BAY + 0.02, zr(x1) - 0.25, zr(x1) + 0.02, "white")        # fascia
    return p


@part
def SM_ACA_ShedRafter():
    """the end rafter of the shed roof (same as the bay's, without sheet / purlins)"""
    p = Part("SM_ACA_ShedRafter")
    x0, x1, z0, z1 = -6.4, 1.0, 2.80 + 0.1, 2.40 + 0.06
    p.beam((x0, 0.0, z0 - 0.14), (x1, 0.0, z1 - 0.14), 0.1, 0.2, "steel")
    return p


@part
def SM_ACA_CanopyRafter():
    p = Part("SM_ACA_CanopyRafter")
    p.beam((-3.8, 0.0, 3.25 - 0.14), (1.3, 0.0, 3.0 - 0.14), 0.1, 0.2, "steel")
    return p


@part
def SM_ACA_ShedBackWallBay():
    p = Part("SM_ACA_ShedBackWallBay")
    p.wall_sheet(-6.0, 0.0, SHED_BAY, 0.1, 2.75, "cladding", face_dir=-1)
    p.box(-6.0, -5.92, 0.0, SHED_BAY, 1.2, 1.3, "steel")     # girt
    return p


@part
def SM_ACA_ShedSideWall():
    """end wall (y face) x -6..-1.5, 0.1..2.7 m, cladding on a steel frame (local: wall plane at y 0, outer face -Y)"""
    p = Part("SM_ACA_ShedSideWall")
    for k in range(9):
        x0 = -6.0 + 0.5 * k; x1 = x0 + 0.5
        dz = 0.0
        p.face([(x0, 0, 0.1), (x1, 0, 0.1), (x1, 0, 2.75), (x0, 0, 2.75)], "cladding")
        p.face([(x0, 0.004, 2.75), (x1, 0.004, 2.75), (x1, 0.004, 0.1), (x0, 0.004, 0.1)], "cladding")
        p.box(x0, x0 + 0.04, -0.03, 0.0, 0.1, 2.75, "cladding")
    p.box(-1.55, -1.45, -0.05, 0.05, 0.1, 2.6, "steel")
    return p


@part
def SM_ACA_ShedDivider():
    """plywood screen between firing points: x -1.6..0.4, 0.1..1.35 on a steel frame (centred at y 0)"""
    p = Part("SM_ACA_ShedDivider")
    p.box(-1.6, 0.4, -0.012, 0.012, 0.35, 1.35, "plywood")
    for x in (-1.6, 0.4):
        p.box(x - 0.025, x + 0.025, -0.025, 0.025, 0.1, 1.4, "steel")
    p.box(-1.6, 0.4, -0.02, 0.02, 1.35, 1.39, "steel")
    return p


def num_board(label, w=0.5, h=0.29):
    name = "SM_ACA_Num_%s" % label
    p = Part(name)
    p.board(0.0, -w / 2, w / 2, -h, 0.0, "numbers", NUM_UV[label], th=0.02, face_dir=-1)
    return p


for _lab in ("1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"):
    PARTS["SM_ACA_Num_%s" % _lab] = (lambda l: (lambda: num_board(l)))(_lab)


# ----- control tower (centre 0,0; 4 x 4 m; cab floor 6.0, roof 9.0) -----
@part
def SM_ACA_TowerFrame():
    p = Part("SM_ACA_TowerFrame")
    h = 6.0
    for sx in (-1.9, 1.9):
        for sy in (-1.9, 1.9):
            p.box(sx - 0.1, sx + 0.1, sy - 0.1, sy + 0.1, 0.0, h, "steel")
            p.box(sx - 0.25, sx + 0.25, sy - 0.25, sy + 0.25, -0.3, 0.15, "concrete")
    for z in (0.3, 3.0, 5.7):
        for a, b in (((-1.9, -1.9), (1.9, -1.9)), ((1.9, -1.9), (1.9, 1.9)), ((1.9, 1.9), (-1.9, 1.9)), ((-1.9, 1.9), (-1.9, -1.9))):
            p.beam((a[0], a[1], z), (b[0], b[1], z), 0.1, 0.12, "steel")
    for (a, b) in (((-1.9, -1.9), (1.9, -1.9)), ((1.9, -1.9), (1.9, 1.9)), ((1.9, 1.9), (-1.9, 1.9)), ((-1.9, 1.9), (-1.9, -1.9))):
        for z0, z1 in ((0.3, 3.0), (3.0, 5.7)):
            p.beam((a[0], a[1], z0), (b[0], b[1], z1), 0.06, 0.06, "steel")
            p.beam((b[0], b[1], z0), (a[0], a[1], z1), 0.06, 0.06, "steel")
    return p


@part
def SM_ACA_TowerDeck():
    p = Part("SM_ACA_TowerDeck")
    p.box(-2.3, 2.3, -2.3, 2.3, 5.8, 6.0, "concrete")
    p.box(-3.6, -2.3, -0.4, 0.6, 5.85, 5.95, "steel")       # stair landing (-X side)
    return p


def cab_side(name, door):
    """one 4.6 m side of the cab, wall plane at x 0 (outer face +X), y -2.3..2.3, z 6.0..8.8 (lower panel, glazing, top band)"""
    p = Part(name)
    y0, y1 = -2.3, 2.3
    if door:
        p.box(-0.06, 0.0, y0, -0.45, 6.0, 7.0, "cladding"); p.box(-0.06, 0.0, 0.45, y1, 6.0, 7.0, "cladding")
        p.box(-0.06, 0.0, -0.45, 0.45, 8.1, 8.8, "cladding")
        p.box(-0.05, -0.01, y0, -0.45, 7.0, 8.1, "glass"); p.box(-0.05, -0.01, 0.45, y1, 7.0, 8.1, "glass")
        p.box(-0.04, -0.02, -0.45, 0.45, 6.0, 8.1, "steel")      # door leaf
    else:
        p.box(-0.06, 0.0, y0, y1, 6.0, 7.0, "cladding")
        p.box(-0.05, -0.01, y0, y1, 7.0, 8.1, "glass")
    p.box(-0.06, 0.0, y0, y1, 8.1, 8.8, "cladding")
    for yy in (y0, -0.8, 0.8, y1):
        p.box(-0.07, 0.01, yy - 0.04, yy + 0.04, 7.0, 8.1, "steel")
    p.box(-0.07, 0.03, y0, y1, 6.95, 7.03, "steel")
    return p


@part
def SM_ACA_TowerCabSide(): return cab_side("SM_ACA_TowerCabSide", False)
@part
def SM_ACA_TowerCabSideDoor(): return cab_side("SM_ACA_TowerCabSideDoor", True)


@part
def SM_ACA_TowerRoof():
    p = Part("SM_ACA_TowerRoof")
    p.box(-2.9, 2.9, -2.9, 2.9, 8.8, 9.05, "concrete")
    p.box(-2.95, 2.95, -2.95, 2.95, 9.05, 9.2, "steel", skip=("-z",))
    p.cyl(1.6, 1.6, 9.2, 9.9, 0.06, "galv", seg=8)     # antenna stub
    p.cyl(1.6, 1.6, 9.9, 11.5, 0.015, "galv", seg=6)
    return p


@part
def SM_ACA_TowerStair():
    """ship's stair from (0,0,0) rising +X to (3.6, 0, 6.0); 0.8 m wide (y -0.4..0.4) with handrails"""
    p = Part("SM_ACA_TowerStair")
    for y in (-0.42, 0.42):
        p.beam((0.0, y, 0.0), (3.6, y, 6.0), 0.04, 0.2, "steel")
        p.beam((0.0, y, 1.0), (3.6, y, 7.0), 0.04, 0.04, "steel_y")
        p.beam((0.0, y, 0.0), (0.0, y, 1.0), 0.04, 0.04, "steel_y")
    n = 20
    for k in range(1, n):
        t = k / n
        x, z = 3.6 * t, 6.0 * t
        p.box(x - 0.11, x + 0.11, -0.4, 0.4, z - 0.03, z, "steel")
    return p


@part
def SM_ACA_Flagpole12():
    p = Part("SM_ACA_Flagpole12")
    p.cyl(0, 0, 0.0, 12.0, 0.07, "white", seg=10, r1=0.04)
    p.cyl(0, 0, 12.0, 12.12, 0.07, "galv", seg=10)
    p.box(-0.3, 0.3, -0.3, 0.3, -0.3, 0.15, "concrete")
    return p


@part
def SM_ACA_Windsock():
    """windsock on a 6 m mast: sock cone pointing +X (blown downwind), alternating red/white rings"""
    p = Part("SM_ACA_Windsock")
    p.cyl(0, 0, 0.0, 6.0, 0.05, "galv", seg=8)
    p.box(-0.25, 0.25, -0.25, 0.25, -0.3, 0.12, "concrete")
    p.cyl(0, 0, 5.9, 6.0, 0.25, "galv", seg=12)
    for k in range(5):
        a = 0.15 + 0.5 * k; b = a + 0.5
        r0 = 0.25 - 0.03 * k; r1 = 0.25 - 0.03 * (k + 1)
        role = "redpaint" if k % 2 == 0 else "white"
        seg = 12
        for i in range(seg):
            a0 = 2 * math.pi * i / seg; a1 = 2 * math.pi * (i + 1) / seg
            sag0 = -0.12 * (a / 2.6) ** 1.5; sag1 = -0.12 * (b / 2.6) ** 1.5
            P = [(a, r0 * math.cos(a0), 5.75 + sag0 + r0 * math.sin(a0)), (a, r0 * math.cos(a1), 5.75 + sag0 + r0 * math.sin(a1)),
                 (b, r1 * math.cos(a1), 5.75 + sag1 + r1 * math.sin(a1)), (b, r1 * math.cos(a0), 5.75 + sag1 + r1 * math.sin(a0))]
            p.face(P, role); p.face(P[::-1], role)
    return p


# ----- KD lane -----
def kd_board(d):
    p = Part("SM_ACA_KDBoard_%d" % d)
    for y in (-0.5, 0.5):
        p.box(-0.05, 0.05, y - 0.05, y + 0.05, -0.4, 1.5, "timber")
    p.board(-0.07, -0.6, 0.6, 0.6, 1.4, "numbers", NUM_UV[str(d)], th=0.03, face_dir=-1)
    return p


for _d in (100, 200, 300, 400, 500, 600, 700, 800):
    PARTS["SM_ACA_KDBoard_%d" % _d] = (lambda d: (lambda: kd_board(d)))(_d)


def line_marker(d):
    p = Part("SM_ACA_LineMarker_%d" % d)
    p.box(-0.04, 0.04, -0.04, 0.04, -0.3, 0.75, "white")
    p.board(-0.05, -0.2, 0.2, 0.5, 0.75, "numbers", NUM_UV[str(d)], th=0.02, face_dir=-1)
    return p


for _d in (3, 5, 7, 10, 15, 25):
    PARTS["SM_ACA_LineMarker_%d" % _d] = (lambda d: (lambda: line_marker(d)))(_d)


@part
def SM_ACA_PlateFooting():
    p = Part("SM_ACA_PlateFooting")
    p.box(-0.45, 0.45, -0.45, 0.45, -0.35, 0.12, "concrete")
    p.box(-0.15, 0.15, -0.15, 0.15, 0.12, 0.13, "rust")
    p.box(-0.07, 0.07, -0.07, 0.07, 0.13, 0.25, "rust")
    return p


@part
def SM_ACA_KDBerm():
    """static KD backstop berm: crest 1.5 (x) x 6 (y) at 2.5 m, base 8 x 12, rounded, sunk 1.2 m (sits on slopes); pivot = base centre"""
    p = Part("SM_ACA_KDBerm")
    rnd = random.Random(5)
    nx, ny = 16, 24
    H = 2.5
    def hgt(x, y):
        hx = max(0.0, min(1.0, (4.0 - abs(x)) / 3.25)); hy = max(0.0, min(1.0, (6.0 - abs(y)) / 3.0))
        t = min(hx, hy)
        return H * (t * t * (3 - 2 * t)) - 1.2 * (1 - min(1.0, t * 6))
    G = {}
    for i in range(nx + 1):
        for j in range(ny + 1):
            x = -4.4 + 8.8 * i / nx; y = -6.6 + 13.2 * j / ny
            G[i, j] = (x, y, hgt(x, y) + (rnd.uniform(-0.05, 0.05) if 0 < i < nx and 0 < j < ny else 0.0) - (1.2 if i in (0, nx) or j in (0, ny) else 0.0))
    for i in range(nx):
        for j in range(ny):
            p.face([G[i, j], G[i + 1, j], G[i + 1, j + 1], G[i, j + 1]], "berm")
    return p


# ----- UKD landmarks -----
@part
def SM_ACA_CarHulk():
    """burned-out saloon: shell on its rims, no glass, scorched; length along X, 4.5 x 1.75"""
    p = Part("SM_ACA_CarHulk")
    L, Wd = 4.5, 1.75
    p.box(-L / 2, L / 2, -Wd / 2, Wd / 2, 0.18, 0.75, "rust", skip=("+z",))
    # bonnet + boot lids (slightly dented / tilted)
    p.obox((1.55, 0.0, 0.78), (1.3, 1.7, 0.04), "rust", 0, -3, 2)
    p.obox((-1.75, 0.0, 0.8), (0.95, 1.7, 0.04), "rust", 0, 4, -1)
    # cabin pillars + roof (sagging)
    for x in (0.85, -0.2, -1.25):
        for y in (-0.78, 0.78):
            p.beam((x, y, 0.75), (x * 0.92, y * 0.86, 1.33), 0.07, 0.09, "rust")
    p.obox((-0.2, 0.0, 1.33), (2.2, 1.45, 0.05), "rust", 0, 0, 0)
    p.obox((-0.2, 0.0, 1.29), (1.6, 1.2, 0.05), "burnt", 0, 0, 0)
    # floor pan / seats burnt
    p.box(-1.9, 1.0, -0.8, 0.8, 0.18, 0.3, "burnt")
    p.box(0.1, 0.6, -0.7, -0.1, 0.3, 0.9, "burnt"); p.box(0.1, 0.6, 0.1, 0.7, 0.3, 0.9, "burnt")
    # rims
    for x in (1.35, -1.4):
        for y in (-0.8, 0.8):
            p.tube((x, y * 0.95, 0.22), (x, y * 1.08, 0.22), 0.22, "rust", seg=12)
    return p


@part
def SM_ACA_FencePostBay():
    """a 3 m post-and-wire bay along +X: timber post at x 0 + 3 wires to x 3"""
    p = Part("SM_ACA_FencePostBay")
    p.cyl(0, 0, -0.4, 1.2, 0.065, "timber", seg=8, r1=0.055)
    for z in (0.45, 0.8, 1.1):
        p.beam((0.0, 0.0, z), (3.0, 0.0, z - 0.02), 0.008, 0.008, "galv")
    return p


@part
def SM_ACA_FenceCornerPost():
    p = Part("SM_ACA_FenceCornerPost")
    p.cyl(0, 0, -0.5, 1.45, 0.1, "timber", seg=10, r1=0.09)
    p.beam((0.0, 0.0, 1.0), (-1.2, -1.2, -0.1), 0.09, 0.09, "timber")
    return p


def stone_wall(name, L, gaps=(), h=1.15, seed=3):
    """dry stone wall along +X from 0 to L (thickness 0.6 tapering to 0.4), stones as jittered boxes, gaps = [(x0, x1, h_left)]"""
    p = Part(name)
    rnd = random.Random(seed)
    z = 0.0
    course = 0
    while z < h - 0.05:
        ch = rnd.uniform(0.16, 0.24)
        x = rnd.uniform(-0.15, 0.0) if course % 2 else 0.0
        t = 0.6 - 0.2 * (z / h)
        while x < L:
            sl = rnd.uniform(0.3, 0.6)
            x1 = min(L, x + sl)
            cut = None
            for (g0, g1, gh) in gaps:
                if x1 > g0 and x < g1 and z > gh:
                    cut = True
            if not cut:
                jy = rnd.uniform(-0.03, 0.03); jz = rnd.uniform(-0.02, 0.02)
                p.obox(((x + x1) / 2, jy, z + ch / 2 + jz), (x1 - x - 0.02, t + rnd.uniform(-0.05, 0.05), ch - 0.015), "stone",
                       rnd.uniform(-3, 3), rnd.uniform(-2, 2), rnd.uniform(-3, 3))
            x = x1
        z += ch; course += 1
    # cope stones
    x = 0.0
    while x < L:
        sl = rnd.uniform(0.18, 0.3); x1 = min(L, x + sl)
        if not any(x1 > g0 and x < g1 for (g0, g1, gh) in gaps):
            p.obox(((x + x1) / 2, 0, h + 0.15), (x1 - x - 0.02, 0.38, 0.32), "stone", 0, rnd.uniform(-8, 8), rnd.uniform(-4, 4))
        x = x1
    p.box(-0.05, L + 0.05, -0.38, 0.38, -0.4, 0.02, "stone")      # footing below grade
    return p


@part
def SM_ACA_PenWallA(): return stone_wall("SM_ACA_PenWallA", 8.0, seed=3)
@part
def SM_ACA_PenWallB(): return stone_wall("SM_ACA_PenWallB", 8.0, gaps=[(3.0, 5.2, 0.0)], seed=4)
@part
def SM_ACA_PenWallC(): return stone_wall("SM_ACA_PenWallC", 8.0, gaps=[(4.5, 8.1, 0.35), (0.0, 1.2, 0.6)], seed=5)
@part
def SM_ACA_PenWallD(): return stone_wall("SM_ACA_PenWallD", 8.0, gaps=[(1.5, 3.0, 0.5)], seed=6)


@part
def SM_ACA_StoneRubble():
    p = Part("SM_ACA_StoneRubble")
    rnd = random.Random(9)
    for k in range(26):
        x = rnd.uniform(-1.2, 1.2); y = rnd.uniform(-0.8, 0.8); s = rnd.uniform(0.2, 0.45)
        p.obox((x, y, s * 0.3), (s, s * rnd.uniform(0.6, 1.0), s * 0.6), "stone", rnd.uniform(0, 90), rnd.uniform(-15, 15), rnd.uniform(-15, 15))
    return p


# bunker: 6 (y) x 4 (x) x 2.5, walls 0.3; slit on the +X face, door on the -X face; split for destruction
@part
def SM_ACA_BunkerRoof():
    p = Part("SM_ACA_BunkerRoof"); p.box(-2.2, 2.2, -3.2, 3.2, 2.5, 2.85, "concrete"); return p


@part
def SM_ACA_BunkerWallSlit():
    p = Part("SM_ACA_BunkerWallSlit")       # +X wall (x 1.7..2.0)
    p.box(1.7, 2.0, -3.0, 3.0, -0.3, 1.3, "concrete"); p.box(1.7, 2.0, -3.0, 3.0, 1.55, 2.5, "concrete")
    p.box(1.7, 2.0, -3.0, -2.2, 1.3, 1.55, "concrete"); p.box(1.7, 2.0, 2.2, 3.0, 1.3, 1.55, "concrete")
    return p


@part
def SM_ACA_BunkerWallDoor():
    p = Part("SM_ACA_BunkerWallDoor")       # -X wall (x -2.0..-1.7), door y -0.5..0.5 up to 2.0
    p.box(-2.0, -1.7, -3.0, -0.5, -0.3, 2.5, "concrete"); p.box(-2.0, -1.7, 0.5, 3.0, -0.3, 2.5, "concrete")
    p.box(-2.0, -1.7, -0.5, 0.5, 2.0, 2.5, "concrete")
    p.box(-1.95, -1.9, -0.48, 0.48, 0.0, 1.98, "rust")         # steel door
    return p


@part
def SM_ACA_BunkerWallEnd():
    p = Part("SM_ACA_BunkerWallEnd"); p.box(-2.0, 2.0, 2.7, 3.0, -0.3, 2.5, "concrete"); return p


# radio mast: 3-leg lattice, 0.9 m face, 10 m sections
@part
def SM_ACA_MastSection():
    p = Part("SM_ACA_MastSection")
    r = 0.52
    legs = [(r * math.cos(math.radians(a)), r * math.sin(math.radians(a))) for a in (90, 210, 330)]
    for (x, y) in legs:
        p.tube((x, y, 0.0), (x, y, 10.0), 0.035, "galv", seg=6)
    for k in range(10):
        z0, z1 = k * 1.0, (k + 1) * 1.0
        for i in range(3):
            a = legs[i]; b = legs[(i + 1) % 3]
            if k % 2 == 0:
                p.tube((a[0], a[1], z0), (b[0], b[1], z1), 0.012, "galv", seg=4)
            else:
                p.tube((b[0], b[1], z0), (a[0], a[1], z1), 0.012, "galv", seg=4)
            p.tube((a[0], a[1], z0 + 0.02), (b[0], b[1], z0 + 0.02), 0.01, "galv", seg=4)
    return p


@part
def SM_ACA_MastTop():
    p = Part("SM_ACA_MastTop")
    p.tube((0, 0, 0), (0, 0, 4.0), 0.05, "galv", seg=8)
    for z, a in ((1.0, 0), (1.0, 120), (1.0, 240)):
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        p.tube((0.1 * c, 0.1 * s, z), (0.1 * c, 0.1 * s, z + 2.2), 0.06, "white", seg=8)   # panel antennas
        p.box(0.1 * c - 0.15, 0.1 * c + 0.15, 0.1 * s - 0.15, 0.1 * s + 0.15, z + 0.6, z + 1.6, "white")
    p.cyl(0, 0, 4.0, 4.25, 0.09, "red_glow", seg=10)
    p.cyl(0.5, 0, -0.1, 0.12, 0.07, "red_glow", seg=8)
    return p


@part
def SM_ACA_MastBase():
    p = Part("SM_ACA_MastBase")
    p.box(-1.4, 1.4, -1.4, 1.4, -0.6, 0.35, "concrete")
    p.box(2.2, 4.6, -1.2, 1.2, 0.0, 2.4, "cladding")       # equipment hut
    p.box(2.1, 4.7, -1.3, 1.3, 2.4, 2.5, "galv")
    return p


# ----- pistol bays (bay frame: canopy x -3.5..1.0, y -12..12) -----
@part
def SM_ACA_CanopyRoofBay():
    """4 m bay of the pistol canopy: x -3.8..1.3, z 3.25 -> 3.0, rafter on the post line y 0, purlins, sheet"""
    p = Part("SM_ACA_CanopyRoofBay")
    x0, x1, z0, z1 = -3.8, 1.3, 3.25, 3.0
    def zr(x): return z0 + (z1 - z0) * (x - x0) / (x1 - x0)
    p.beam((x0, 0.0, zr(x0) - 0.14), (x1, 0.0, zr(x1) - 0.14), 0.1, 0.2, "steel")
    for xp in (-3.6, -2.4, -1.2, 0.0, 1.15):
        p.box(xp - 0.04, xp + 0.04, -0.02, 4.02, zr(xp) - 0.1, zr(xp) - 0.02, "steel")
    p.sheet(x0, x1, -0.02, 4.02, z0, z1, "galv")
    p.box(x1 - 0.02, x1 + 0.03, -0.02, 4.02, zr(x1) - 0.22, zr(x1) + 0.02, "white")
    return p


@part
def SM_ACA_CarrierRail():
    """target carrier rail along +X 0..24 m at 0.3 m (lane centre offset done by placement), legs every 3 m, end stops"""
    p = Part("SM_ACA_CarrierRail")
    p.box(0.0, 24.0, -0.04, 0.04, 0.22, 0.3, "galv")
    for k in range(9):
        x = 3.0 * k
        p.box(x - 0.03, x + 0.03, -0.03, 0.03, -0.2, 0.22, "galv")
        p.box(x - 0.12, x + 0.12, -0.12, 0.12, -0.2, 0.0, "concrete")
    for x in (0.0, 24.0):
        p.box(x - 0.05, x + 0.05, -0.08, 0.08, 0.3, 0.42, "steel_y")
    p.box(1.2, 1.6, -0.15, 0.15, 0.3, 0.45, "steel_y")       # trolley at the shooter end
    return p


@part
def SM_ACA_TurningFrame():
    """turning target frame: two posts 0.7 m apart (y), 1.9 m high, top bar, actuator box; faces -X"""
    p = Part("SM_ACA_TurningFrame")
    p.box(-0.25, 0.25, -0.55, 0.55, -0.2, 0.08, "concrete")
    for y in (-0.35, 0.35):
        p.box(-0.03, 0.03, y - 0.03, y + 0.03, 0.08, 1.9, "steel")
        p.box(-0.08, -0.03, y - 0.06, y + 0.06, 0.7, 0.78, "steel_y")      # clamp arms
        p.box(-0.08, -0.03, y - 0.06, y + 0.06, 1.65, 1.73, "steel_y")
    p.box(-0.04, 0.04, -0.4, 0.4, 1.86, 1.94, "steel")
    p.box(0.05, 0.35, -0.15, 0.15, 0.08, 0.36, "steel_y")                 # actuator
    return p


def booth_wall(name, kind):
    """booth wall in the YZ plane at x 0 (outer face -X), y -1.5..1.5, z 0..2.6; kind: plain | window | door"""
    p = Part(name)
    y0, y1, H = -1.5, 1.5, 2.6
    if kind == "window":
        p.box(0.0, 0.12, y0, y1, 0.0, 1.0, "plywood"); p.box(0.0, 0.12, y0, y1, 2.15, H, "plywood")
        p.box(0.0, 0.12, y0, -1.3, 1.0, 2.15, "plywood"); p.box(0.0, 0.12, 1.3, y1, 1.0, 2.15, "plywood")
        p.box(0.04, 0.06, -1.3, 1.3, 1.0, 2.15, "glass")
        p.box(-0.08, 0.0, -1.35, 1.35, 0.97, 1.03, "timber")
    elif kind == "door":
        p.box(0.0, 0.12, y0, -0.45, 0.0, H, "plywood"); p.box(0.0, 0.12, 0.45, y1, 0.0, H, "plywood")
        p.box(0.0, 0.12, -0.45, 0.45, 2.05, H, "plywood")
        p.box(0.03, 0.07, -0.43, 0.43, 0.0, 2.03, "steel")
    else:
        p.box(0.0, 0.12, y0, y1, 0.0, H, "plywood")
    for yy in (y0, y1):
        p.box(-0.02, 0.14, yy - 0.05 if yy < 0 else yy - 0.07, yy + 0.07 if yy < 0 else yy + 0.05, 0.0, H, "timber")
    return p


@part
def SM_ACA_BoothWallPlain(): return booth_wall("SM_ACA_BoothWallPlain", "plain")
@part
def SM_ACA_BoothWallWindow(): return booth_wall("SM_ACA_BoothWallWindow", "window")
@part
def SM_ACA_BoothWallDoor(): return booth_wall("SM_ACA_BoothWallDoor", "door")


@part
def SM_ACA_BoothRoof():
    p = Part("SM_ACA_BoothRoof")
    p.box(-1.5, 1.5, -1.5, 1.5, -0.25, 0.0, "concrete")               # floor slab
    p.sheet(-2.0, 2.0, -1.9, 1.9, 2.75, 2.6, "galv", pitch=0.15, amp=0.02)   # roof over 3 x 3 + overhang (slopes to +X)
    p.box(-1.6, 1.6, -1.6, 1.6, 2.55, 2.62, "timber")
    return p


@part
def SM_ACA_HonourBoard():
    """'Mendel's wall': 3.0 x 1.5 honour board, front faces -Y (placed on the booth's +Y face; yaw 180 flips)"""
    p = Part("SM_ACA_HonourBoard")
    x0, x1, z0, z1 = -1.5, 1.5, 0.9, 2.4
    # front faces -Y (viewer at -Y looking +Y: left = x1)
    p.face([(x0, -0.03, z0), (x1, -0.03, z0), (x1, -0.03, z1), (x0, -0.03, z1)], "honours", [(1, 1), (0, 1), (0, 0), (1, 0)])
    p.box(x0 - 0.06, x1 + 0.06, -0.03, 0.02, z0 - 0.06, z1 + 0.06, "timber", skip=("-y",))
    p.box(x0 - 0.06, x0, -0.06, -0.03, z0 - 0.06, z1 + 0.06, "timber"); p.box(x1, x1 + 0.06, -0.06, -0.03, z0 - 0.06, z1 + 0.06, "timber")
    p.box(x0, x1, -0.06, -0.03, z0 - 0.06, z0, "timber"); p.box(x0, x1, -0.06, -0.03, z1, z1 + 0.06, "timber")
    p.box(x0 - 0.1, x1 + 0.1, -0.25, 0.0, z1 + 0.06, z1 + 0.1, "steel")     # little drip roof
    return p


@part
def SM_ACA_AmmoBunker():
    p = Part("SM_ACA_AmmoBunker")
    p.box(-1.0, 1.0, -1.0, 1.0, -0.2, 0.0, "concrete")
    p.box(-1.0, -0.8, -1.0, 1.0, 0.0, 2.0, "concrete"); p.box(0.8, 1.0, -1.0, 1.0, 0.0, 2.0, "concrete")
    p.box(-0.8, 0.8, 0.8, 1.0, 0.0, 2.0, "concrete")
    p.box(-0.8, -0.45, -1.0, -0.8, 0.0, 2.0, "concrete"); p.box(0.45, 0.8, -1.0, -0.8, 0.0, 2.0, "concrete")
    p.box(-0.45, 0.45, -1.0, -0.8, 1.9, 2.0, "concrete")
    p.box(-0.44, 0.44, -0.96, -0.9, 0.0, 1.9, "steel_y")               # door faces -Y
    p.box(-1.1, 1.1, -1.1, 1.1, 2.0, 2.25, "concrete")
    return p


# ----- campus -----
@part
def SM_ACA_EntranceCanopy():
    """P5 armoury entrance canopy roof: x -2..2, y -3..3 at 3.2 m (posts separate)"""
    p = Part("SM_ACA_EntranceCanopy")
    p.box(-2.1, 2.1, -3.1, 3.1, 3.2, 3.5, "concrete")
    p.box(-2.12, 2.12, -3.12, 3.12, 3.45, 3.6, "white", skip=("-z",))
    return p


@part
def SM_ACA_FlatRoof8x6():
    p = Part("SM_ACA_FlatRoof8x6")
    p.box(-4.3, 4.3, -3.3, 3.3, 4.5, 4.8, "white")
    p.box(-4.32, 4.32, -3.32, 3.32, 4.8, 5.1, "redpaint", skip=("-z", "+z"))
    p.box(-4.2, 4.2, -3.2, 3.2, 4.79, 4.8, "galv")
    return p


@part
def SM_ACA_FuelIsland():
    p = Part("SM_ACA_FuelIsland")
    p.box(-1.6, 1.6, -0.45, 0.45, 0.0, 0.15, "concrete")
    p.box(-0.4, 0.4, -0.25, 0.25, 0.15, 1.75, "white")
    p.box(-0.42, 0.42, -0.27, 0.27, 1.75, 1.85, "redpaint")
    p.box(-0.3, 0.3, -0.26, 0.26, 0.9, 1.4, "glass")
    for x in (-1.45, 1.45):
        p.cyl(x, 0, 0.15, 1.0, 0.07, "steel_y", seg=8)
    return p


@part
def SM_ACA_CarportRoof():
    """20 x 8 carport roof (x 0..20, y 0..8 local), mono-pitch 2.9 -> 2.6"""
    p = Part("SM_ACA_CarportRoof")
    p.sheet(-0.3, 20.3, -0.3, 8.3, 2.9, 2.9, "cladding", pitch=0.25, amp=0.03)
    for x in (0.0, 5.0, 10.0, 15.0, 20.0):
        p.box(x - 0.08, x + 0.08, -0.3, 8.3, 2.7, 2.86, "steel")
    return p


@part
def SM_ACA_Portacabin():
    """instructor hut 4 x 3 x 2.6 on blocks; door + window on the -Y side"""
    p = Part("SM_ACA_Portacabin")
    p.box(-2.0, 2.0, -1.5, 1.5, 0.25, 0.4, "steel")
    for x in (-1.7, 0.0, 1.7):
        for y in (-1.2, 1.2):
            p.box(x - 0.15, x + 0.15, y - 0.15, y + 0.15, 0.0, 0.25, "concrete")
    p.wall_sheet(-2.0, -1.5, 1.5, 0.4, 2.85, "cladding", face_dir=-1)
    p.wall_sheet(2.0, -1.5, 1.5, 0.4, 2.85, "cladding", face_dir=1)
    p.box(-2.0, -1.2, -1.52, -1.45, 0.4, 2.85, "cladding"); p.box(-0.3, 0.4, -1.52, -1.45, 0.4, 2.85, "cladding")
    p.box(1.6, 2.0, -1.52, -1.45, 0.4, 2.85, "cladding")
    p.box(-1.2, -0.3, -1.52, -1.45, 2.4, 2.85, "cladding"); p.box(-1.18, -0.32, -1.5, -1.47, 0.4, 2.38, "steel")   # door
    p.box(0.4, 1.6, -1.52, -1.45, 0.4, 1.35, "cladding"); p.box(0.4, 1.6, -1.52, -1.45, 2.3, 2.85, "cladding")
    p.box(0.4, 1.6, -1.49, -1.47, 1.35, 2.3, "glass")
    p.box(-2.0, 2.0, 1.45, 1.52, 0.4, 2.85, "cladding")
    p.box(-2.05, 2.05, -1.55, 1.55, 2.85, 3.0, "galv")
    return p


@part
def SM_ACA_WaterTower():
    p = Part("SM_ACA_WaterTower")
    r = 2.2
    legs = [(r, r), (-r, r), (-r, -r), (r, -r)]
    for (x, y) in legs:
        p.tube((x * 1.25, y * 1.25, 0.0), (x, y, 18.0), 0.12, "steel", seg=8)
        p.box(x * 1.25 - 0.4, x * 1.25 + 0.4, y * 1.25 - 0.4, y * 1.25 + 0.4, -0.4, 0.2, "concrete")
    for z in (4.5, 9.0, 13.5):
        s = 1.25 - 0.25 * z / 18.0
        for i in range(4):
            a = legs[i]; b = legs[(i + 1) % 4]
            p.tube((a[0] * s, a[1] * s, z), (b[0] * s, b[1] * s, z), 0.05, "steel", seg=6)
            s2 = 1.25 - 0.25 * (z + 4.5) / 18.0
            if z < 13.6:
                p.tube((a[0] * s, a[1] * s, z), (b[0] * s2, b[1] * s2, z + 4.5), 0.03, "steel", seg=4)
    p.cyl(0, 0, 18.0, 18.3, 3.3, "steel", seg=24)
    p.cyl(0, 0, 18.3, 23.0, 3.1, "white", seg=24)
    p.cyl(0, 0, 23.0, 24.6, 3.2, "white", seg=24, r1=0.3)
    p.cyl(0, 0, 18.3, 18.5, 3.5, "steel", seg=24)        # walkway
    for k in range(48):                                   # ladder rungs up one leg
        z = 0.5 + k * 0.38
        if z > 18.0:
            break
        p.box(2.75 - 0.2, 2.75 + 0.2, -0.02, 0.02, z, z + 0.03, "steel")
    p.box(2.53, 2.57, -0.03, 0.03, 0.0, 18.3, "steel"); p.box(2.93, 2.97, -0.03, 0.03, 0.0, 18.3, "steel")
    return p


@part
def SM_ACA_Cone():
    p = Part("SM_ACA_Cone")
    p.box(-0.19, 0.19, -0.19, 0.19, 0.0, 0.03, "rubber")
    p.cyl(0, 0, 0.03, 0.30, 0.15, "orange", seg=12, cap=False, r1=0.11)
    p.cyl(0, 0, 0.30, 0.42, 0.11, "white", seg=12, cap=False, r1=0.085)
    p.cyl(0, 0, 0.42, 0.70, 0.085, "orange", seg=12, cap=True, r1=0.025)
    return p


def flag(role):
    """flag on a pole: hoist at (0, 0), fly toward +Y, 1.8 x 1.2, waving; top of the flag at 0 (hang from the pole top)"""
    p = Part("SM_ACA_Flag_" + role[-1])
    nx, nz = 18, 8
    G = {}
    for i in range(nx + 1):
        for j in range(nz + 1):
            u = i / nx; v = j / nz
            y = 1.8 * u; z = -1.2 * v - 0.12 * u * u
            x = 0.12 * math.sin(u * 3.0 * math.pi + v * 0.8) * u
            G[i, j] = (x, y, z)
    for i in range(nx):
        for j in range(nz):
            q = [G[i, j], G[i, j + 1], G[i + 1, j + 1], G[i + 1, j]]
            uv = [(i / nx, j / nz), (i / nx, (j + 1) / nz), ((i + 1) / nx, (j + 1) / nz), ((i + 1) / nx, j / nz)]
            p.face(q, role, uv)
    return p


for _r in ("flag_a", "flag_b", "flag_c"):
    PARTS["SM_ACA_Flag_" + _r[-1]] = (lambda r: (lambda: flag(r)))(_r)


@part
def SM_ACA_Flagpole8():
    p = Part("SM_ACA_Flagpole8")
    p.cyl(0, 0, 0.0, 8.0, 0.06, "white", seg=10, r1=0.035)
    p.cyl(0, 0, 8.0, 8.1, 0.06, "galv", seg=10)
    p.box(-0.3, 0.3, -0.3, 0.3, -0.3, 0.1, "concrete")
    return p


@part
def SM_ACA_LoadingTable():
    p = Part("SM_ACA_LoadingTable")
    p.box(-0.45, 0.45, -1.0, 1.0, 0.86, 0.92, "plywood")
    for x in (-0.38, 0.38):
        for y in (-0.92, 0.92):
            p.box(x - 0.025, x + 0.025, y - 0.025, y + 0.025, 0.0, 0.86, "steel")
    p.box(-0.4, 0.4, -0.95, 0.95, 0.25, 0.28, "steel")
    p.box(-0.45, -0.43, -1.0, 1.0, 0.92, 1.0, "steel_y")      # muzzle-safe lip (shooter side)
    return p


@part
def SM_ACA_Backdrop():
    """distant hill ring (no collision): r 1.35 .. 4.5 km around (530, 0) world; inner edge below the far landscape rim"""
    p = Part("SM_ACA_Backdrop")
    rnd = random.Random(21)
    na, nr = 96, 7
    radii = [1250.0, 1450.0, 1800.0, 2300.0, 2900.0, 3600.0, 4500.0]
    ph = [rnd.uniform(0, 6.28) for _ in range(6)]
    def h(a, r):
        t = (r - 1250.0) / 3250.0
        base = 40 + 160 * math.sin(min(1.0, t * 1.6) * math.pi * 0.5)
        wav = 45 * math.sin(3 * a + ph[0]) + 30 * math.sin(7 * a + ph[1]) + 18 * math.sin(13 * a + ph[2]) + 10 * math.sin(23 * a + ph[3])
        return (base + wav * min(1.0, t * 3)) * (1.0 if r > 1300 else 0.0) - (30.0 if r < 1300 else 0.0)
    G = {}
    for i in range(na):
        a = 2 * math.pi * i / na
        for j, r in enumerate(radii):
            G[i, j] = (r * math.cos(a), r * math.sin(a), h(a, r))
    for i in range(na):
        for j in range(nr - 1):
            i2 = (i + 1) % na
            p.face([G[i, j], G[i2, j], G[i2, j + 1], G[i, j + 1]][::-1], "berm")
    return p


if __name__ == "__main__":
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    names = argv or list(PARTS)
    done = []
    for n in names:
        p = PARTS[n]()
        p.write()
        done.append(n)
    json.dump(sorted(done), open(OUT + "/_parts.json", "w"))
    print("PARTS_DONE", len(done))
