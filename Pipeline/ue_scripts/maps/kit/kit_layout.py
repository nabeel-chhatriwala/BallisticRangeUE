# W14 KIT: pure-python building layout (no unreal import; testable in plain python 3).
# Building-local frame (metres): x runs along the FRONT facade from the origin corner, y runs into the depth (front face
# at y = 0, its outward normal is -y), z up from the ground. World = origin + Rz(yaw) * local (UE yaw: +x turns to +y).
# Example: yaw 90 -> the facade runs along world +Y and faces world +X (the depth goes to world -X).
# A building = a list of pieces; every piece becomes ONE StaticMeshActor (one bay module / roof piece / slab / tower part).
# Piece = dict(role, module, mat, o, ex, ey, ez, size):
#   o           local position of the piece's pivot = its front-bottom-left corner (min corner of its box in its own axes)
#   ex, ey, ez  its unit axes in building-local coordinates (orthonormal)
#   size        (sx, sy, sz) extent along ex / ey / ez in metres (the blockout box; real modules are built at that size)
#   module      key of the real kit module ("<family>/<kind>/<w>x<h>"; kit.py maps it to a mesh, the stub to a box)
#   mat         material role of the stub box / main role of the module (render, stone, slate, tile, copper, concrete ...)
import math, random

T_WALL = 0.5          # masonry walls (contract: 0.3-0.5 m)
T_PRECAST = 0.3       # precast concrete panels
T_SLAB = 0.25
T_ROOF = 0.3
OVERHANG = 0.45

# render colour sets (sRGB hex, research section 5) + precast sets; kit.py turns them into material instances
COLOURS = {
    "ochre": "#C9A25A", "oxide": "#A4553F", "sage": "#9DAA8A", "greyblue": "#8A9BAA", "cream": "#E6DCC3",
    "salmon": "#D49A7E", "white": "#EDEBE4", "sand": "#C2B08F",
}
PRECAST_COLOURS = {"concrete": "#A8A49C", "buff": "#B9AE97", "pale": "#C9C6BE", "dark": "#8A8780"}

# type table. bay_w / g_h (ground storey) / u_h (upper storeys) / depth in metres.
TYPES = {
    "A": dict(desc="3-bay 3-storey gable-front town house", family="town", bays=3, storeys=3, bay_w=3.2, depth=11.0,
              g_h=4.2, u_h=3.2, roof="gable", ridge="depth", pitch=48, party=True, roofmat="tile", door_bay="mid"),
    "B": dict(desc="4-bay 4-storey eaves-front town house", family="town", bays=4, storeys=4, bay_w=3.2, depth=12.0,
              g_h=4.2, u_h=3.2, roof="gable", ridge="width", pitch=45, party=True, roofmat="tile", door_bay=0),
    "C": dict(desc="3-bay 4-storey arcaded house", family="town", bays=3, storeys=4, bay_w=4.0, depth=14.0,
              g_h=4.2, u_h=3.2, roof="gable", ridge="width", pitch=45, party=True, roofmat="tile", arcade=True,
              arcade_depth=3.6, door_bay="mid"),
    "D": dict(desc="corner house 4 + 3 bays (windows on the front and on the corner side)", family="town", bays=4,
              storeys=4, bay_w=3.2, depth=9.6, g_h=4.2, u_h=3.2, roof="hip", pitch=42, party=True, corner="right",
              roofmat="tile", door_bay=0),
    "E": dict(desc="2-storey modest house (avenue)", family="town", bays=3, storeys=2, bay_w=2.8, depth=9.0,
              g_h=3.6, u_h=3.0, roof="gable", ridge="width", pitch=45, party=True, roofmat="tile", door_bay="mid"),
    "F": dict(desc="1960s infill block, flat roof, ribbon windows", family="modern", bays=4, storeys=4, bay_w=3.2,
              depth=12.0, g_h=4.2, u_h=3.0, roof="flat", party=True, roofmat="concrete", ribbon=True, door_bay=0),
    "townhall": dict(desc="town hall 44 x 24 m, 3 storeys + attic, ground-floor arcade, 7 x 7 x 38 m clock tower",
                     family="civic", bays=10, storeys=3, bay_w=4.4, depth=24.0, g_h=4.6, u_h=4.2, roof="hip", pitch=30,
                     party=False, roofmat="slate", arcade=True, arcade_depth=4.0, door_bay="mid", tower=True,
                     balcony_bay="mid"),
    "hotel": dict(desc="lake hotel 80 x 24 m, 4 storeys + mansard, rusticated ground floor, central belvedere 8 x 8 m "
                       "(roof terrace at 16 m, 1 m parapet)", family="civic", bays=20, storeys=4, bay_w=4.0, depth=24.0,
                  g_h=4.2, u_h=3.6, roof="mansard", party=False, roofmat="slate", rusticated=True, door_bay="mid",
                  belvedere=True, balconies=True),
    "station": dict(desc="station facade 40 x 12 m with a clock (backdrop)", family="civic", bays=10, storeys=2,
                    bay_w=4.0, depth=12.0, g_h=6.0, u_h=4.0, roof="hip", pitch=30, party=False, roofmat="slate",
                    door_bay="mid", clock=True),
    "precast_2": dict(desc="1970s precast block, 2 storeys (range office + classroom)", family="precast", bays=10,
                      storeys=2, bay_w=3.0, depth=12.0, g_h=3.6, u_h=3.3, roof="flat", party=False, roofmat="concrete",
                      door_bay=1, ribbon=True),
    "precast_3": dict(desc="1970s precast block, 3 storeys (admin / dormitory)", family="precast", bays=13, storeys=3,
                      bay_w=3.0, depth=12.0, g_h=3.6, u_h=3.3, roof="flat", party=False, roofmat="concrete", door_bay="mid",
                      ribbon=True),
    "armoury": dict(desc="armoury / property building, precast, 1 storey 4.2 m", family="precast", bays=10, storeys=1,
                    bay_w=3.0, depth=14.0, g_h=4.2, u_h=4.2, roof="flat", party=False, roofmat="concrete", door_bay=1,
                    ribbon=False, secure=True),
    "garage": dict(desc="motor-pool garage, 3 roller-door bays (18 x 10 m)", family="precast", bays=3, storeys=1,
                   bay_w=6.0, depth=10.0, g_h=4.5, u_h=4.5, roof="flat", party=False, roofmat="concrete", garage=True),
    "gatehouse": dict(desc="gatehouse 6 x 4 m", family="precast", bays=2, storeys=1, bay_w=3.0, depth=4.0, g_h=3.0,
                      u_h=3.0, roof="flat", party=False, roofmat="concrete", door_bay=0, ribbon=True),
    "shell": dict(desc="facade shell without interior (academy tactical village): front facade + 1.5 m returns",
                  family="town", bays=3, storeys=2, bay_w=3.2, depth=1.5, g_h=4.2, u_h=3.2, roof="none", party=False,
                  roofmat="tile", door_bay="mid", shell=True),
    "massing": dict(desc="roof-only massing block behind the street rows (one box + roof, low detail)", family="town",
                    bays=4, storeys=3, bay_w=3.2, depth=12.0, g_h=4.2, u_h=3.2, roof="gable", ridge="width", pitch=45,
                    party=False, roofmat="tile", massing=True),
}
SPEC_KEYS = {"type", "bays", "storeys", "origin", "yaw", "colour", "weathering", "roof", "arcade", "shopfronts", "seed",
             "label",
             # additive optional keys (KIT, documented in kit_manifest.json "api")
             "depth", "corner", "door_bay", "shutters", "chimneys", "trim", "parts", "signs", "dormers"}
ROOFS = ("gable", "hip", "mansard", "flat", "none")


def _v(a, b, c):
    return (float(a), float(b), float(c))


EX, EY, EZ = _v(1, 0, 0), _v(0, 1, 0), _v(0, 0, 1)


def _r2(x):
    return round(x, 4)


def clip_halfplane(poly, a, b, c):
    """keep the part of a polygon with a*x + b*y + c >= 0 (Sutherland-Hodgman)"""
    out = []
    n = len(poly)
    for i in range(n):
        p, q = poly[i], poly[(i + 1) % n]
        fp, fq = a * p[0] + b * p[1] + c, a * q[0] + b * q[1] + c
        if fp >= -1e-9:
            out.append(p)
        if (fp >= -1e-9) != (fq >= -1e-9):
            t = fp / (fp - fq)
            out.append((p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t))
    # drop near-duplicates
    res = []
    for p in out:
        if not res or abs(p[0] - res[-1][0]) > 1e-6 or abs(p[1] - res[-1][1]) > 1e-6:
            res.append(p)
    if len(res) > 1 and abs(res[0][0] - res[-1][0]) < 1e-6 and abs(res[0][1] - res[-1][1]) < 1e-6:
        res.pop()
    return res


def panel_clip(w, L, cosp, lft, rgt):
    """roof panel (x 0..w along the ridge, s 0..L up the slope) clipped by the hip / mitre lines:
    s*cos <= lft + x and s*cos <= rgt + (w - x). Returns (key suffix, polygon or None)."""
    reach = L * cosp
    ls = None if lft >= reach - 1e-4 else round(lft, 3)
    rs = None if rgt >= reach - 1e-4 else round(rgt, 3)
    if ls is None and rs is None:
        return "", None
    poly = [(0.0, 0.0), (w, 0.0), (w, L), (0.0, L)]
    if ls is not None:
        poly = clip_halfplane(poly, 1.0, -cosp, lft)
    if rs is not None:
        poly = clip_halfplane(poly, -1.0, -cosp, rgt + w)
    poly = [(round(x, 4), round(y, 4)) for (x, y) in poly]
    return "/%s_%s" % ("n" if ls is None else "%g" % ls, "n" if rs is None else "%g" % rs), poly


class Building:
    """Resolves a spec into storeys / bays and emits pieces."""

    def __init__(self, spec, warn=None):
        self.warn = warn or (lambda m: None)
        t = spec.get("type", "B")
        if t not in TYPES:
            self.warn("unknown type %r -> B" % t); t = "B"
        self.type = t
        d = dict(TYPES[t])
        self.d = d
        for k in spec:
            if k not in SPEC_KEYS:
                self.warn("spec key %r ignored" % k)
        self.bays = max(1, int(spec.get("bays", d["bays"])))
        self.storeys = max(1, int(spec.get("storeys", d["storeys"])))
        self.bay_w = d["bay_w"]
        self.W = self.bays * self.bay_w
        self.D = float(spec.get("depth", d["depth"]))
        self.roof = spec.get("roof", d["roof"])
        if self.roof not in ROOFS:
            self.warn("roof %r unknown -> %s" % (self.roof, d["roof"])); self.roof = d["roof"]
        self.arcade = bool(spec.get("arcade", d.get("arcade", False)))
        self.shop = set(int(i) for i in spec.get("shopfronts", []) or [])
        self.seed = int(spec.get("seed", 1))
        self.rng = random.Random(self.seed * 7919 + hash(t) % 1000)
        self.corner = spec.get("corner", d.get("corner"))
        self.spec_dormers = spec.get("dormers")
        self.family = d["family"]
        self.T = T_PRECAST if self.family == "precast" else T_WALL
        self.hs = [d["g_h"]] + [d["u_h"]] * (self.storeys - 1)
        self.zs = [sum(self.hs[:i]) for i in range(self.storeys)]
        self.eaves = sum(self.hs)
        db = spec.get("door_bay", d.get("door_bay"))
        self.door_bay = (self.bays // 2) if db == "mid" else (None if db is None else min(int(db), self.bays - 1))
        self.pieces = []

    # ---------------------------------------------------------------- helpers
    def add(self, role, module, mat, o, size, ex=EX, ey=EY, ez=EZ, **extra):
        if role == "wall" and extra.get("storey") == 0 and "kind" in extra and extra["kind"] not in ("arcade", "garage"):
            k = extra["kind"]
            module = module.replace("/%s/" % k, "/g_%s/" % k, 1)
            extra["kind"] = "g_" + k
        p = dict(role=role, module=module, mat=mat, o=tuple(_r2(c) for c in o), size=tuple(_r2(c) for c in size),
                 ex=ex, ey=ey, ez=ez)
        p.update(extra)
        self.pieces.append(p)
        return p

    def side_bays(self, length):
        n = max(1, int(round(length / self.bay_w)))
        return [length / n] * n

    # ---------------------------------------------------------------- walls
    def belvedere_bays(self):
        if not self.d.get("belvedere"):
            return set()
        x0, x1 = self.W / 2.0 - 4.0, self.W / 2.0 + 4.0
        return set(b for b in range(self.bays) if b * self.bay_w >= x0 - 1e-6 and (b + 1) * self.bay_w <= x1 + 1e-6)

    def wall_kind_front(self, s, b):
        """module kind of front bay b in storey s"""
        d = self.d
        if b in self.belvedere_bays():
            return "door" if s == 0 else "plain"
        if s == 0:
            if self.arcade:
                return "arcade"
            if d.get("garage"):
                return "garage"
            if b in self.shop:
                return "shopfront"
            if self.door_bay is not None and b == self.door_bay:
                return "door"
            if d.get("rusticated"):
                return "window_rustic"
            if d.get("secure"):
                return "window_secure"
            return "ribbon" if d.get("ribbon") else "window"
        if d.get("ribbon"):
            return "ribbon"
        if d.get("balcony_bay") == "mid" and s == 1 and b == self.bays // 2:
            return "window_balcony"
        if d.get("balconies") and s in (1, 2) and b % 4 == 1:
            return "window_balcony"
        return "window"

    def emit_walls(self):
        W, D, T = self.W, self.D, self.T
        fam = self.family
        rough = self.d.get("massing")
        if rough:
            # one closed box per storey (low detail)
            for s in range(self.storeys):
                self.add("mass", "%s/mass" % fam, "render", (0, 0, self.zs[s]), (W, D, self.hs[s]), storey=s)
            return
        party = self.d.get("party")
        for s in range(self.storeys):
            z, h = self.zs[s], self.hs[s]
            for b in range(self.bays):
                x = b * self.bay_w
                kind = self.wall_kind_front(s, b)
                if kind == "arcade":
                    ad = self.d.get("arcade_depth", 3.6)
                    # front arcade bay (piers + arch) on the facade line, the inner wall set back by the arcade depth
                    self.add("wall", "%s/arcade/%gx%g" % (fam, self.bay_w, h), "stone" if fam == "civic" else "render",
                             (x, 0, z), (self.bay_w, T, h), facade="front", storey=s, bay=b, kind="arcade")
                    ik = "door" if (self.door_bay is not None and b == self.door_bay) else (
                        "shopfront" if (b in self.shop or fam == "town") else "window")
                    self.add("wall", "%s/%s/%gx%g" % (fam, ik, self.bay_w, h), "render", (x, ad, z),
                             (self.bay_w, T, h), facade="arcade_in", storey=s, bay=b, kind=ik)
                    # arcade ceiling (vault soffit) between the arch line and the inner wall
                    self.add("slab", "%s/soffit/%gx%g" % (fam, self.bay_w, ad - T), "render", (x, T, z + h - T_SLAB),
                             (self.bay_w, ad - T, T_SLAB), storey=s, bay=b, kind="soffit")
                else:
                    self.add("wall", "%s/%s/%gx%g" % (fam, kind, self.bay_w, h), "render", (x, 0, z), (self.bay_w, T, h),
                             facade="front", storey=s, bay=b, kind=kind)
                if self.d.get("shell"):
                    continue
                # back facade (local -x direction so its outer face points +y): pivot at its own front-bottom-left
                bk = "window" if not self.d.get("ribbon") else "ribbon"
                if self.d.get("secure"):
                    bk = "window_secure"
                if s == 0 and self.d.get("garage"):
                    bk = "plain"
                self.add("wall", "%s/%s/%gx%g" % (fam, bk, self.bay_w, h), "render", (W - x, D, z), (self.bay_w, T, h),
                         ex=_v(-1, 0, 0), ey=_v(0, -1, 0), facade="back", storey=s, bay=b, kind=bk)
            # side walls (between the front and back walls): left = x 0 (outer -x), right = x W (outer +x)
            inner = D - 2 * T
            if self.d.get("shell"):
                inner = D - T
            if inner <= 0.05:
                continue
            sb = self.side_bays(inner)
            for side in ("left", "right"):
                windowed = (not party) or (self.corner == side)
                if self.d.get("shell"):
                    windowed = False
                y = T
                for i, w in enumerate(sb):
                    kind = ("ribbon" if self.d.get("ribbon") else "window") if windowed else "plain"
                    if s == 0 and windowed and self.d.get("rusticated"):
                        kind = "window_rustic"
                    if side == "left":   # outer face -x: axes ex = -y (runs from back to front), ey = +x
                        o = (0, y + w, z); ex, ey = _v(0, -1, 0), _v(1, 0, 0)
                    else:                # outer face +x: ex = +y, ey = -x
                        o = (W, y, z); ex, ey = _v(0, 1, 0), _v(-1, 0, 0)
                    self.add("wall", "%s/%s/%gx%g" % (self.family, kind, _r2(w), h), "render", o, (w, T, h), ex=ex, ey=ey,
                             facade=side, storey=s, bay=i, kind=kind)
                    y += w

    def emit_rooftop(self, z0):
        """flat-roof clutter (seeded): HVAC units, a roof hatch, vent stacks; all clear of the parapet by >= 1.2 m"""
        W, D = self.W, self.D
        if W < 6 or D < 6:
            return
        r = self.rng
        n_hvac = 1 + int(W * D / 260.0)
        placed = []

        def free(x, y, w, d):
            for (a, b, c, e) in placed:
                if x < a + c + 0.8 and a < x + w + 0.8 and y < b + e + 0.8 and b < y + d + 0.8:
                    return False
            return True
        for kind, n, (w, d, h) in (("roof_hvac", min(n_hvac, 4), (2.4, 1.4, 1.3)), ("roof_hatch", 1, (1.0, 1.0, 0.55)),
                                   ("roof_vent", 2 + int(W / 15.0), (0.32, 0.32, 0.9))):
            for _ in range(n):
                for _try in range(12):
                    x = r.uniform(1.4, W - 1.4 - w); y = r.uniform(1.4, D - 1.4 - d)
                    if free(x, y, w, d):
                        placed.append((x, y, w, d))
                        self.add("roof", "%s/%s" % (self.family, kind), "metal", (x, y, z0), (w, d, h), kind=kind)
                        break

    def emit_slabs(self):
        """floor slabs per storey above the ground (one piece per storey, split in <= 12 m strips)"""
        if self.d.get("shell") or self.d.get("massing"):
            return
        W, D, T = self.W, self.D, self.T
        top = self.storeys if self.roof == "flat" else self.storeys + 1   # a flat roof is its own ceiling (no coplanar slab)
        for s in range(1, top):
            z = (self.zs[s] if s < self.storeys else self.eaves) - T_SLAB
            n = max(1, int(math.ceil((W - 2 * T) / 12.0)))
            w = (W - 2 * T) / n
            for i in range(n):
                self.add("slab", "%s/slab" % self.family, "concrete", (T + i * w, T, z), (w, D - 2 * T, T_SLAB), storey=s,
                         kind="floor" if s < self.storeys else "ceiling")

    # ---------------------------------------------------------------- roofs
    def emit_roof(self):
        r = self.roof
        rm = self.d.get("roofmat", "tile")
        W, D, z0 = self.W, self.D, self.eaves
        if r == "none":
            if self.d.get("shell"):
                # cornice + parapet strip on top of the shell facade
                for b in range(self.bays):
                    self.add("parapet", "%s/attic/%g" % (self.family, self.bay_w), "render", (b * self.bay_w, 0, z0),
                             (self.bay_w, self.T, 0.9), bay=b)
            return
        if r == "flat":
            # inset 5 cm: the deck edge must not be coplanar with the facade (z-fighting band under the parapet)
            self.add("roof", "%s/roof_flat" % self.family, "concrete", (0.05, 0.05, z0 - T_ROOF), (W - 0.1, D - 0.1, T_ROOF),
                     kind="flat")
            pt, ph = 0.25, 1.0
            for b in range(self.bays):   # parapet per bay front / back
                self.add("parapet", "%s/parapet/%g" % (self.family, self.bay_w), "concrete", (b * self.bay_w, 0, z0),
                         (self.bay_w, pt, ph), bay=b, facade="front")
                self.add("parapet", "%s/parapet/%g" % (self.family, self.bay_w), "concrete", (W - b * self.bay_w, D, z0),
                         (self.bay_w, pt, ph), ex=_v(-1, 0, 0), ey=_v(0, -1, 0), bay=b, facade="back")
            for i, w in enumerate(self.side_bays(D - 2 * pt)):
                y = pt + i * w
                self.add("parapet", "%s/parapet/%g" % (self.family, _r2(w)), "concrete", (0, y + w, z0), (w, pt, ph),
                         ex=_v(0, -1, 0), ey=_v(1, 0, 0), bay=i, facade="left")
                self.add("parapet", "%s/parapet/%g" % (self.family, _r2(w)), "concrete", (W, y, z0), (w, pt, ph),
                         ex=_v(0, 1, 0), ey=_v(-1, 0, 0), bay=i, facade="right")
            self.emit_rooftop(z0)
            return
        if r == "mansard":
            self.emit_mansard(rm)
            return
        pitch = math.radians(self.d.get("pitch", 45))
        ridge = self.d.get("ridge", "width")
        if r == "hip":
            ridge = "width" if W >= D else "depth"
        if ridge == "width":
            span, length = D, W
        else:
            span, length = W, D
        half = span / 2.0 + OVERHANG
        rise = (span / 2.0) * math.tan(pitch)
        slope_len = half / math.cos(pitch)
        # slope panels per segment along the ridge; each panel's axes: ex along the ridge, ey up the slope, ez normal
        segs = self.side_bays(length) if ridge == "depth" else [self.bay_w] * self.bays
        hip = (r == "hip")
        cz, sz = math.cos(pitch), math.sin(pitch)
        # pieces along the ridge axis: plain gable roofs = one panel per bay; hip roofs = a mitred corner piece (reach R
        # from the eaves corner, clipped by the hip line) at each end + plain panels between them (bay-ish widths)
        if hip:
            R = half
            mid = max(0.0, length + 2 * OVERHANG - 2 * R)
            n = 0 if mid < 0.05 else max(1, int(round(mid / self.bay_w)))
            plan = [("L", R)] + ([("", mid / n)] * n if n else []) + [("R", R)]
            a = -OVERHANG
        else:
            plan = [("", w) for w in segs]
            a = 0.0
        pitch_d = self.d.get("pitch", 45)
        for i, (ck, w) in enumerate(plan):
            for side in (0, 1):
                if ridge == "width":
                    if side == 0:   # front slope rises toward +y
                        o = (a, -OVERHANG, z0 - OVERHANG * math.tan(pitch)); ex = EX; ey = _v(0, cz, sz); ez = _v(0, -sz, cz)
                    else:           # back slope rises toward -y (ex = -x keeps a right-handed frame)
                        o = (a + w, D + OVERHANG, z0 - OVERHANG * math.tan(pitch)); ex = _v(-1, 0, 0); ey = _v(0, -cz, sz)
                        ez = _v(0, sz, cz)
                    pos = side == 0
                else:
                    if side == 0:   # left slope rises toward +x
                        o = (-OVERHANG, a + w, z0 - OVERHANG * math.tan(pitch)); ex = _v(0, -1, 0); ey = _v(cz, 0, sz)
                        ez = _v(-sz, 0, cz)
                    else:
                        o = (W + OVERHANG, a, z0 - OVERHANG * math.tan(pitch)); ex = EY; ey = _v(-cz, 0, sz); ez = _v(sz, 0, cz)
                    pos = side == 1
                if ck:
                    loc = ck if pos else {"L": "R", "R": "L"}[ck]
                    key = "roof/hip%s_%s/%gx%g" % (loc, rm, _r2(span), pitch_d)
                    Lr, Rr = round(slope_len, 4), round(w, 4)
                    clip = [(0.0, 0.0), (Rr, 0.0), (Rr, Lr)] if loc == "L" else [(0.0, 0.0), (Rr, 0.0), (0.0, Lr)]
                else:
                    key, clip = "roof/slope_%s/%gx%g" % (rm, _r2(w), _r2(slope_len)), None
                p = self.add("roof", key, rm, o, (w, slope_len, T_ROOF), ex=ex, ey=ey, ez=ez, kind="slope", seg=i, side=side,
                             pitch=pitch_d)
                if clip:
                    p["clip"] = clip
            a += w
        if hip:
            # hip ends: triangles over each short side
            for end in (0, 1):
                if ridge == "width":
                    if end == 0:
                        o = (-OVERHANG, D + OVERHANG, z0 - OVERHANG * math.tan(pitch)); ex = _v(0, -1, 0); ey = _v(cz, 0, sz)
                        ez = _v(-sz, 0, cz)
                    else:
                        o = (W + OVERHANG, -OVERHANG, z0 - OVERHANG * math.tan(pitch)); ex = EY; ey = _v(-cz, 0, sz)
                        ez = _v(sz, 0, cz)
                    w = D + 2 * OVERHANG
                else:
                    if end == 0:
                        o = (-OVERHANG, -OVERHANG, z0 - OVERHANG * math.tan(pitch)); ex = EX; ey = _v(0, cz, sz); ez = _v(0, -sz, cz)
                    else:
                        o = (W + OVERHANG, D + OVERHANG, z0 - OVERHANG * math.tan(pitch)); ex = _v(-1, 0, 0)
                        ey = _v(0, -cz, sz); ez = _v(0, sz, cz)
                    w = W + 2 * OVERHANG
                p = self.add("roof", "roof/hipend_%s/%gx%g" % (rm, _r2(span), self.d.get("pitch", 45)), rm, o,
                             (w, slope_len, T_ROOF), ex=ex, ey=ey, ez=ez, kind="hipend", end=end, pitch=self.d.get("pitch", 45),
                             span=span)
                p["clip"] = [(0.0, 0.0), (round(w, 4), 0.0), (round(w / 2.0, 4), round(slope_len, 4))]
        else:
            # gable walls (triangles) on the two ends: outer face outward, same axes as the side / front / back walls
            for end in (0, 1):
                if ridge == "width":
                    if end == 0:
                        o, ex, ey = (0, D, z0), _v(0, -1, 0), _v(1, 0, 0)
                    else:
                        o, ex, ey = (W, 0, z0), EY, _v(-1, 0, 0)
                    w = D
                else:
                    if end == 0:
                        o, ex, ey = (0, 0, z0), EX, EY
                    else:
                        o, ex, ey = (W, D, z0), _v(-1, 0, 0), _v(0, -1, 0)
                    w = W
                self.add("gable", "%s/gable/%gx%g" % (self.family, _r2(w), self.d.get("pitch", 45)), "render", o,
                         (w, self.T, rise), ex=ex, ey=ey, kind="gable", end=end, pitch=self.d.get("pitch", 45), span=w)
        # chimneys (seeded): 1-2 per pitched roof, on the ridge line
        if not self.d.get("massing"):
            n = 1 if self.bays <= 3 else 2
            for k in range(n):
                f = (k + 1) / (n + 1) + self.rng.uniform(-0.08, 0.08)
                if ridge == "width":
                    cx, cy = W * f, D / 2.0 + self.rng.choice((-1, 1)) * span * 0.18
                else:
                    cx, cy = W / 2.0 + self.rng.choice((-1, 1)) * span * 0.18, D * f
                self.add("chimney", "town/chimney", "render", (cx - 0.35, cy - 0.3, z0 + rise * 0.5), (0.7, 0.6, rise * 0.5 + 1.3),
                         kind="chimney")

    def emit_mansard(self, rm):
        W, D, z0 = self.W, self.D, self.eaves
        steep = math.radians(72)
        h1 = 3.4                          # steep lower slope height (dormer storey)
        inset = h1 / math.tan(steep)
        cz, sz = math.cos(steep), math.sin(steep)
        L = h1 / sz
        # steep lower slopes, per bay on front / back, per side bay on the ends; the end panels are mitred at the corners
        cov = self.belvedere_bays()
        for b in range(self.bays):
            x = b * self.bay_w
            w = self.bay_w
            for side in (0, 1):
                if side == 0 and b in cov:
                    continue
                if side == 0:
                    o = (x, 0, z0); ex = EX; ey = _v(0, cz, sz); ez = _v(0, -sz, cz)
                else:
                    o = (W - x, D, z0); ex = _v(-1, 0, 0); ey = _v(0, -cz, sz); ez = _v(0, sz, cz)
                # distances from the panel's local-left / local-right ends to the building corners (same for both sides)
                suf, clip = panel_clip(w, L, cz, x, W - x - w)
                fl = ("L" if x < L * cz - 1e-4 else "") + ("R" if (W - x - w) < L * cz - 1e-4 else "")
                p = self.add("roof", "roof/mansardD%s_%s/%g" % (fl, rm, _r2(w)), rm, o, (w, L, T_ROOF), ex=ex, ey=ey, ez=ez,
                             kind="mansard", bay=b, side=side, dormer=True)
                if clip:
                    p["clip"] = clip
        for i, w in enumerate(self.side_bays(D)):
            y = i * w
            for side in (0, 1):
                if side == 0:
                    o = (0, y + w, z0); ex = _v(0, -1, 0); ey = _v(cz, 0, sz); ez = _v(-sz, 0, cz)
                    lft, rgt = D - y - w, y
                else:
                    o = (W, y, z0); ex = EY; ey = _v(-cz, 0, sz); ez = _v(sz, 0, cz)
                    lft, rgt = y, D - y - w
                suf, clip = panel_clip(w, L, cz, lft, rgt)
                fl = ("L" if lft < L * cz - 1e-4 else "") + ("R" if rgt < L * cz - 1e-4 else "")
                p = self.add("roof", "roof/mansard%s_%s/%g" % (fl, rm, _r2(w)), rm, o, (w, L, T_ROOF), ex=ex, ey=ey, ez=ez,
                             kind="mansard", bay=i, side=2 + side, dormer=False)
                if clip:
                    p["clip"] = clip
        # upper shallow roof (flat-ish deck) over the inset footprint
        self.add("roof", "roof/mansard_top", rm, (inset, inset, z0 + h1 - T_ROOF), (W - 2 * inset, D - 2 * inset, T_ROOF),
                 kind="mansard_top")

    # ---------------------------------------------------------------- special parts
    def emit_tower(self):
        """town hall clock tower: 7 x 7 m, centred on the roof footprint, gallery at 26 m, clock faces at 28 m,
        copper spire to 38 m"""
        W, D = self.W, self.D
        cx, cy = W / 2.0, D / 2.0
        s = 7.0
        z0 = self.eaves - 0.5
        self.add("tower", "civic/tower_shaft", "render", (cx - s / 2, cy - s / 2, z0), (s, s, 26.0 - z0), kind="shaft")
        self.add("tower", "civic/tower_gallery", "stone", (cx - s / 2 - 0.6, cy - s / 2 - 0.6, 25.75), (s + 1.2, s + 1.2, 0.25),
                 kind="gallery", walkable=True)
        for k, (ox, oy, w, d) in enumerate(((-0.6, -0.6, s + 1.2, 0.2), (-0.6, s + 0.4, s + 1.2, 0.2),
                                           (-0.6, -0.4, 0.2, s + 0.8), (s + 0.4, -0.4, 0.2, s + 0.8))):
            self.add("parapet", "civic/tower_rail/%d" % k, "metal", (cx - s / 2 + ox, cy - s / 2 + oy, 26.0), (w, d, 1.05),
                     kind="gallery_rail")
        c = 5.2
        self.add("tower", "civic/tower_clock", "render", (cx - c / 2, cy - c / 2, 26.0), (c, c, 5.0), kind="clock_stage",
                 clock_z=28.0)
        self.add("spire", "civic/tower_spire", "copper", (cx - c / 2 - 0.2, cy - c / 2 - 0.2, 31.0), (c + 0.4, c + 0.4, 7.0),
                 kind="spire")
        self.anchors["tower_gallery"] = [cx, cy - s / 2 - 0.3, 26.0]
        self.anchors["clock_face_front"] = [cx, cy - c / 2, 28.0]

    def emit_belvedere(self):
        """hotel belvedere: 8 x 8 m pavilion projecting 6 m in front of the facade, flat roof terrace at 16 m with a
        1 m parapet; the terrace floor top is exactly z 16.0"""
        W = self.W
        bx0, by0, s = W / 2.0 - 4.0, -6.0, 8.0
        T = self.T
        zt = 16.0
        hs = [self.hs[0]] + [self.hs[1]] * (self.storeys - 1)
        zz = 0.0
        levels = []
        for h in hs:
            levels.append((zz, h)); zz += h
        # extend the top level to the terrace slab (16.0 - slab)
        top = zt - T_SLAB
        levels = [(z, min(h, top - z)) for (z, h) in levels if z < top]
        if levels and sum(levels[-1]) < top:
            z, h = levels[-1]; levels[-1] = (z, top - z)
        for si, (z, h) in enumerate(levels):
            # front wall: 2 bays of 4 m
            for b in range(2):
                kind = "door" if (si == 0 and b == 0) else ("window_rustic" if si == 0 else "window")
                if si == 0 and b == 1:
                    kind = "door"
                self.add("wall", "civic/%s/4x%g" % (kind, h), "render", (bx0 + b * 4.0, by0, z), (4.0, T, h),
                         facade="belvedere_front", storey=si, bay=b, kind=kind)
            # sides: from the front wall back to the hotel facade (6 m minus the wall), 1 bay each
            L = -by0 - T
            self.add("wall", "civic/window/%gx%g" % (_r2(L), h), "render", (bx0, by0 + T + L, z), (L, T, h),
                     ex=_v(0, -1, 0), ey=_v(1, 0, 0), facade="belvedere_left", storey=si, kind="window")
            self.add("wall", "civic/window/%gx%g" % (_r2(L), h), "render", (bx0 + s, by0 + T, z), (L, T, h), ex=EY,
                     ey=_v(-1, 0, 0), facade="belvedere_right", storey=si, kind="window")
            if si > 0:
                self.add("slab", "civic/slab", "concrete", (bx0 + T, by0 + T, z - T_SLAB), (s - 2 * T, -by0, T_SLAB),
                         kind="floor")
        # the terrace: slab whose top is z 16.0, over the whole 8 x 8 pavilion (front 6 m + 2 m into the main block)
        self.add("terrace", "civic/terrace", "stone", (bx0, by0, zt - T_SLAB), (s, s, T_SLAB), kind="terrace", walkable=True)
        # parapet 1 m (balustrade), front + sides + back (the back stands against the mansard)
        pt = 0.3
        self.add("parapet", "civic/balustrade/8", "stone", (bx0, by0, zt), (s, pt, 1.0), kind="balustrade", facade="front")
        self.add("parapet", "civic/balustrade/%g" % (s - 2 * pt), "stone", (bx0, by0 + s - pt, zt), (s - 2 * pt, pt, 1.0),
                 ex=_v(0, -1, 0), ey=_v(1, 0, 0), kind="balustrade", facade="left")
        self.add("parapet", "civic/balustrade/%g" % (s - 2 * pt), "stone", (bx0 + s, by0 + pt, zt), (s - 2 * pt, pt, 1.0),
                 ex=EY, ey=_v(-1, 0, 0), kind="balustrade", facade="right")
        # back: a wall closing the terrace against the mansard (the mansard bays behind the pavilion are left out)
        hb = self.eaves + 3.4 + 0.3 - zt
        self.add("wall", "civic/plain/8x%g" % _r2(hb), "render", (bx0 + s, by0 + s, zt), (s, T, hb), ex=_v(-1, 0, 0),
                 ey=_v(0, -1, 0), kind="plain", facade="belvedere_back")
        self.anchors["terrace"] = [W / 2.0, by0 + s / 2.0, zt]
        self.anchors["terrace_front_parapet"] = [W / 2.0, by0 + pt, zt]
        self.anchors["flagpoles"] = [[W / 2.0 - 3.0, by0 + 0.6, zt], [W / 2.0, by0 + 0.6, zt], [W / 2.0 + 3.0, by0 + 0.6, zt]]

    def emit_balcony_townhall(self):
        b = self.bays // 2
        x = b * self.bay_w - self.bay_w * 0.5
        z = self.zs[1] if self.storeys > 1 else self.eaves
        self.add("balcony", "civic/balcony/%g" % (self.bay_w * 2), "stone", (x, -1.4, z - 0.2), (self.bay_w * 2, 1.4, 0.25),
                 kind="balcony", walkable=True)
        self.add("parapet", "civic/balcony_rail/%g" % (self.bay_w * 2), "metal", (x, -1.4, z + 0.05), (self.bay_w * 2, 0.06, 1.0),
                 kind="balcony_rail")
        self.anchors["balcony"] = [x + self.bay_w, -0.7, z + 0.05]
        self.anchors["flagpoles"] = [[x + self.bay_w + d, -1.3, z + 0.05] for d in (-1.5, 0.0, 1.5)]

    def emit_cornices(self):
        """eaves cornice per bay on the facades that carry eaves (town / civic families; pitched + mansard roofs)"""
        if self.family not in ("town", "civic") or self.roof in ("flat", "none") or self.d.get("massing"):
            return
        ridge = self.d.get("ridge", "width")
        faces = {"front", "back", "left", "right"}
        if self.roof == "gable":
            faces = {"front", "back"} if ridge == "width" else {"left", "right"}
        if self.d.get("party"):
            faces -= {"left", "right"} - ({self.corner} if self.corner else set())
        ch, pr = (0.55, 0.42) if self.family == "civic" else (0.42, 0.32)
        cov = self.belvedere_bays()
        top = [p for p in self.pieces if p["role"] == "wall" and p.get("storey") == self.storeys - 1
               and p.get("facade") in faces]
        for p in top:
            if p.get("facade") == "front" and p.get("bay") in cov:
                continue
            w = p["size"][0]
            ey = p["ey"]
            o = tuple(p["o"][k] - ey[k] * pr + (self.eaves - ch - p["o"][2] if k == 2 else 0) for k in range(3))
            o = (o[0], o[1], self.eaves - ch)
            self.add("cornice", "%s/cornice/%g" % (self.family, _r2(w)), "stone", o, (w, pr + 0.12, ch), ex=p["ex"], ey=ey,
                     facade=p.get("facade"), bay=p.get("bay"), kind="cornice")

    def emit_quoins(self):
        """stone quoins (alternating long / short blocks) up every building corner, per storey; on party sides only the
        front / back leg (kind quoinA / quoinB = one leg, quoin = both legs)"""
        if self.family not in ("town", "civic") or self.d.get("massing") or self.d.get("shell"):
            return
        party = self.d.get("party")
        expo = {"left": (not party) or self.corner == "left", "right": (not party) or self.corner == "right"}
        W, D = self.W, self.D
        # (corner name, origin, ex, ey, side, which leg lies on that side: "B" = leg along +y local, "A" = along +x local)
        corners = [("fl", (0, 0), EX, EY, "left", "B"), ("fr", (W, 0), EY, _v(-1, 0, 0), "right", "A"),
                   ("br", (W, D), _v(-1, 0, 0), _v(0, -1, 0), "right", "B"), ("bl", (0, D), _v(0, -1, 0), EX, "left", "A")]
        for s in range(self.storeys):
            z, h = self.zs[s], self.hs[s]
            if s == 0:
                z, h = z + 0.64, h - 0.64
            for (cn, (x, y), ex, ey, side, leg) in corners:
                if expo[side]:
                    kind = "quoin"
                else:
                    kind = "quoinA" if leg == "B" else "quoinB"     # keep only the leg on the front / back face
                self.add("trim", "%s/%s/%g" % (self.family, kind, _r2(h)), "stone", (x, y, z), (0.62, 0.62, h), ex=ex, ey=ey,
                         storey=s, kind=kind, corner=cn)

    def emit_downpipes(self):
        """cast-iron downpipes near the corners of the eaves-bearing (front / back) facades of pitched-roof town houses"""
        if self.family != "town" or self.roof not in ("gable", "hip") or self.d.get("massing") or self.d.get("shell"):
            return
        ridge = self.d.get("ridge", "width") if self.roof == "gable" else ("width" if self.W >= self.D else "depth")
        if ridge != "width":
            return
        h = _r2(self.eaves)
        # on the corner (over the quoin, which projects only 3.5 cm): clear of the window shutters
        for (x, y, ex, ey) in ((0.02, 0.0, EX, EY), (self.W - 0.18, 0.0, EX, EY),
                               (self.W - 0.02, self.D, _v(-1, 0, 0), _v(0, -1, 0)), (0.18, self.D, _v(-1, 0, 0), _v(0, -1, 0))):
            self.add("trim", "town/downpipe/%g" % h, "metal", (x, y, 0.0), (0.16, 0.6, h), ex=ex, ey=ey, kind="downpipe")

    def emit_dormers(self):
        """gabled dormers on the street-side (and seeded back) slopes of town pitched roofs with the ridge along the facade"""
        if self.family != "town" or self.roof not in ("gable", "hip") or self.d.get("massing") or self.storeys < 2:
            return
        ridge = self.d.get("ridge", "width") if self.roof == "gable" else ("width" if self.W >= self.D else "depth")
        if ridge != "width":
            return
        if self.spec_dormers is False:
            return
        pitch_d = self.d.get("pitch", 45)
        p = math.radians(pitch_d)
        rm = self.d.get("roofmat", "tile")
        H, wd, d0 = 1.75, 1.7, 0.9
        Ld = H / math.tan(p)
        zr = self.eaves + d0 * math.tan(p) + T_ROOF / math.cos(p)
        R = (self.D / 2.0 + OVERHANG) if self.roof == "hip" else 0.0
        for side in (0, 1):
            if side == 1 and self.rng.random() < 0.5:
                continue
            for b in range(self.bays):
                xc = (b + 0.5) * self.bay_w
                if self.roof == "hip" and (xc - wd < R - OVERHANG + 0.5 or xc + wd > self.W + OVERHANG - R - 0.5):
                    continue
                if self.spec_dormers is None and self.bays >= 4 and b % 2 == 1:
                    continue
                if side == 0:
                    o, ex, ey = (xc - wd / 2.0, d0, zr), EX, EY
                else:
                    o, ex, ey = (self.W - xc + wd / 2.0, self.D - d0, zr), _v(-1, 0, 0), _v(0, -1, 0)
                self.add("dormer", "roof/dormer_%s/%g" % (rm, pitch_d), rm, o, (wd, _r2(Ld), H), ex=ex, ey=ey, kind="dormer",
                         bay=b, side=side, pitch=pitch_d)

    def build(self):
        self.anchors = {}
        self.emit_walls()
        self.emit_quoins()
        self.emit_downpipes()
        self.emit_slabs()
        self.emit_cornices()
        self.emit_roof()
        self.emit_dormers()
        if self.d.get("tower"):
            self.emit_tower()
        if self.d.get("belvedere"):
            self.emit_belvedere()
        if self.type == "townhall":
            self.emit_balcony_townhall()
        if self.door_bay is not None and not self.d.get("shell"):
            self.anchors["main_door"] = [(self.door_bay + 0.5) * self.bay_w,
                                         (self.d.get("arcade_depth", 0) if self.arcade else 0.0), 0.0]
            if self.d.get("belvedere"):
                self.anchors["main_door"] = [self.W / 2.0, -6.0, 0.0]     # the belvedere pavilion's front door
        return self.pieces

    def footprint(self):
        x0, y0, x1, y1 = 0.0, 0.0, self.W, self.D
        if self.d.get("belvedere"):
            y0 = -6.0
        if self.roof in ("gable", "hip") and not self.d.get("shell"):
            x0 -= OVERHANG if (self.d.get("ridge") == "depth" or self.roof == "hip") else 0
            y0 -= OVERHANG
        return [x0, y0, x1, y1]

    def height(self):
        if self.d.get("tower"):
            return 38.0
        if self.roof in ("gable", "hip"):
            span = self.D if (self.d.get("ridge", "width") == "width" or self.roof == "hip") else self.W
            if self.roof == "hip":
                span = min(self.W, self.D)
            return self.eaves + span / 2.0 * math.tan(math.radians(self.d.get("pitch", 45)))
        if self.roof == "mansard":
            return self.eaves + 3.4
        if self.roof == "flat":
            return self.eaves + 1.0
        return self.eaves + 0.9


def layout(spec, warn=None):
    b = Building(spec, warn)
    pieces = b.build()
    return b, pieces


def to_world(origin, yaw_deg, p):
    """building-local point -> world metres"""
    c, s = math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg))
    return (origin[0] + c * p[0] - s * p[1], origin[1] + s * p[0] + c * p[1], origin[2] + p[2])


def rot_vec(yaw_deg, v):
    c, s = math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg))
    return (c * v[0] - s * v[1], s * v[0] + c * v[1], v[2])


def catalog_buildings():
    out = {}
    for t, d in TYPES.items():
        b, _ = layout({"type": t})
        out[t] = dict(desc=d["desc"], default_bays=d["bays"], default_storeys=d["storeys"], bay_w=d["bay_w"],
                      depth=d["depth"], storey_h=[d["g_h"], d["u_h"]], default_roof=d["roof"], width=b.W,
                      footprint_local=b.footprint(), height=round(b.height(), 2), eaves=round(b.eaves, 2),
                      anchors=b.anchors, pieces=len(b.pieces))
    return out


if __name__ == "__main__":
    import json, sys
    for t in TYPES:
        b, ps = layout({"type": t}, warn=lambda m: print("WARN", m))
        print(t, "W %.1f D %.1f eaves %.1f h %.1f pieces %d" % (b.W, b.D, b.eaves, b.height(), len(ps)), b.anchors)
