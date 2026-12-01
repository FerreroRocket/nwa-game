#!/usr/bin/env python3
"""Convert levels/*.lvl into game/level_data.c (static const C data).

usage: python3 tools/gen-level.py levels/lab.lvl levels/city.lvl > game/level_data.c

Level format: one item per line, `kind key=value ...`; values with spaces
in double quotes; `#` starts a comment. Coordinates in metres, x east,
z south (north = -z), y up. Lists are comma-separated (`rect=x0,z0,x1,z1`).
See levels/README.md for every kind and key.

What comes out, per level:
  colliders    exact shapes for the physics (game/park.c)
  segments     grind segments: rails, plus every box/slope edge marked
               grindable and every quarter pipe's coping (flagged LIP)
  grid         per 8 m cell, the colliders and segments within 1 m of it
  chunks       render chunks (16 m): instances of meshes, each mesh piece
               at most 64 vertices with its own bounding sphere
  game data    spawns, areas, gaps, challenges, zones, lifts, fly path

Collider numbers are rounded to float32 step by step the way C computes
them (centre - half size), so `at=`/`size=` boxes match hand-written C
exactly.
"""
import math
import os
import re
import shlex
import struct
import sys

MAX_VERTS = 64        # R_MAX_VERTS in game/render/raster.h
GRID_MARGIN = 1.0     # m: covers every query radius (walls, snap, camera)
SEG_MARGIN = 1.0      # m: covers GRIND_SNAP_DIST (0.55)
ARC_SAGITTA = 0.03    # m: max gap between a transition's mesh and its arc
SAG = [ARC_SAGITTA]   # the current item's (its sag= key: a coarser mesh)

DIRS = {'n': 0, 'e': 1, 's': 2, 'w': 3}
# push_out side bits in park.c: 0 -x (w), 1 +x (e), 2 -z (n), 3 +z (s)
SIDE_BIT = {'w': 1, 'e': 2, 'n': 4, 's': 8}
QUADS = {'ne': 1, 'se': 2, 'sw': 4, 'nw': 8, 'all': 15}

COL_BOX, COL_SLOPE, COL_QP, COL_CORNER = range(4)
CH_KINDS = {'score': 0, 'trick': 1, 'grind': 2, 'combo': 3, 'gap': 4}

# Materials: (top, side) colours, RGB888. All original, plain colours.
MATS = {
    'asphalt': ((88, 90, 96), (70, 72, 78)),
    'road': ((76, 78, 84), (60, 62, 68)),
    'lane': ((220, 214, 160), (220, 214, 160)),
    'sidewalk': ((150, 148, 142), (120, 118, 112)),
    'paving': ((176, 160, 136), (150, 136, 116)),
    'paving2': ((150, 136, 116), (150, 136, 116)),
    'granite': ((172, 170, 166), (124, 124, 130)),
    'slate': ((138, 142, 150), (100, 104, 114)),
    'darkgranite': ((120, 122, 128), (96, 98, 104)),
    'concrete': ((182, 180, 172), (146, 144, 138)),
    'parkconcrete': ((146, 146, 142), (110, 112, 114)),
    'brick': ((176, 96, 72), (150, 80, 62)),
    'wood': ((166, 120, 72), (120, 84, 50)),
    'metal': ((150, 156, 166), (110, 116, 126)),
    'yellow': ((236, 190, 48), (200, 160, 40)),
    'red': ((200, 70, 60), (160, 56, 48)),
    'blue': ((70, 120, 190), (56, 96, 152)),
    'ramp': ((96, 136, 176), (110, 108, 104)),
    'grass': ((96, 150, 80), (120, 104, 84)),
    'planter': ((96, 150, 80), (150, 140, 124)),
    'water': ((80, 140, 190), (150, 140, 124)),
    'bldg1': ((150, 140, 130), (176, 150, 120)),
    'bldg2': ((130, 130, 140), (128, 136, 156)),
    'bldg3': ((140, 120, 110), (168, 104, 80)),
    'bldg4': ((120, 124, 120), (196, 184, 156)),
    'glass': ((70, 90, 110), (60, 84, 112)),
    'trunk': ((110, 80, 56), (110, 80, 56)),
    'leaves': ((70, 130, 70), (60, 112, 60)),
    'lamp': ((60, 64, 72), (60, 64, 72)),
    'light': ((250, 240, 190), (250, 240, 190)),
    'scaffold': ((150, 120, 80), (120, 96, 64)),
    'marker': ((255, 200, 40), (255, 200, 40)),
    'bush': ((84, 140, 64), (64, 112, 52)),
    'hedge': ((58, 110, 56), (50, 96, 50)),
    'earth': ((96, 150, 80), (132, 112, 84)),
}
# Signpost boards, by destination.
SIGN_COLS = {'PLAZA': (196, 150, 96), 'PARK': (70, 130, 200), 'MEGA': (230, 180, 40)}


def read(path):
    with open(path) as f:
        return f.read()


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def fadd(a, b):
    return f32(f32(a) + f32(b))


def fsub(a, b):
    return f32(f32(a) - f32(b))


def fmul(a, b):
    return f32(f32(a) * f32(b))


class LevelError(Exception):
    pass


def cfloat(x):
    """Shortest decimal that reads back as the same float32."""
    x = f32(x)
    for digits in range(1, 12):
        t = f"{x:.{digits}f}".rstrip('0')
        if t.endswith('.'):
            t += '0'
        if f32(float(t)) == x:
            return ('0.0' if t in ('-0.0',) else t) + 'f'
    return repr(x) + 'f'


def cstr(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def ident(s):
    return re.sub(r'[^A-Za-z0-9_]', '_', s)


# ------------------------------------------------------------------ meshes

class Mesh:
    """Triangles with flat colours, outward winding (CCW seen from the
    normal side), as tools/gen-meshes.py."""

    def __init__(self):
        self.tris = []  # ((p0, p1, p2), color)

    def tri(self, a, b, c, normal, color):
        e1 = [b[i] - a[i] for i in range(3)]
        e2 = [c[i] - a[i] for i in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
             e1[0] * e2[1] - e1[1] * e2[0])
        d = sum(n[i] * normal[i] for i in range(3))
        if abs(d) < 1e-9:
            return  # degenerate: skip
        if d < 0:
            b, c = c, b
        self.tris.append(((tuple(a), tuple(b), tuple(c)), color))

    def quad(self, a, b, c, d, normal, color):
        self.tri(a, b, c, normal, color)
        self.tri(a, c, d, normal, color)


def box_mesh(m, x0, x1, y0, y1, z0, z1, top, side, skip=()):
    faces = {
        '+x': ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), (1, 0, 0)),
        '-x': ((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (-1, 0, 0)),
        '+y': ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (0, 1, 0)),
        '-y': ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, -1, 0)),
        '+z': ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, 1)),
        '-z': ((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (0, 0, -1)),
    }
    for k, (a, b, c, d, n) in faces.items():
        if k in skip:
            continue
        m.quad(a, b, c, d, n, top if k == '+y' else side)


def arc_segments(r, angle):
    step = 2 * math.acos(max(-1.0, 1 - SAG[0] / r))
    return max(2, int(math.ceil(angle / step)))


# ---------------------------------------------------------------- parsing

def floats(v, n, what):
    try:
        xs = [float(t) for t in v.split(',')]
    except ValueError:
        raise LevelError(f"{what}: expected {n} numbers, got {v!r}")
    if len(xs) != n:
        raise LevelError(f"{what}: expected {n} numbers, got {v!r}")
    return xs


class Item:
    def __init__(self, kind, kv, line):
        self.kind, self.kv, self.line = kind, kv, line
        self.used = set()

    def has(self, k):
        return k in self.kv

    def get(self, k, default=None, required=False):
        self.used.add(k)
        if k not in self.kv:
            if required:
                raise LevelError(f"line {self.line}: {self.kind} needs {k}=")
            return default
        return self.kv[k]

    def num(self, k, default=None, required=False):
        v = self.get(k, None, required)
        if v is None:
            return default
        try:
            return float(v)
        except ValueError:
            raise LevelError(f"line {self.line}: {k}= must be a number")

    def nums(self, k, n, default=None, required=False):
        v = self.get(k, None, required)
        if v is None:
            return default
        try:
            return floats(v, n, f"line {self.line}: {k}")
        except LevelError as e:
            raise LevelError(str(e))

    def rect(self):
        """rect=x0,z0,x1,z1 or at=cx,cz size=sx,sz (float32 like C)."""
        if self.has('rect'):
            x0, z0, x1, z1 = self.nums('rect', 4)
        elif self.has('at') and self.has('size'):
            cx, cz = self.nums('at', 2)
            sx, sz = self.nums('size', 2)
            hx, hz = f32(sx / 2), f32(sz / 2)
            x0, x1, z0, z1 = fsub(cx, hx), fadd(cx, hx), fsub(cz, hz), fadd(cz, hz)
        else:
            raise LevelError(f"line {self.line}: {self.kind} needs rect= or at= and size=")
        if not (x0 < x1 and z0 < z1):
            raise LevelError(f"line {self.line}: empty rect")
        return f32(x0), f32(z0), f32(x1), f32(z1)

    def mat(self, default='concrete'):
        name = self.get('mat', default)
        if name not in MATS:
            raise LevelError(f"line {self.line}: unknown material {name!r}")
        return MATS[name]

    def check_unused(self):
        extra = set(self.kv) - self.used
        if extra:
            raise LevelError(f"line {self.line}: {self.kind}: unknown key(s) "
                             + ", ".join(sorted(extra)))


def parse(text):
    items = []
    for no, raw in enumerate(text.splitlines(), 1):
        line = raw.split('#', 1)[0].strip() if '"' not in raw else raw.strip()
        if '"' in raw:
            # strip a comment that starts outside quotes
            out, q = [], False
            for ch in raw:
                if ch == '"':
                    q = not q
                if ch == '#' and not q:
                    break
                out.append(ch)
            line = ''.join(out).strip()
        if not line:
            continue
        try:
            toks = shlex.split(line)
        except ValueError as e:
            raise LevelError(f"line {no}: {e}")
        kv = {}
        for t in toks[1:]:
            if '=' not in t:
                raise LevelError(f"line {no}: expected key=value, got {t!r}")
            k, v = t.split('=', 1)
            if k in kv:
                raise LevelError(f"line {no}: {k}= given twice")
            kv[k] = v
        items.append(Item(toks[0], kv, no))
    return items


def trick_names(root):
    src = read(os.path.join(root, 'game', 'tricks.h'))
    body = src[src.index('enum {\n  TRICK_OLLIE'):]
    body = body[:body.index('};')]
    return [t for t in re.findall(r'\b(TRICK_[A-Z0-9_]+)\b', body)
            if t != 'TRICK_COUNT']


# ------------------------------------------------------------------ level

class Level:
    def __init__(self, items, tricks):
        self.tricks = tricks
        self.cols = []        # dicts
        self.segs = []        # (a, b, flags, order, name)
        self.rails = {}       # name -> seg index (resolved later)
        self.draw = []        # (mesh or None, inst) entries for chunks
        self.insts_fixed = []  # lab props: (meshname, x, y, z, yaw)
        self.floors = []      # (x0, z0, x1, z1, mat)
        self.solid_floor = []  # footprints that hide the floor under them
        self.checker = None
        self.spawns = []
        self.areas = []
        self.gaps = []
        self.challenges = []
        self.zones = []
        self.lifts = []
        self.holes = []
        self.fly = []
        self.meshes = []      # (Mesh, lod: bool, chunk key hint)
        self.shared = {}      # name -> Mesh in its own frame, drawn as instances
        self.props = []       # (shared name, x, y, z, yaw, drawn far away)
        self.signs = []       # (label, x, y, z): sign labels
        self.name = None
        self.build(items)

    # -- helpers
    def add_col(self, **c):
        c.setdefault('flags', 0)
        for k in ('x0', 'z0', 'x1', 'z1', 'y0', 'y1', 'r', 'h', 'a', 'b', 'c', 'k'):
            c[k] = f32(c.get(k, 0.0))
        self.cols.append(c)
        return len(self.cols) - 1

    def add_seg(self, a, b, flags, order, name=None):
        a = tuple(f32(v) for v in a)
        b = tuple(f32(v) for v in b)
        if math.dist(a, b) < 0.3:
            return
        self.segs.append((a, b, flags, order, name))

    def add_mesh(self, mesh, lod=False, coarse=None):
        """lod: also drawn far away (as `coarse` if given, a simpler
        version, else as is); otherwise dropped beyond the LOD distance."""
        if mesh.tris:
            far = coarse if coarse is not None else (mesh if lod else None)
            self.meshes.append((mesh, far))

    def add_prop(self, name, build, x, y, z, yaw=None, far=False):
        """An instance of the shared mesh `name` (made once by build());
        yaw in quarter turns (default: from the position, for variety)."""
        if name not in self.shared:
            m = Mesh()
            build(m)
            self.shared[name] = m
        if yaw is None:
            yaw = int(abs(x * 7.0 + z * 13.0)) % 4
        self.props.append((name, f32(x), f32(y), f32(z), yaw, far))

    def spawn_index(self, name, line):
        for i, s in enumerate(self.spawns):
            if s[0] == name:
                return i
        raise LevelError(f"line {line}: no spawn named {name!r}")

    def edge_segs(self, it, x0, z0, x1, z1, yfun, order):
        """Grindable edges of a footprint whose top height is yfun(x, z).
        Emitted west, east, north, south; each from the low coordinate."""
        g = it.get('grind', '')
        if g == 'all':
            g = 'nesw'
        for ch in g:
            if ch not in DIRS:
                raise LevelError(f"line {it.line}: grind= takes letters n e s w or 'all'")
        for ch in 'wens':
            if ch not in g:
                continue
            if ch == 'w':
                a, b = (x0, z0), (x0, z1)
            elif ch == 'e':
                a, b = (x1, z0), (x1, z1)
            elif ch == 'n':
                a, b = (x0, z0), (x1, z0)
            else:
                a, b = (x0, z1), (x1, z1)
            self.add_seg((a[0], yfun(*a), a[1]), (b[0], yfun(*b), b[1]), 0, order)

    def walls_mask(self, it, default):
        w = it.get('walls', None)
        if w is None:
            return default
        if w == 'none':
            return 0
        if w == 'all':
            return 15
        mask = 0
        for ch in w:
            if ch not in SIDE_BIT:
                raise LevelError(f"line {it.line}: walls= takes letters n e s w, 'all' or 'none'")
            mask |= SIDE_BIT[ch]
        return mask

    # -- items
    def build(self, items):
        if not items or items[0].kind != 'level':
            raise LevelError("the first line must be `level name=...`")
        for it in items:
            fn = getattr(self, 'k_' + it.kind, None)
            if fn is None:
                raise LevelError(f"line {it.line}: unknown kind {it.kind!r}")
            fn(it)
            it.check_unused()
        if not self.spawns:
            raise LevelError("a level needs at least one spawn")
        self.open_slope_seams()
        # Segment order: rails, then edges, then copings (file order within).
        self.segs.sort(key=lambda s: s[3])
        for i, s in enumerate(self.segs):
            if s[4]:
                self.rails[s[4]] = i
        self.resolve_game()

    def open_slope_seams(self):
        """A slope whose top edge lies on a box's face at the box's top
        height runs straight onto it: that stretch of the face is no wall.
        (The board's wall test grows a box by its radius, where a slope
        steeper than ~15 degrees is still more than STEP_HEIGHT below the
        top: riding up onto the box would be a head-on crash.) The rest of
        the face stays a wall, as thin colliders along it."""
        # slope up-dir -> (box side it meets, slope edge coord key, box face key)
        meet = {'n': ('s', 'z0', 'z1'), 's': ('n', 'z1', 'z0'),
                'e': ('w', 'x1', 'x0'), 'w': ('e', 'x0', 'x1')}
        slopes = [c for c in self.cols if c['kind'] == COL_SLOPE]
        for box in [c for c in self.cols if c['kind'] == COL_BOX]:
            for up, (side, se, bf) in meet.items():
                if not box['walls'] & SIDE_BIT[side]:
                    continue
                along = ('x0', 'x1') if side in 'ns' else ('z0', 'z1')
                a0, a1 = box[along[0]], box[along[1]]
                covered = []
                for sl in slopes:
                    if ('nesw'[sl['dir']] != up or abs(sl[se] - box[bf]) > 1e-3
                            or abs(sl['y1'] - box['y1']) > 1e-3):
                        continue
                    lo, hi = max(a0, sl[along[0]]), min(a1, sl[along[1]])
                    if hi > lo:
                        covered.append((lo, hi))
                if not covered:
                    continue
                box['walls'] &= ~SIDE_BIT[side]
                covered.sort()
                gaps, at = [], a0
                for lo, hi in covered:
                    if lo > at + 1e-3:
                        gaps.append((at, lo))
                    at = max(at, hi)
                if a1 > at + 1e-3:
                    gaps.append((at, a1))
                f, t = box[bf], 0.02
                inward = t if side in 'wn' else -t
                for lo, hi in gaps:
                    q0, q1 = sorted((f, f + inward))
                    if side in 'ns':
                        r = dict(x0=lo, x1=hi, z0=q0, z1=q1)
                    else:
                        r = dict(x0=q0, x1=q1, z0=lo, z1=hi)
                    self.add_col(kind=COL_BOX, dir=0, walls=SIDE_BIT[side],
                                 y0=box['y0'], y1=box['y1'], **r)

    def k_level(self, it):
        self.name = it.get('name', required=True)
        self.bounds = [f32(v) for v in it.nums('bounds', 4, required=True)]
        self.fog = it.nums('fog', 2, [10.0, 32.0])
        self.lod = it.num('lod', 0.0)
        self.cell = it.num('cell', 8.0)
        self.chunk = it.num('chunk', 16.0)
        self.ground = it.get('ground', 'asphalt')
        if self.ground not in MATS and self.ground != 'none':
            raise LevelError(f"line {it.line}: unknown ground material")

    def drawn(self, it):
        return it.get('draw', '1') != '0'

    def k_box(self, it):
        x0, z0, x1, z1 = it.rect()
        top = f32(it.num('top', required=True))
        base = f32(it.num('base', 0.0))
        self.add_col(kind=COL_BOX, dir=0, walls=self.walls_mask(it, 15),
                     x0=x0, z0=z0, x1=x1, z1=z1, y0=base, y1=top)
        if base <= 0 and self.drawn(it):
            self.solid_floor.append((x0, z0, x1, z1))
        self.edge_segs(it, x0, z0, x1, z1, lambda x, z: top, 1)
        if self.drawn(it):
            t, s = it.mat()
            m = Mesh()
            box_mesh(m, x0, x1, base, top, z0, z1, t, s,
                     skip=('-y',) if base <= 0 else ())
            self.add_mesh(m, lod=it.get('lod', '1') != '0')

    def k_building(self, it):
        x0, z0, x1, z1 = it.rect()
        h = it.num('h', required=True)
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x0, z0=z0, x1=x1,
                     z1=z1, y0=0.0, y1=h)
        self.solid_floor.append((x0, z0, x1, z1))
        t, s = it.mat('bldg1')
        m = Mesh()
        box_mesh(m, x0, x1, 0, h, z0, z1, t, s, skip=('-y',))
        far = Mesh()
        box_mesh(far, x0, x1, 0, h, z0, z1, t, s, skip=('-y',))
        # A darker band of windows on each side, set 2 cm out.
        win = MATS['glass'][1]
        bands = it.num('floors', 0)
        for k in range(int(bands)):
            y0 = 2.5 + k * 3.2
            y1 = y0 + 1.4
            if y1 > h - 0.8:
                break
            e = 0.02
            m.quad((x0 + 1, y0, z1 + e), (x1 - 1, y0, z1 + e), (x1 - 1, y1, z1 + e), (x0 + 1, y1, z1 + e), (0, 0, 1), win)
            m.quad((x0 + 1, y0, z0 - e), (x1 - 1, y0, z0 - e), (x1 - 1, y1, z0 - e), (x0 + 1, y1, z0 - e), (0, 0, -1), win)
            m.quad((x1 + e, y0, z0 + 1), (x1 + e, y0, z1 - 1), (x1 + e, y1, z1 - 1), (x1 + e, y1, z0 + 1), (1, 0, 0), win)
            m.quad((x0 - e, y0, z0 + 1), (x0 - e, y0, z1 - 1), (x0 - e, y1, z1 - 1), (x0 - e, y1, z0 + 1), (-1, 0, 0), win)
        self.add_mesh(m, lod=True, coarse=far)

    def k_slope(self, it):
        x0, z0, x1, z1 = it.rect()
        y0, y1 = (f32(v) for v in it.nums('y', 2, required=True))
        up = it.get('up', required=True)
        if up not in DIRS:
            raise LevelError(f"line {it.line}: up= must be n, e, s or w")
        d = DIRS[up]
        low_side = 'nesw'[(d + 2) % 4]
        walls = self.walls_mask(it, 15 & ~SIDE_BIT[low_side])
        self.add_col(kind=COL_SLOPE, dir=d, walls=walls, x0=x0, z0=z0,
                     x1=x1, z1=z1, y0=y0, y1=y1)
        if self.drawn(it):
            self.solid_floor.append((x0, z0, x1, z1))

        def hfun(x, z):
            if up == 'n':
                t = (z1 - z) / (z1 - z0)
            elif up == 's':
                t = (z - z0) / (z1 - z0)
            elif up == 'e':
                t = (x - x0) / (x1 - x0)
            else:
                t = (x1 - x) / (x1 - x0)
            return y0 + (y1 - y0) * t
        self.edge_segs(it, x0, z0, x1, z1, hfun, 1)
        if not self.drawn(it):
            return
        t, s = it.mat()
        m = Mesh()
        c = [(x0, z0), (x1, z0), (x1, z1), (x0, z1)]
        top = [(x, hfun(x, z), z) for x, z in c]
        rise = y1 - y0
        run = (z1 - z0) if up in 'ns' else (x1 - x0)
        ux, uz = {'n': (0, -1), 's': (0, 1), 'e': (1, 0), 'w': (-1, 0)}[up]
        n = (-ux * rise, run, -uz * rise)
        m.quad(top[0], top[1], top[2], top[3], n, t)
        # sides: each footprint edge, from the ground (or nothing) to the top
        edges = {'n': (0, 1, (0, 0, -1)), 'e': (1, 2, (1, 0, 0)),
                 's': (2, 3, (0, 0, 1)), 'w': (3, 0, (-1, 0, 0))}
        for k, (i, j, nn) in edges.items():
            a, b = c[i], c[j]
            ha, hb = top[i][1], top[j][1]
            if ha <= 1e-6 and hb <= 1e-6:
                continue
            pa, pb = (a[0], 0.0, a[1]), (b[0], 0.0, b[1])
            qa, qb = (a[0], ha, a[1]), (b[0], hb, b[1])
            if ha <= 1e-6:
                m.tri(pa, pb, qb, nn, s)
            elif hb <= 1e-6:
                m.tri(pa, pb, qa, nn, s)
            else:
                m.quad(pa, pb, qb, qa, nn, s)
        self.add_mesh(m, lod=it.get('lod', '1') != '0')

    def with_sag(self, it, build):
        SAG[0] = it.num('sag', ARC_SAGITTA)
        try:
            build(it)
        finally:
            SAG[0] = ARC_SAGITTA

    def k_qp(self, it):
        self.with_sag(it, self.build_qp)

    def k_corner(self, it):
        self.with_sag(it, self.build_corner)

    def build_qp(self, it):
        x0, z0, x1, z1 = it.rect()
        face = it.get('face', required=True)
        if face not in DIRS:
            raise LevelError(f"line {it.line}: face= must be n, e, s or w")
        r = f32(it.num('r', required=True))
        h = f32(it.num('h', r))
        base = f32(it.num('base', 0.0))
        if h > r:
            ext = r
        else:
            ext = math.sqrt(r * r - (r - h) * (r - h))
        d = DIRS[face]
        # foot, coping and back along the facing axis (world coordinates)
        if face == 's':
            foot, back = z1, z0
            coping = fsub(foot, ext) if h >= r else foot - ext
        elif face == 'n':
            foot, back = z0, z1
            coping = fadd(foot, ext) if h >= r else foot + ext
        elif face == 'e':
            foot, back = x1, x0
            coping = fsub(foot, ext) if h >= r else foot - ext
        else:
            foot, back = x0, x1
            coping = fadd(foot, ext) if h >= r else foot + ext
        depth = abs(foot - back)
        if depth + 1e-4 < ext:
            raise LevelError(f"line {it.line}: qp footprint is shallower than its transition ({ext:.2f} m)")
        walls = self.walls_mask(it, 15 & ~SIDE_BIT[face])
        if self.drawn(it):
            self.solid_floor.append((x0, z0, x1, z1))
        # rise=: on a slope, its base rising by `rise` from the x0/z0 end
        # to the other (along the ramp)
        rise = it.num('rise', 0.0)
        u0, u1 = (x0, x1) if face in 'ns' else (z0, z1)
        k = f32(rise / (u1 - u0))
        if rise and base + min(0.0, rise) < 0:
            raise LevelError(f"line {it.line}: a qp on a slope must stay above the ground")
        self.add_col(kind=COL_QP, dir=d, walls=walls, x0=x0, z0=z0, x1=x1,
                     z1=z1, y0=base, y1=fadd(base, h), r=r, h=h, a=foot,
                     b=coping, c=back, k=k)
        # coping segment
        top = base + h
        if face in 'ns':
            self.add_seg((x0, top, coping), (x1, top + rise, coping), 1, 2)
        else:
            self.add_seg((coping, top, z0), (coping, top + rise, z1), 1, 2)
        if self.drawn(it):
            t, s = it.mat('ramp')
            dt = MATS[it.get('deckmat', 'concrete')][0]
            sides = it.get('sides', '1') != '0'
            meshes = [qp_mesh(face, x0, z0, x1, z1, r, h, base, foot, back,
                              t, dt, s, sides=sides, coarse=c)
                      for c in (False, True)]
            if rise:
                meshes = [tilt_qp_mesh(m, face, u0, k, base, foot, back,
                                       (u0, u1), sides, s) for m in meshes]
            self.add_mesh(meshes[0], lod=True, coarse=meshes[1])

    def build_corner(self, it):
        cx, cz = (f32(v) for v in it.nums('at', 2, required=True))
        r0 = f32(it.num('r0', required=True))
        r = f32(it.num('r', required=True))
        h = f32(it.num('h', r))
        base = f32(it.num('base', 0.0))
        deck = it.num('deck', 1.0)
        quad = it.get('quad', required=True)
        if quad not in QUADS:
            raise LevelError(f"line {it.line}: quad= must be ne, se, sw, nw or all")
        mask = QUADS[quad]
        ext = r if h > r else math.sqrt(r * r - (r - h) * (r - h))
        R = r0 + ext + deck
        x0 = cx - R if mask & (4 | 8) else cx
        x1 = cx + R if mask & (1 | 2) else cx
        z0 = cz - R if mask & (1 | 8) else cz
        z1 = cz + R if mask & (2 | 4) else cz
        self.add_col(kind=COL_CORNER, dir=mask, walls=self.walls_mask(it, 0),
                     x0=x0, z0=z0, x1=x1, z1=z1, y0=base, y1=base + h, r=r,
                     h=h, a=cx, b=cz, c=r0)
        if self.drawn(it):
            t, s = it.mat('ramp')
            dt = MATS[it.get('deckmat', 'concrete')][0]
            self.add_mesh(corner_mesh(cx, cz, r0, r, h, base, R, mask, t, dt,
                                      s), lod=True,
                          coarse=corner_mesh(cx, cz, r0, r, h, base, R, mask,
                                             t, dt, s, coarse=True))

    def k_stairs(self, it):
        x0, z0, x1, z1 = it.rect()
        top = it.num('top', required=True)
        bottom = it.num('bottom', 0.0)
        n = int(it.num('steps', required=True))
        down = it.get('down', required=True)
        if down not in DIRS or n < 1:
            raise LevelError(f"line {it.line}: stairs need down=n/e/s/w and steps>=1")
        if not top > bottom:
            raise LevelError(f"line {it.line}: stairs: top must be above bottom")
        t, s = it.mat('granite')
        m = Mesh()
        for k in range(n):
            # tread k from the top: tread 0 is flush with the top, each
            # riser drops (top - bottom) / n, the last one to the bottom.
            hk = top - (top - bottom) * k / n
            if down in 'ns':
                L = (z1 - z0) / n
                a0 = z0 + k * L if down == 's' else z1 - (k + 1) * L
                bx0, bx1, bz0, bz1 = x0, x1, a0, a0 + L
            else:
                L = (x1 - x0) / n
                a0 = x0 + k * L if down == 'e' else x1 - (k + 1) * L
                bx0, bx1, bz0, bz1 = a0, a0 + L, z0, z1
            self.add_col(kind=COL_BOX, dir=0, walls=15, x0=bx0, z0=bz0,
                         x1=bx1, z1=bz1, y0=0.0, y1=hk)
            # Drawn: the tread, its riser (down to the next tread, or the
            # bottom), and both side profiles down to the ground. Faces
            # hidden by the neighbouring steps aren't drawn.
            lo = top - (top - bottom) * (k + 1) / n
            box_mesh(m, bx0, bx1, lo, hk, bz0, bz1, t, s,
                     skip=('-y',) + tuple(
                         f for f, d in (('+z', 'n'), ('-z', 's'), ('+x', 'w'), ('-x', 'e'))
                         if d == down) + (('-x', '+x') if down in 'ns' else ('-z', '+z')))
            for side in (('-x', '+x') if down in 'ns' else ('-z', '+z')):
                if down in 'ns':
                    x = bx0 if side == '-x' else bx1
                    m.quad((x, 0, bz0), (x, 0, bz1), (x, hk, bz1), (x, hk, bz0),
                           (-1 if side == '-x' else 1, 0, 0), s)
                else:
                    z = bz0 if side == '-z' else bz1
                    m.quad((bx0, 0, z), (bx1, 0, z), (bx1, hk, z), (bx0, hk, z),
                           (0, 0, -1 if side == '-z' else 1), s)
        # Far away: one sloped quad from the top edge to the bottom one.
        far = Mesh()
        if down in 'ns':
            zt, zb = (z0, z1) if down == 's' else (z1, z0)
            far.quad((x0, top, zt), (x1, top, zt), (x1, bottom, zb), (x0, bottom, zb),
                     (0, abs(z1 - z0), (top - bottom) * (1 if down == 's' else -1)), t)
            for x, nx in ((x0, -1), (x1, 1)):
                far.quad((x, 0, zt), (x, top, zt), (x, bottom, zb), (x, 0, zb), (nx, 0, 0), s)
        else:
            xt, xb = (x0, x1) if down == 'e' else (x1, x0)
            far.quad((xt, top, z0), (xt, top, z1), (xb, bottom, z1), (xb, bottom, z0),
                     ((top - bottom) * (1 if down == 'e' else -1), abs(x1 - x0), 0), t)
            for z, nz in ((z0, -1), (z1, 1)):
                far.quad((xt, 0, z), (xt, top, z), (xb, bottom, z), (xb, 0, z), (0, 0, nz), s)
        self.add_mesh(m, lod=True, coarse=far)
        self.solid_floor.append((x0, z0, x1, z1))

    def k_rail(self, it):
        a = it.nums('a', 3, required=True)
        b = it.nums('b', 3, required=True)
        name = it.get('name')
        solid = it.get('solid', '0') == '1'
        w = it.num('width', 0.1)
        self.add_seg(a, b, 0, 0, name)
        if solid:
            if a[1] != b[1] or (a[0] != b[0] and a[2] != b[2]):
                raise LevelError(f"line {it.line}: a solid rail must be level and along x or z")
            hw = f32(w / 2)
            if a[0] == b[0]:
                self.add_col(kind=COL_BOX, dir=0, walls=15, x0=fsub(a[0], hw),
                             x1=fadd(a[0], hw), z0=min(a[2], b[2]),
                             z1=max(a[2], b[2]), y0=0.0, y1=a[1])
            else:
                self.add_col(kind=COL_BOX, dir=0, walls=15, z0=fsub(a[2], hw),
                             z1=fadd(a[2], hw), x0=min(a[0], b[0]),
                             x1=max(a[0], b[0]), y0=0.0, y1=a[1])
        if self.drawn(it):
            t, s = it.mat('yellow')
            self.add_mesh(rail_mesh(a, b, w, t, MATS['lamp'][0],
                                    int(it.num('posts', 2))), lod=False)

    def k_floor(self, it):
        x0, z0, x1, z1 = it.rect()
        name = it.get('mat', required=True)
        if name not in MATS:
            raise LevelError(f"line {it.line}: unknown material {name!r}")
        tile = it.num('checker', 0.0)
        name2 = it.get('mat2', None)
        if name2 is not None and name2 not in MATS:
            raise LevelError(f"line {it.line}: unknown material {name2!r}")
        self.floors.append((x0, z0, x1, z1, name, name2, tile))

    def k_checker(self, it):
        n = int(it.num('n', required=True))
        size = it.num('size', required=True)
        self.checker = (n, size, it.get('mesh', 'ground_block'))

    def k_prop(self, it):
        name = it.get('mesh', required=True)
        x, y, z = it.nums('at', 3, required=True)
        yaw = int(it.num('yaw', 0)) // 90 % 4
        self.insts_fixed.append((name, x, y, z, yaw))

    def k_lamp(self, it):
        x, z = it.nums('at', 2, required=True)
        m = Mesh()
        c = MATS['lamp'][0]
        box_mesh(m, x - 0.07, x + 0.07, 0, 4.2, z - 0.07, z + 0.07, c, c, skip=('-y', '+y'))
        box_mesh(m, x - 0.25, x + 0.25, 4.2, 4.4, z - 0.25, z + 0.25, MATS['light'][0], c)
        self.add_mesh(m)
        # The pole blocks (a little wider than drawn); nothing to land on.
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x - 0.1, z0=z - 0.1,
                     x1=x + 0.1, z1=z + 0.1, y0=0.0, y1=4.4)

    def k_tree(self, it):
        x, z = it.nums('at', 2, required=True)
        base = it.num('base', 0.0)
        s = it.num('size', 1.0)

        def build(m):
            tc = MATS['trunk'][0]
            box_mesh(m, -0.12, 0.12, 0, 2.0 * s, -0.12, 0.12, tc, tc, skip=('-y', '+y'))
            lt, ls = MATS['leaves']
            # an octahedral crown
            cy, rr, hh = 3.0 * s, 1.4 * s, 1.5 * s
            ring = [(rr, cy, 0), (0, cy, rr), (-rr, cy, 0), (0, cy, -rr)]
            topp, bot = (0, cy + hh, 0), (0, cy - hh * 0.7, 0)
            for i in range(4):
                a, b = ring[i], ring[(i + 1) % 4]
                mx, mz = (a[0] + b[0]) / 2, (a[2] + b[2]) / 2
                m.tri(a, b, topp, (mx, 0.6, mz), lt)
                m.tri(a, b, bot, (mx, -0.6, mz), ls)
        self.add_prop(f"tree{int(round(s * 100))}", build, x, base, z, yaw=0)
        # The trunk blocks, up to the crown's top (nothing to land on).
        cy, hh = base + 3.0 * s, 1.5 * s
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x - 0.15, z0=z - 0.15,
                     x1=x + 0.15, z1=z + 0.15, y0=base, y1=cy + hh)

    def k_bush(self, it):
        """A low bush: solid up to its top (too tall to ollie)."""
        x, z = it.nums('at', 2, required=True)
        base = it.num('base', 0.0)
        s = it.num('size', 1.0)

        def build(m):
            lt, ls = MATS['bush']
            r, h = 0.8 * s, 1.0 * s
            ring = [(r, 0.35 * h, 0), (0, 0.35 * h, r), (-r, 0.35 * h, 0), (0, 0.35 * h, -r)]
            topp = (0, h, 0)
            for i in range(4):
                a, b = ring[i], ring[(i + 1) % 4]
                mx, mz = (a[0] + b[0]) / 2, (a[2] + b[2]) / 2
                m.tri(a, b, topp, (mx, 0.7, mz), lt)
                fa, fb = (a[0], 0, a[2]), (b[0], 0, b[2])
                m.quad(fa, fb, b, a, (mx, 0, mz), ls)
        self.add_prop(f"bush{int(round(s * 100))}", build, x, base, z)
        r = 0.6 * s
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x - r, z0=z - r,
                     x1=x + r, z1=z + r, y0=base, y1=base + 1.0 * s)

    def k_sign(self, it):
        """A signpost: a post and an arrow board pointing `dir`, coloured
        by destination; the game writes `to` over it when you're near."""
        x, z = it.nums('at', 2, required=True)
        base = it.num('base', 0.0)
        to = it.get('to', required=True)
        d = it.get('dir', required=True)
        if d not in DIRS:
            raise LevelError(f"line {it.line}: dir= must be n, e, s or w")
        col = SIGN_COLS.get(to)
        if col is None:
            raise LevelError(f"line {it.line}: no sign colour for {to!r}")

        def build(m):
            pc = MATS['lamp'][0]
            box_mesh(m, -0.06, 0.06, 0, 2.5, -0.06, 0.06, pc, pc, skip=('-y',))
            # the board: an arrow along +x, both faces, its edges drawn
            y0, y1, ze = 1.9, 2.4, 0.04
            pts = [(-0.7, y0), (0.5, y0), (0.5, y0 - 0.12), (0.95, (y0 + y1) / 2),
                   (0.5, y1 + 0.12), (0.5, y1), (-0.7, y1)]
            for zz, nz in ((ze, 1), (-ze, -1)):
                m.quad((-0.7, y0, zz), (0.5, y0, zz), (0.5, y1, zz), (-0.7, y1, zz), (0, 0, nz), col)
                m.tri((0.5, y0 - 0.12, zz), (0.95, (y0 + y1) / 2, zz), (0.5, y1 + 0.12, zz), (0, 0, nz), col)
            edge = MATS['light'][0]
            for i in range(len(pts)):
                (ax, ay), (bx, by) = pts[i], pts[(i + 1) % len(pts)]
                nx, ny = by - ay, ax - bx  # outward (counter-clockwise ring)
                m.quad((ax, ay, -ze), (bx, by, -ze), (bx, by, ze), (ax, ay, ze), (nx, ny, 0), edge)
        yaw = {'e': 0, 'n': 1, 'w': 2, 's': 3}[d]
        self.add_prop(f"sign_{to.lower()}", build, x, base, z, yaw=yaw)
        self.signs.append((to, f32(x), f32(base + 2.75), f32(z)))
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x - 0.1, z0=z - 0.1,
                     x1=x + 0.1, z1=z + 0.1, y0=base, y1=base + 2.5)

    def k_road(self, it):
        """Road paint along a path (x,z pairs, turning corners with radius
        r): width= of `mat`, then `edge` m of `edgemat` either side. Paint
        on the 1 m floor grid, in file order with the floors."""
        try:
            pts = [float(v) for v in it.get('path', required=True).split(',')]
        except ValueError:
            raise LevelError(f"line {it.line}: path= takes numbers")
        if len(pts) < 4 or len(pts) % 2:
            raise LevelError(f"line {it.line}: path= takes x,z pairs")
        mat = it.get('mat', 'road')
        emat = it.get('edgemat', 'sidewalk')
        for nm in (mat, emat):
            if nm not in MATS:
                raise LevelError(f"line {it.line}: unknown material {nm!r}")
        cells = road_cells([(pts[i], pts[i + 1]) for i in range(0, len(pts), 2)],
                           it.num('width', 10.0), it.num('r', 0.0),
                           it.num('edge', 0.0), mat, emat)
        self.floors.append(('road', cells))

    def k_bench(self, it):
        x0, z0, x1, z1 = it.rect()
        top = it.num('top', 0.45)
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x0, z0=z0, x1=x1,
                     z1=z1, y0=0.0, y1=top)
        self.edge_segs(it, x0, z0, x1, z1, lambda x, z: top, 1)
        t, s = it.mat('wood')
        legc = MATS['metal'][1]
        m = Mesh()
        box_mesh(m, x0, x1, top - 0.08, top, z0, z1, t, s)
        along_x = (x1 - x0) >= (z1 - z0)
        for f in (0.12, 0.88):
            if along_x:
                lx = x0 + (x1 - x0) * f
                box_mesh(m, lx - 0.05, lx + 0.05, 0, top - 0.08, z0 + 0.04, z1 - 0.04, legc, legc, skip=('-y', '+y'))
            else:
                lz = z0 + (z1 - z0) * f
                box_mesh(m, x0 + 0.04, x1 - 0.04, 0, top - 0.08, lz - 0.05, lz + 0.05, legc, legc, skip=('-y', '+y'))
        self.add_mesh(m, lod=False)

    def k_spawn(self, it):
        name = it.get('name', required=True)
        x, y, z = it.nums('at', 3, required=True)
        yaw = it.num('yaw', 0.0)
        self.spawns.append((name, x, y, z, math.radians(yaw)))

    def k_area(self, it):
        self.areas.append((it.get('name', required=True),
                           it.get('id', required=True),
                           it.get('spawn', required=True), it.line))

    def k_gap(self, it):
        self.gaps.append((it.get('name', required=True),
                          it.nums('from', 4, required=True),
                          it.nums('to', 4, required=True),
                          1 if it.get('hidden', '0') == '1' else 0))

    def k_challenge(self, it):
        c = {k: it.get(k) for k in ('name', 'area', 'type', 'spawn', 'intro',
                                    'trick', 'gap', 'rail')}
        c['target'] = it.num('target', 0)
        c['time'] = it.num('time', 120)
        c['at'] = it.nums('at', 3, required=True)
        c['line'] = it.line
        for k in ('name', 'area', 'type', 'spawn', 'intro'):
            if c[k] is None:
                raise LevelError(f"line {it.line}: challenge needs {k}=")
        self.challenges.append(c)

    def k_zone(self, it):
        x0, z0, x1, z1 = it.rect()
        f0, f1 = it.nums('fog', 2, required=True)
        self.zones.append((x0, z0, x1, z1, f0, f1, it.num('lod', 0.0),
                           it.num('blend', 10.0)))

    def k_pit(self, it):
        """A hole in the ground with a floor `floor` m down (negative).
        Its rim must be covered by bowl decks or transitions: the pit
        itself has no side walls."""
        x0, z0, x1, z1 = it.rect()
        fl = f32(it.num('floor', required=True))
        if fl >= 0:
            raise LevelError(f"line {it.line}: pit floor= must be below 0")
        self.holes.append((x0, z0, x1, z1))
        self.add_col(kind=COL_BOX, dir=0, walls=0, x0=x0, z0=z0, x1=x1,
                     z1=z1, y0=fl - 1.0, y1=fl)
        self.solid_floor.append((x0, z0, x1, z1))
        t, side = it.mat('parkconcrete')
        m = Mesh()
        m.quad((x0, fl, z0), (x0, fl, z1), (x1, fl, z1), (x1, fl, z0), (0, 1, 0), t)
        # A skirt round the rim, down to the floor, facing both ways: the
        # ground and the bowl pieces meet along the rim without shared
        # vertices, and any hairline gap there shows this, not the sky.
        rim = [(x0, z0), (x1, z0), (x1, z1), (x0, z1)]
        for i in range(4):
            (ax, az), (bx, bz) = rim[i], rim[(i + 1) % 4]
            nx, nz = bz - az, ax - bx  # outward for this winding
            for sgn in (1, -1):
                m.quad((ax, fl, az), (bx, fl, bz), (bx, 0, bz), (ax, 0, az),
                       (sgn * nx, 0, sgn * nz), side)
        self.add_mesh(m, lod=True)

    def k_lift(self, it):
        x0, z0, x1, z1 = it.rect()
        self.lifts.append((x0, z0, x1, z1, it.get('spawn', required=True),
                           it.line))

    def k_fly(self, it):
        e = it.nums('eye', 3, required=True)
        t = it.nums('look', 3, required=True)
        self.fly.append(tuple(e) + tuple(t))

    def resolve_game(self):
        self.area_rows = []
        area_ids = {}
        for name, aid, spawn, line in self.areas:
            area_ids[aid] = len(self.area_rows)
            self.area_rows.append((name, self.spawn_index(spawn, line)))
        gap_ids = {g[0]: i for i, g in enumerate(self.gaps)}
        self.ch_rows = []
        for c in self.challenges:
            line = c['line']
            if c['type'] not in CH_KINDS:
                raise LevelError(f"line {line}: unknown challenge type {c['type']!r}")
            if c['area'] not in area_ids:
                raise LevelError(f"line {line}: unknown area {c['area']!r}")
            trick = '0'
            if c['trick']:
                if c['trick'] == 'ANY_GRAB':
                    trick = 'CH_ANY_GRAB'
                elif c['trick'] == 'ANY_FLIP':
                    trick = 'CH_ANY_FLIP'
                elif 'TRICK_' + c['trick'] in self.tricks:
                    trick = 'TRICK_' + c['trick']
                else:
                    raise LevelError(f"line {line}: unknown trick {c['trick']!r}")
            gap = -1
            if c['gap']:
                if c['gap'] not in gap_ids:
                    raise LevelError(f"line {line}: unknown gap {c['gap']!r}")
                gap = gap_ids[c['gap']]
            seg = -1
            if c['rail']:
                if c['rail'] not in self.rails:
                    raise LevelError(f"line {line}: unknown rail {c['rail']!r}")
                seg = self.rails[c['rail']]
            kind = c['type']
            if kind in ('trick',) and c['trick'] is None:
                raise LevelError(f"line {line}: a trick challenge needs trick=")
            if kind in ('gap',) and gap < 0:
                raise LevelError(f"line {line}: a gap challenge needs gap=")
            if kind == 'grind' and seg < 0:
                raise LevelError(f"line {line}: a grind challenge needs rail=")
            if kind in ('score', 'combo') and c['target'] <= 0:
                raise LevelError(f"line {line}: a {kind} challenge needs target=")
            self.ch_rows.append(dict(
                name=c['name'], intro=c['intro'], kind=CH_KINDS[kind],
                area=area_ids[c['area']], spawn=self.spawn_index(c['spawn'], line),
                trick=trick, gap=gap, seg=seg, target=int(c['target']),
                time=int(c['time']), at=c['at']))
        self.lift_rows = [(x0, z0, x1, z1, self.spawn_index(sp, line))
                          for x0, z0, x1, z1, sp, line in self.lifts]


# ----------------------------------------------------------- mesh builders

def qp_mesh(face, x0, z0, x1, z1, r, h, base, foot, back, top, deck, side,
            sides=True, coarse=False):
    """Built facing +z (south) in local (u along, w depth: foot at w=0, body
    at w<0), then mapped to the world."""
    m = Mesh()
    if face in 'ns':
        u0, u1 = x0, x1
    else:
        u0, u1 = z0, z1
    depth = abs(foot - back)
    ang = math.pi / 2 if h >= r else math.acos((r - h) / r)
    segs = arc_segments(r, ang)
    if coarse:
        segs = max(2, segs // 3)
    arc = [(-r * math.sin(a), r - r * math.cos(a))
           for a in (ang * i / segs for i in range(segs + 1))]
    if h > r:
        arc.append((-r, h))
    loc = []

    def W(u, y, w):
        y += base
        if face == 's':
            return (u, y, foot + w)
        if face == 'n':
            return (u, y, foot - w)
        if face == 'e':
            return (foot + w, y, u)
        return (foot - w, y, u)

    def N(nu, ny, nw):
        if face == 's':
            return (nu, ny, nw)
        if face == 'n':
            return (nu, ny, -nw)
        if face == 'e':
            return (nw, ny, nu)
        return (-nw, ny, nu)
    # the mapping mirrors for n and e: winding is fixed by the normal test
    for i in range(len(arc) - 1):
        (wa, ya), (wb, yb) = arc[i], arc[i + 1]
        if i < segs:
            mid = ang * (i + 0.5) / segs
            n = (0, math.cos(mid), math.sin(mid))
        else:
            n = (0, 0, 1)
        m.quad(W(u0, ya, wa), W(u1, ya, wa), W(u1, yb, wb), W(u0, yb, wb),
               N(*n), top)
    wc = arc[-1][0]
    wbk = -depth
    if wbk < wc - 1e-4:
        m.quad(W(u0, h, wc), W(u1, h, wc), W(u1, h, wbk), W(u0, h, wbk),
               N(0, 1, 0), deck)
    m.quad(W(u0, 0, wbk), W(u1, 0, wbk), W(u1, h, wbk), W(u0, h, wbk),
           N(0, 0, -1), side)
    if sides:
        profile = arc + [(wbk, h)]
        for u, nu in ((u0, -1), (u1, 1)):
            for i in range(len(profile) - 1):
                (wa, ya), (wb, yb) = profile[i], profile[i + 1]
                m.tri(W(u, 0, wbk), W(u, ya, wa), W(u, yb, wb), N(nu, 0, 0),
                      side)
    return m


def tilt_qp_mesh(m, face, u0, k, base, foot, back, span, sides, side):
    """A quarter pipe mesh on a slope: every vertex raised by k per metre
    along the ramp from u0, then skirts from its raised bottom down to the
    ground (the back, and the ends if drawn), so nothing shows under it."""
    along_x = face in 'ns'
    out = Mesh()
    for (a, b, c), col in m.tris:
        pts = []
        for x, y, z in (a, b, c):
            u = x if along_x else z
            pts.append((x, y + k * (u - u0), z))
        out.tris.append((tuple(pts), col))

    def P(u, w, y):
        return (u, y, w) if along_x else (w, y, u)
    ua, ub = span
    ya, yb = base + k * (ua - u0), base + k * (ub - u0)
    out_n = {'s': (0, 0, -1), 'n': (0, 0, 1), 'e': (-1, 0, 0), 'w': (1, 0, 0)}[face]
    if max(ya, yb) > 1e-6:
        # the back: under the deck's back edge
        out.quad(P(ua, back, 0.0), P(ub, back, 0.0), P(ub, back, yb), P(ua, back, ya), out_n, side)
        if sides:
            for u, y, sgn in ((ua, ya, -1), (ub, yb, 1)):
                if y > 1e-6:
                    n = (sgn, 0, 0) if along_x else (0, 0, sgn)
                    out.quad(P(u, foot, 0.0), P(u, back, 0.0), P(u, back, y), P(u, foot, y), n, side)
    return out


def corner_mesh(cx, cz, r0, r, h, base, R, mask, top, deck, side,
                coarse=False):
    m = Mesh()
    ang = math.pi / 2 if h >= r else math.acos((r - h) / r)
    # The same profile as a quarter pipe of that radius, so a corner and
    # the walls beside it share their seam vertices (no cracks).
    segs = arc_segments(r, ang)
    prof = [(r0 + r * math.sin(a), r - r * math.cos(a))
            for a in (ang * i / segs for i in range(segs + 1))]
    if h > r:
        prof.append((r0 + r, h))
    rc = prof[-1][0]
    # quadrant k: angle range starting direction
    quads = [(1, (0.0, -1.0), (1.0, 0.0)),   # NE: from -z to +x
             (2, (1.0, 0.0), (0.0, 1.0)),    # SE
             (4, (0.0, 1.0), (-1.0, 0.0)),   # SW
             (8, (-1.0, 0.0), (0.0, -1.0))]  # NW
    nseg = max(3, int(math.ceil((math.pi / 2) * rc / 2.2)))
    nseg = min(nseg, 6)
    if coarse:
        segs, nseg = 2, 2
        prof = [(r0 + r * math.sin(a), r - r * math.cos(a))
                for a in (ang * i / segs for i in range(segs + 1))]
        if h > r:
            prof.append((r0 + r, h))
    for bit, a, b in quads:
        if not mask & bit:
            continue
        dirs = []
        for j in range(nseg + 1):
            t = (math.pi / 2) * j / nseg
            dirs.append((a[0] * math.cos(t) + b[0] * math.sin(t),
                         a[1] * math.cos(t) + b[1] * math.sin(t)))

        def P(d, rho, y):
            return (cx + d[0] * rho, base + y, cz + d[1] * rho)
        for j in range(nseg):
            d0, d1 = dirs[j], dirs[j + 1]
            dm = ((d0[0] + d1[0]) / 2, (d0[1] + d1[1]) / 2)
            for i in range(len(prof) - 1):
                (ra, ya), (rb, yb) = prof[i], prof[i + 1]
                if i < segs:
                    mid = ang * (i + 0.5) / segs
                    n = (-dm[0] * math.sin(mid), math.cos(mid), -dm[1] * math.sin(mid))
                else:
                    n = (-dm[0], 0, -dm[1])
                m.quad(P(d0, ra, ya), P(d1, ra, ya), P(d1, rb, yb),
                       P(d0, rb, yb), n, top)
        # deck: square corner minus the disc, fanned from the far corner
        corner = (cx + (a[0] + b[0]) * R, base + h, cz + (a[1] + b[1]) * R)
        rim = [P(d, rc, h) for d in dirs]
        for j in range(nseg):
            m.tri(corner, rim[j], rim[j + 1], (0, 1, 0), deck)
        m.tri(corner, P(a, R, h), rim[0], (0, 1, 0), deck)
        m.tri(corner, rim[-1], P(b, R, h), (0, 1, 0), deck)
        # outer sides of the square
        for d in (a, b):
            pass
    return m


def rail_mesh(a, b, w, bar, post, posts):
    m = Mesh()
    ax, ay, az = a
    bx, by, bz = b
    hw = w / 2
    th = 0.12
    dx, dz = bx - ax, bz - az
    L = math.hypot(dx, dz)
    if L < 1e-6:
        return m
    ux, uz = dx / L, dz / L
    px, pz = -uz * hw, ux * hw  # across
    # a bar: four long faces (top, bottom, two sides)
    A = lambda s, t, y: (ax + (bx - ax) * s + px * t, ay + (by - ay) * s + y, az + (bz - az) * s + pz * t)
    top = [A(0, -1, 0), A(1, -1, 0), A(1, 1, 0), A(0, 1, 0)]
    bot = [A(0, -1, -th), A(1, -1, -th), A(1, 1, -th), A(0, 1, -th)]
    slope = (by - ay) / L
    nup = (-ux * slope, 1, -uz * slope)
    m.quad(*top, nup, bar)
    m.quad(bot[0], bot[3], bot[2], bot[1], (-nup[0], -1, -nup[2]), bar)
    m.quad(bot[0], bot[1], top[1], top[0], (-px, 0, -pz), bar)
    m.quad(bot[3], bot[2], top[2], top[3], (px, 0, pz), bar)
    m.quad(bot[0], top[0], top[3], bot[3], (-ux, -slope, -uz), bar)
    m.quad(bot[1], top[1], top[2], bot[2], (ux, slope, uz), bar)
    if posts > 0:
        for k in range(posts):
            s = 0.12 + 0.76 * (k / (posts - 1) if posts > 1 else 0.5)
            x, z = ax + dx * s, az + dz * s
            y = ay + (by - ay) * s - th
            box_mesh(m, x - 0.05, x + 0.05, 0, y, z - 0.05, z + 0.05, post,
                     post, skip=('-y', '+y'))
    return m


# ----------------------------------------------------------------- output

def road_cells(P, w, r, e, mat, emat):
    """1 m cells (i, j) -> material: within w/2 of the path (its corners
    rounded with radius r, its ends square), then an edge e wide."""
    line = [P[0]]
    for i in range(1, len(P) - 1):
        ax, az = P[i][0] - P[i - 1][0], P[i][1] - P[i - 1][1]
        la = math.hypot(ax, az)
        bx, bz = P[i + 1][0] - P[i][0], P[i + 1][1] - P[i][1]
        lb = math.hypot(bx, bz)
        ax, az, bx, bz = ax / la, az / la, bx / lb, bz / lb
        rr = min(r, la / 2, lb / 2)
        if rr <= 0 or abs(ax * bz - az * bx) < 1e-6:
            line.append(P[i])
            continue
        t0 = (P[i][0] - ax * rr, P[i][1] - az * rr)
        t1 = (P[i][0] + bx * rr, P[i][1] + bz * rr)
        # centre: from t0 toward the inside of the turn
        side = 1 if ax * bz - az * bx > 0 else -1
        c = (t0[0] - az * rr * side, t0[1] + ax * rr * side)
        a0 = math.atan2(t0[1] - c[1], t0[0] - c[0])
        a1 = math.atan2(t1[1] - c[1], t1[0] - c[0])
        d = (a1 - a0 + math.pi) % (2 * math.pi) - math.pi
        for k in range(17):
            a = a0 + d * k / 16
            line.append((c[0] + rr * math.cos(a), c[1] + rr * math.sin(a)))
    line.append(P[-1])
    xs, zs = [q[0] for q in line], [q[1] for q in line]
    m = w / 2 + e + 1
    out = {}
    for j in range(int(math.floor(min(zs) - m)), int(math.ceil(max(zs) + m))):
        for i in range(int(math.floor(min(xs) - m)), int(math.ceil(max(xs) + m))):
            px, pz = i + 0.5, j + 0.5
            best = 1e9
            for k, ((x0, z0), (x1, z1)) in enumerate(zip(line, line[1:])):
                dx, dz = x1 - x0, z1 - z0
                L = dx * dx + dz * dz
                t = 0.0 if L == 0 else ((px - x0) * dx + (pz - z0) * dz) / L
                # square ends: nothing before the start or past the end
                if (k == 0 and t < 0.0) or (k == len(line) - 2 and t > 1.0):
                    continue
                t = max(0.0, min(1.0, t))
                best = min(best, math.hypot(px - x0 - dx * t, pz - z0 - dz * t))
            if best <= w / 2:
                out[(i, j)] = mat
            elif best <= w / 2 + e:
                out[(i, j)] = emat
    return out


def floor_rects(lv):
    """Ground paint, flattened to non-overlapping rectangles: a 1 m grid of
    materials (later floors win), merged greedily per chunk."""
    x0, z0, x1, z1 = lv.bounds
    gx0, gz0 = math.floor(x0), math.floor(z0)
    W, H = int(math.ceil(x1) - gx0), int(math.ceil(z1) - gz0)
    grid = [[lv.ground] * W for _ in range(H)]
    for fl in lv.floors:
        if fl[0] == 'road':
            for (i, j), mat in fl[1].items():
                if 0 <= i - gx0 < W and 0 <= j - gz0 < H:
                    grid[j - gz0][i - gx0] = mat
            continue
        fx0, fz0, fx1, fz1, mat, mat2, tile = fl
        for j in range(max(0, int(math.floor(fz0 - gz0))), min(H, int(math.ceil(fz1 - gz0)))):
            for i in range(max(0, int(math.floor(fx0 - gx0))), min(W, int(math.ceil(fx1 - gx0)))):
                cxm, czm = gx0 + i + 0.5, gz0 + j + 0.5
                if fx0 <= cxm <= fx1 and fz0 <= czm <= fz1:
                    if mat2 and tile > 0:
                        k = int(math.floor((cxm - fx0) / tile)) + int(math.floor((czm - fz0) / tile))
                        grid[j][i] = mat if k % 2 == 0 else mat2
                    else:
                        grid[j][i] = mat
    # No floor under solids, except a 1 m margin inside their edges: a
    # solid's base meets the floor without shared vertices, and a hairline
    # gap there must show floor, not the sky. Pits are holes: all open.
    holes = set(lv.holes)
    for sx0, sz0, sx1, sz1 in lv.solid_floor:
        m = 0 if (sx0, sz0, sx1, sz1) in holes else 1
        for j in range(max(0, int(math.ceil(sz0 - gz0)) + m), min(H, int(math.floor(sz1 - gz0)) - m)):
            for i in range(max(0, int(math.ceil(sx0 - gx0)) + m), min(W, int(math.floor(sx1 - gx0)) - m)):
                grid[j][i] = None
    rects = []
    ch = int(lv.chunk)
    for cj in range(0, H, ch):
        for ci in range(0, W, ch):
            done = set()
            for j in range(cj, min(H, cj + ch)):
                for i in range(ci, min(W, ci + ch)):
                    if (i, j) in done or grid[j][i] is None:
                        continue
                    mat = grid[j][i]
                    i2 = i
                    while i2 + 1 < min(W, ci + ch) and grid[j][i2 + 1] == mat and (i2 + 1, j) not in done:
                        i2 += 1
                    j2 = j
                    while j2 + 1 < min(H, cj + ch) and all(
                            grid[j2 + 1][k] == mat and (k, j2 + 1) not in done
                            for k in range(i, i2 + 1)):
                        j2 += 1
                    for jj in range(j, j2 + 1):
                        for ii in range(i, i2 + 1):
                            done.add((ii, jj))
                    rects.append((gx0 + i, gz0 + j, gx0 + i2 + 1, gz0 + j2 + 1, mat))
    return rects


def split_pieces(tris):
    """Groups triangles into pieces of at most MAX_VERTS shared vertices,
    keeping each piece spatially tight (sorted along its longer axis)."""
    pieces, cur, verts = [], [], {}
    for t in tris:
        need = [p for p in t[0] if p not in verts]
        if len(verts) + len(need) > MAX_VERTS:
            pieces.append(cur)
            cur, verts = [], {}
        for p in t[0]:
            verts.setdefault(p, len(verts))
        cur.append(t)
    if cur:
        pieces.append(cur)
    return pieces


def bounds_sphere(points):
    lo = [min(p[i] for p in points) for i in range(3)]
    hi = [max(p[i] for p in points) for i in range(3)]
    c = [(lo[i] + hi[i]) / 2 for i in range(3)]
    r = max(math.dist(c, p) for p in points)
    return c, r * 1.001 + 1e-3


def rgb565(c):
    return f"RGB565({c[0]}, {c[1]}, {c[2]})"


def emit_level(lv, out, mesh_names):
    p = 'k_' + ident(lv.name)
    x0, z0, x1, z1 = lv.bounds
    cell = lv.cell
    gw = int(math.ceil((x1 - x0) / cell))
    gh = int(math.ceil((z1 - z0) / cell))

    # colliders
    out.append(f"static const lvl_col_t {p}_cols[] = {{")
    for c in lv.cols:
        out.append("    {%d, %d, %d, %d, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s}," % (
            c['kind'], c['dir'], c['walls'], c['flags'], cfloat(c['x0']),
            cfloat(c['z0']), cfloat(c['x1']), cfloat(c['z1']), cfloat(c['y0']),
            cfloat(c['y1']), cfloat(c['r']), cfloat(c['h']), cfloat(c['a']),
            cfloat(c['b']), cfloat(c['c']), cfloat(c['k'])))
    out.append("};")
    out.append(f"static const lvl_seg_t {p}_segs[] = {{")
    for a, b, flags, _, _ in lv.segs:
        out.append("    {%s, %s, %s, %s, %s, %s, %d}," % (
            *(cfloat(v) for v in a), *(cfloat(v) for v in b), flags))
    if not lv.segs:
        out.append("    {0}")
    out.append("};")

    # grid
    col_cells = [[] for _ in range(gw * gh)]
    seg_cells = [[] for _ in range(gw * gh)]

    def cover(bx0, bz0, bx1, bz1, lst, idx):
        i0 = max(0, int(math.floor((bx0 - x0) / cell)))
        i1 = min(gw - 1, int(math.floor((bx1 - x0) / cell)))
        j0 = max(0, int(math.floor((bz0 - z0) / cell)))
        j1 = min(gh - 1, int(math.floor((bz1 - z0) / cell)))
        for j in range(j0, j1 + 1):
            for i in range(i0, i1 + 1):
                lst[j * gw + i].append(idx)
    for k, c in enumerate(lv.cols):
        cover(c['x0'] - GRID_MARGIN, c['z0'] - GRID_MARGIN,
              c['x1'] + GRID_MARGIN, c['z1'] + GRID_MARGIN, col_cells, k)
    for k, (a, b, _, _, _) in enumerate(lv.segs):
        cover(min(a[0], b[0]) - SEG_MARGIN, min(a[2], b[2]) - SEG_MARGIN,
              max(a[0], b[0]) + SEG_MARGIN, max(a[2], b[2]) + SEG_MARGIN,
              seg_cells, k)
    items, col_start, seg_start = [], [], []
    for lst in col_cells:
        col_start.append(len(items))
        items.extend(sorted(lst))
    col_start.append(len(items))
    for lst in seg_cells:
        seg_start.append(len(items))
        items.extend(sorted(lst))
    seg_start.append(len(items))
    lv.stats = dict(cols=len(lv.cols), segs=len(lv.segs), cells=gw * gh,
                    max_cell_cols=max(len(l) for l in col_cells),
                    max_cell_segs=max(len(l) for l in seg_cells))
    assert len(items) < 65536

    def arr(name, typ, vals):
        out.append(f"static const {typ} {name}[] = {{")
        for i in range(0, len(vals), 16):
            out.append("    " + ", ".join(str(v) for v in vals[i:i + 16]) + ",")
        out.append("};")
    arr(f"{p}_col_start", 'uint16_t', col_start)
    arr(f"{p}_seg_start", 'uint16_t', seg_start)
    arr(f"{p}_items", 'uint16_t', items or [0])

    # render: generated meshes by chunk
    chunk = lv.chunk
    cw = int(math.ceil((x1 - x0) / chunk))
    chh = int(math.ceil((z1 - z0) / chunk))
    by_chunk = {}

    def chunk_of(x, z):
        i = min(cw - 1, max(0, int((x - x0) // chunk)))
        j = min(chh - 1, max(0, int((z - z0) // chunk)))
        return j * cw + i
    for mesh, lod in lv.meshes:  # lod: the far version, or None
        pts = [q for t in mesh.tris for q in t[0]]
        cxm = sum(q[0] for q in pts) / len(pts)
        czm = sum(q[2] for q in pts) / len(pts)
        by_chunk.setdefault(chunk_of(cxm, czm), []).append((mesh, lod))
    if lv.ground != 'none':
        rects = floor_rects(lv)
        # Every tile corner, indexed by the lines it lies on, so each tile
        # can take its neighbours' corners into its own edges: no
        # T-junctions, so no pixel cracks between tiles.
        on_x, on_z = {}, {}
        for fx0, fz0, fx1, fz1, _ in rects:
            for x, z in ((fx0, fz0), (fx1, fz0), (fx1, fz1), (fx0, fz1)):
                on_x.setdefault(x, set()).add(z)
                on_z.setdefault(z, set()).add(x)
        for fx0, fz0, fx1, fz1, mat in rects:
            m = Mesh()
            col = MATS[mat][0]
            inner = lambda vals, a, b: sorted(v for v in vals if a < v < b)
            ring = ([(fx0, z) for z in [fz0] + inner(on_x.get(fx0, ()), fz0, fz1)] +
                    [(x, fz1) for x in [fx0] + inner(on_z.get(fz1, ()), fx0, fx1)] +
                    [(fx1, z) for z in [fz1] + inner(on_x.get(fx1, ()), fz0, fz1)[::-1]] +
                    [(x, fz0) for x in [fx1] + inner(on_z.get(fz0, ()), fx0, fx1)[::-1]])
            if len(ring) == 4:
                m.quad((fx0, 0, fz0), (fx0, 0, fz1), (fx1, 0, fz1),
                       (fx1, 0, fz0), (0, 1, 0), col)
            else:
                c = ((fx0 + fx1) / 2, 0, (fz0 + fz1) / 2)
                for i in range(len(ring)):
                    a, b = ring[i], ring[(i + 1) % len(ring)]
                    m.tri(c, (a[0], 0, a[1]), (b[0], 0, b[1]), (0, 1, 0), col)
            by_chunk.setdefault(chunk_of((fx0 + fx1) / 2, (fz0 + fz1) / 2),
                                []).insert(0, (m, m))
    insts = []    # (mesh symbol, x, y, z, yaw)
    chunks = []   # (center, radius, first, n, lod_first, lod_n)
    mesh_defs = []
    # shared meshes (trees, bushes, signs): defined once, placed by instances
    shared_sym, shared_bounds = {}, {}
    for name, m in sorted(lv.shared.items()):
        sym = f"{p}_s_{name}"
        shared_sym[name] = sym
        mesh_defs.append((sym, m.tris))
        pts = [q for t in m.tris for q in t[0]]
        shared_bounds[name] = bounds_sphere(pts)
    props_by_chunk = {}
    for prop in lv.props:
        props_by_chunk.setdefault(chunk_of(prop[1], prop[3]), []).append(prop)
    for key in props_by_chunk:
        by_chunk.setdefault(key, [])
    n_tris = 0
    # fixed instances (lab): one chunk, in file order
    if lv.checker or lv.insts_fixed:
        first = len(insts)
        pts = []
        if lv.checker:
            n, size, mname = lv.checker
            half = n * size * 0.5
            for i in range(n):
                for j in range(n):
                    insts.append((f"&mesh_{mname}", f32(-half + i * size), 0.0,
                                  f32(-half + j * size), 0))
            pts += [(-half, 0, -half), (half, 3, half)]
        for name, x, y, z, yaw in lv.insts_fixed:
            if name not in mesh_names:
                raise LevelError(f"prop: no mesh named {name!r} in game/meshes.h")
            insts.append((f"&mesh_{name}", x, y, z, yaw))
            pts += [(x - 8, y - 1, z - 8), (x + 8, y + 4, z + 8)]
        c, r = bounds_sphere(pts)
        chunks.append((c, r, first, len(insts) - first, 0, 0))
    for key in sorted(by_chunk):
        entries = by_chunk[key]
        tris = [t for m, _ in entries for t in m.tris]
        lod_tris = [t for _, far in entries if far is not None for t in far.tris]
        props = props_by_chunk.get(key, [])
        first = len(insts)
        allpts = []
        for piece in split_pieces(tris):
            sym = f"{p}_m{len(mesh_defs)}"
            mesh_defs.append((sym, piece))
            insts.append((f"&{sym}", 0.0, 0.0, 0.0, 0))
            allpts += [q for t in piece for q in t[0]]
            n_tris += len(piece)
        for name, x, y, z, yaw, _ in props:
            insts.append((f"&{shared_sym[name]}", x, y, z, yaw))
            (cx, cy, cz), r = shared_bounds[name]
            allpts += [(x + cx + dx, y + cy + dy, z + cz + dz)
                       for dx, dy, dz in ((-r, -r, -r), (r, r, r))]
            n_tris += len(lv.shared[name].tris)
        n = len(insts) - first
        lod_first, lod_n = 0, 0
        uses_lod = lv.lod > 0 or any(z[6] > 0 for z in lv.zones)
        far_props = [q for q in props if q[5]]
        if uses_lod and (len(lod_tris) < len(tris) or len(far_props) < len(props)):
            lod_first = len(insts)
            for piece in split_pieces(lod_tris):
                sym = f"{p}_m{len(mesh_defs)}"
                mesh_defs.append((sym, piece))
                insts.append((f"&{sym}", 0.0, 0.0, 0.0, 0))
            for name, x, y, z, yaw, _ in far_props:
                insts.append((f"&{shared_sym[name]}", x, y, z, yaw))
            lod_n = len(insts) - lod_first
        c, r = bounds_sphere(allpts)
        chunks.append((c, r, first, n, lod_first, lod_n))
    lv.stats.update(chunks=len(chunks), pieces=len(mesh_defs), tris=n_tris)

    for sym, piece in mesh_defs:
        verts = {}
        for t in piece:
            for q in t[0]:
                verts.setdefault(q, len(verts))
        vl = list(verts)
        out.append(f"static const vec3_t {sym}_v[] = {{")
        for q in vl:
            out.append(f"    {{{cfloat(q[0])}, {cfloat(q[1])}, {cfloat(q[2])}}},")
        out.append("};")
        out.append(f"static const mesh_tri_t {sym}_t[] = {{")
        for (a, b, c), col in piece:
            out.append(f"    {{{{{verts[a]}, {verts[b]}, {verts[c]}}}, {rgb565(col)}}},")
        out.append("};")
        c, r = bounds_sphere(vl)
        out.append(f"static const mesh_t {sym} = {{{sym}_v, {sym}_t, {len(vl)}, "
                   f"{len(piece)}, {{{cfloat(c[0])}, {cfloat(c[1])}, {cfloat(c[2])}}}, {cfloat(r)}}};")

    out.append(f"static const lvl_inst_t {p}_insts[] = {{")
    for sym, x, y, z, yaw in insts:
        out.append(f"    {{{sym}, {cfloat(x)}, {cfloat(y)}, {cfloat(z)}, {yaw}}},")
    if not insts:
        out.append("    {0}")
    out.append("};")
    out.append(f"static const lvl_chunk_t {p}_chunks[] = {{")
    for c, r, first, n, lf, ln in chunks:
        out.append(f"    {{{cfloat(c[0])}, {cfloat(c[1])}, {cfloat(c[2])}, {cfloat(r)}, "
                   f"{first}, {n}, {lf}, {ln}}},")
    out.append("};")

    out.append(f"static const lvl_spawn_t {p}_spawns[] = {{")
    for name, x, y, z, yaw in lv.spawns:
        out.append(f"    {{{cstr(name)}, {cfloat(x)}, {cfloat(y)}, {cfloat(z)}, {cfloat(yaw)}}},")
    out.append("};")

    def table(name, typ, rows):
        out.append(f"static const {typ} {name}[] = {{")
        out.extend("    " + r + "," for r in rows)
        if not rows:
            out.append("    {0}")
        out.append("};")
    table(f"{p}_areas", 'lvl_area_t',
          [f"{{{cstr(n)}, {s}}}" for n, s in lv.area_rows])
    table(f"{p}_gaps", 'lvl_gap_t',
          ["{%s, %s, %d}" % (cstr(n), ", ".join(cfloat(v) for v in a + b), hid)
           for n, a, b, hid in lv.gaps])
    table(f"{p}_challenges", 'lvl_challenge_t',
          ["{%s, %s, %d, %d, %d, %s, %d, %d, %du, %d, %s, %s, %s}" % (
              cstr(c['name']), cstr(c['intro']), c['kind'], c['area'],
              c['spawn'], c['trick'], c['gap'], c['seg'], c['target'],
              c['time'], *(cfloat(v) for v in c['at'])) for c in lv.ch_rows])
    table(f"{p}_zones", 'lvl_zone_t',
          ["{%s}" % ", ".join(cfloat(v) for v in z) for z in lv.zones])
    table(f"{p}_lifts", 'lvl_lift_t',
          ["{%s, %d}" % (", ".join(cfloat(v) for v in l[:4]), l[4])
           for l in lv.lift_rows])
    table(f"{p}_fly", 'lvl_fly_t',
          ["{%s}" % ", ".join(cfloat(v) for v in f) for f in lv.fly])

    table(f"{p}_signs", 'lvl_sign_t',
          ["{%s, %s, %s, %s}" % (cstr(t), cfloat(x), cfloat(y), cfloat(z))
           for t, x, y, z in lv.signs])
    table(f"{p}_holes", 'lvl_hole_t',
          ["{%s}" % ", ".join(cfloat(v) for v in h) for h in lv.holes])
    out.append(f"const level_t {p.replace('k_', 'k_level_', 1)} = {{")
    out.append(f"    {cstr(lv.name)}, {cfloat(x0)}, {cfloat(z0)}, {cfloat(x1)}, {cfloat(z1)},")
    out.append(f"    {cfloat(lv.fog[0])}, {cfloat(lv.fog[1])}, {cfloat(lv.lod)},")
    out.append(f"    {p}_cols, {len(lv.cols)}, {p}_segs, {len(lv.segs)},")
    out.append(f"    {cfloat(cell)}, {gw}, {gh}, {p}_col_start, {p}_seg_start, {p}_items,")
    out.append(f"    {p}_chunks, {len(chunks)}, {p}_insts,")
    out.append(f"    {p}_spawns, {len(lv.spawns)}, {p}_areas, {len(lv.area_rows)},")
    out.append(f"    {p}_gaps, {len(lv.gaps)}, {p}_challenges, {len(lv.ch_rows)},")
    out.append(f"    {p}_zones, {len(lv.zones)}, {p}_lifts, {len(lv.lift_rows)},")
    out.append(f"    {p}_holes, {len(lv.holes)},")
    out.append(f"    {p}_fly, {len(lv.fly)},")
    out.append(f"    {p}_signs, {len(lv.signs)}}};")


def mesh_names_from_header(root):
    src = read(os.path.join(root, 'game', 'meshes.h'))
    return set(re.findall(r'extern const mesh_t mesh_([a-z0-9_]+);', src))


def convert(paths, root):
    tricks = trick_names(root)
    mesh_names = mesh_names_from_header(root)
    out = ["/* Generated by tools/gen-level.py from " +
           " ".join(os.path.relpath(p, root) for p in paths) +
           ". Do not edit by hand. */",
           '#include "level.h"', '#include "meshes.h"', '#include "tricks.h"', ""]
    levels = []
    for path in paths:
        try:
            lv = Level(parse(read(path)), tricks)
            emit_level(lv, out, mesh_names)
        except LevelError as e:
            raise LevelError(f"{path}: {e}")
        levels.append(lv)
        out.append("")
    return "\n".join(out) + "\n", levels


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    try:
        text, levels = convert(sys.argv[1:], root)
    except LevelError as e:
        sys.stderr.write(f"gen-level: {e}\n")
        sys.exit(1)
    sys.stdout.write(text)
    for lv in levels:
        sys.stderr.write("gen-level: %s: %s\n" % (lv.name, ", ".join(
            f"{k} {v}" for k, v in lv.stats.items())))


if __name__ == '__main__':
    main()
