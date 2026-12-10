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
               at most 64 vertices with its own bounding sphere; colours
               baked (bake(): occlusion, tint, wear), per corner on the
               thin strips along features (Gouraud), else per polygon
  decals       textured quads on surfaces (art: tools/gen-decals.py),
               checked to lie on a solid face, brightness from the
               occlusion there
  game data    spawns, areas, gaps, challenges, zones, lifts, fly path

Collider numbers are rounded to float32 step by step the way C computes
them (centre - half size), so `at=`/`size=` boxes match hand-written C
exactly.
"""
import math
import random
import os
import re
import shlex
import subprocess
import struct
import sys
import zlib
import functools
import hashlib
import importlib.util
import pickle
import time
import traceback

_spec = importlib.util.spec_from_file_location(
    'gen_decals', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gen-decals.py'))
gen_decals = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen_decals)
_spec = importlib.util.spec_from_file_location(
    'gen_textures', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gen-textures.py'))
gen_textures = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen_textures)
TEXINFO = gen_textures.tex_info()  # name -> (index, (w, h), texels/m, base, grime, wall)

MAX_VERTS = 64        # R_MAX_VERTS in game/render/raster.h
GRID_MARGIN = 1.0     # m: covers every query radius (walls, snap, camera)
SEG_MARGIN = 1.0      # m: covers GRIND_SNAP_DIST (0.55)
ARC_SAGITTA = 0.03    # m: max gap between a transition's mesh and its arc
SAG = [ARC_SAGITTA]   # the current item's (its sag= key: a coarser mesh)

# Baked colour (bake()): every polygon of a level mesh gets its colour from
# ambient occlusion, a per-surface tint and wear, worked out at its corners.
# Thin polygons along the features (wall bases, grind edges, a ramp's
# bottom row) keep the corners' colours, which the rasteriser interpolates
# (Gouraud); every other polygon takes their average (one flat colour, the
# cheap path). DETAIL = 0 makes every polygon flat (per-face colour).
DETAIL = float('inf')  # m: polygons at most this thin keep corner colours (all)
AO_BAND = 0.5         # m: walls on the ground get a row of vertices here
AO_STRENGTH = 0.65    # a fully enclosed corner keeps 1 - this of its colour
AO_DIST = (0.3, 0.8)  # m: sample distances along each AO direction
TINT = 0.04           # per-surface random tint: brightness +- this ...
TINT_HUE = 0.01       # ... and each channel +- this
WEAR = 0.6            # full wear: this far toward the worn colour
WEAR_EDGE = 0.12      # m: grind edges wear within this
GRIND_INSET = 0.2     # m: a grindable edge's extra vertex row on the top
PROP_AO_H = 0.6       # m: shared props (trees, bushes, signs) darken below
PROP_AO = 0.35        # this much at their base
SMOOTH_ANGLE = 30     # deg: faces meeting at less than this light smoothly
CONTACT_STEP = 0.5    # m: contact darkening runs are found in steps this long
CONTACT_MIN = 0.6     # m: walls shorter than this (poles, trunks) get none
CONTACT_W = (1.2, 0.6)    # m: their width out from the wall: tall, low walls
CONTACT_H = (0.8, 0.3)    # m: a wall this tall gets the strong (soft) one
DECAL_LIFT = 0.01     # m: decals sit this far off their surface
DECAL_CHECK = 0.03    # m: solid this far behind a decal, open in front

DIRS = {'n': 0, 'e': 1, 's': 2, 'w': 3}
# push_out side bits in park.c: 0 -x (w), 1 +x (e), 2 -z (n), 3 +z (s)
SIDE_BIT = {'w': 1, 'e': 2, 'n': 4, 's': 8}
QUADS = {'ne': 1, 'se': 2, 'sw': 4, 'nw': 8, 'all': 15}

COL_BOX, COL_SLOPE, COL_QP, COL_CORNER, COL_PIPE, COL_LOOP, COL_SWEEP = range(7)
SWEEP_CHANNEL, SWEEP_TUBE, SWEEP_STRIP = range(3)       # lvl_sweep_t.kind
SWEEP_WALL0, SWEEP_WALL1, SWEEP_UNDER = 1, 2, 4         # lvl_sweep_t.flags
SWEEP_KINDS = {'channel': SWEEP_CHANNEL, 'tube': SWEEP_TUBE, 'strip': SWEEP_STRIP}
CHAN_PIECE = 24.0   # m: a channel's meshes in pieces this long
CHAN_ARC = (5, 3, 2)  # segments in a channel's transition arcs: full, middle, far
CHAN_RING_DEG = (4.0, 8.0, 20.0)  # deg: a coarser channel piece keeps a ring
                    # where the path (plan or grade) has turned this much
                    # since the last (chord sag under ~half a pixel at the
                    # nearest each level is drawn: 0.15 m at 31 m, 0.9 at 104)
CHAN_RING_MAX = (8.0, 16.0, 24.0)  # m: ... and at least this often
CHAN_RING_SEC = (0.0, 0.0, 8.0)  # m: ... and where a hill's reach (to its
                    # rim) has changed this much (0: no limit; a hill easing
                    # into a wall in one long twisted quad bakes dark)
CYCLOID_TOP = 75.0  # degrees: a cycloid roll-in's slope at its top
STRIP_RING_DEG = 8.0  # degrees of turn between a strip mesh's rings
STRIP_RING_M = 8.0    # m between them on the straight
STRIP_FAR_DEG = 20.0  # ... far off (a strip's simplified mesh)
STRIP_FAR2_DEG = 40.0  # ... furthest (its last LOD level)
STRIP_LOD_R = 9.0     # m: a strip's LOD levels go as an object this big
                      # (CHAN_LOD_R: in the channel's LOD groups, whose
                      # size is their members' geometric mean, without
                      # moving where its pieces switch)
CHAN_LOD_R = 12.0   # m: a channel piece's LOD levels go as an object this big
                    # (full within ~31 m, its middle version to ~104 m)
CHAN_CUT = 8        # m: the ground is cut round a channel in blocks this size
CHAN_SKIRT = 13.0   # m of ground drawn past a channel's rim (under the tiles;
                    # over the gap a CHAN_CUT block's corner leaves, and the
                    # far mesh's chords on bends)
MAX_CHUNKS = 512    # game.c DRAWN_CHUNKS_MAX: the chunks drawn, a bit each
MAX_GROUPS = 768    # game.c LOD_MAX_GROUPS: each LOD group's state, a byte each
ZONE_ANY_Y = 10000.0  # a zone's `below` by default: any eye height
DEEP_KEY = 1 << 20  # render chunks of a channel's floor pieces: keys from here
SWEEP_STATION = 1.0   # m: a sweep's stations at most this far apart
SWEEP_VC = 2.5        # m: a change of grade is eased over this much each side
SHAPE_CAP0, SHAPE_CAP1, SHAPE_FWD_NEG = 1, 2, 4  # lvl_shape_t.flags
PIPE_SHELL = 1.0     # m: PARK_SHELL in park.c (solid round a pipe's wall)
# Underground pipes (tunnels): lit by their openings, not the sun.
UNDER_PIECE = 12.0           # m: a tunnel is cut into render chunks this long
UNDER_AMB = 0.1              # light with no opening near (of full daylight)
UNDER_MOUTH = (1.0, 0.22, 6.0)  # a mouth's light: by day, by night, falloff (m)
UNDER_GRATE = (0.6, 0.12, 3.5)  # a grate's in the roof
UNDER_MAX = 1.1              # the most light a tunnel surface takes
VECS = {'n': (0.0, 0.0, -1.0), 'e': (1.0, 0.0, 0.0), 's': (0.0, 0.0, 1.0),
        'w': (-1.0, 0.0, 0.0)}
CH_KINDS = {'score': 0, 'trick': 1, 'grind': 2, 'combo': 3, 'gap': 4, 'reach': 5,
            'carve': 6}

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


class TexCol(tuple):
    """A material colour that knows its texture (tools/gen-textures.py
    name, or None): polygons made with it are textured (Mesh.poly).
    Compares, hashes and prints as the plain colour."""
    def __new__(cls, col, tex):
        o = super().__new__(cls, col)
        o.tex = tex
        return o

    def __getnewargs__(self):  # (pickled: the bake's workers and cache)
        return (tuple(self), self.tex)


# Textures by material: (top, sides). A collider type gets its texture
# through its default material (box concrete, stairs granite, qp ramp,
# corner parkconcrete, rail yellow, bench wood, building bldg1, ...); an
# item's tex= / sidetex= override them. None: flat.
MAT_TEX = {
    'asphalt': ('asphalt', 'asphalt'),
    'road': ('asphalt', 'asphalt'),
    'lane': ('lane', 'lane'),
    'sidewalk': ('sidewalk', 'concrete'),
    'paving': ('pavers', 'pavers'),
    'paving2': ('pavers', 'pavers'),
    'granite': ('granite', 'granite'),
    'slate': ('slate', 'slate'),
    'darkgranite': ('granite', 'granite'),
    'concrete': ('concrete', 'concrete'),
    'parkconcrete': ('parkconcrete', 'parkconcrete'),
    'brick': ('brick', 'brick'),
    'wood': ('wood', 'wood'),
    'metal': ('metal', 'metal'),
    'yellow': ('paint_yellow', 'paint_yellow'),
    'red': ('paint_red', 'paint_red'),
    'blue': ('paint_blue', 'paint_blue'),
    'ramp': ('ramp', 'parkconcrete'),
    'grass': ('grass', 'earth'),
    'planter': ('grass', 'granite'),
    'water': (None, None),
    'bldg1': ('roof', 'plaster'),
    'bldg2': ('roof', 'panels'),
    'bldg3': ('roof', 'bldgbrick'),
    'bldg4': ('roof', 'stucco'),
    'glass': ('glass', 'glass'),
    'trunk': ('bark', 'bark'),
    'leaves': ('leaves', 'leaves'),
    'lamp': ('metal', 'metal'),
    'light': (None, None),
    'scaffold': ('wood', 'wood'),
    'marker': (None, None),
    'bush': ('leaves', 'leaves'),
    'hedge': ('leaves', 'leaves'),
    'earth': ('grass', 'earth'),
}
assert set(MAT_TEX) == set(MATS)
assert all(t is None or t in TEXINFO for ts in MAT_TEX.values() for t in ts)
MATS = {k: (TexCol(v[0], MAT_TEX[k][0]), TexCol(v[1], MAT_TEX[k][1]))
        for k, v in MATS.items()}
# Grime variants (tools/gen-textures.py NAME_grime) replace a texture on
# surfaces this occluded (corners, under ledges, wall bases) or worn, and
# on GRIME_SHARE of the rest (by a hash of the surface), for variety.
GRIME_OCC = 0.3
GRIME_SHARE = 0.25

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

def poly_normal(pts):
    """Newell's normal (not unit) of a planar polygon."""
    n = [0.0, 0.0, 0.0]
    for k in range(len(pts)):
        a, b = pts[k], pts[(k + 1) % len(pts)]
        n[0] += (a[1] - b[1]) * (a[2] + b[2])
        n[1] += (a[2] - b[2]) * (a[0] + b[0])
        n[2] += (a[0] - b[0]) * (a[1] + b[1])
    return n


def tri_area2(a, b, c):
    e1 = [b[i] - a[i] for i in range(3)]
    e2 = [c[i] - a[i] for i in range(3)]
    n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
         e1[0] * e2[1] - e1[1] * e2[0])
    return n


class Mesh:
    """Convex polygons with flat colours, outward winding (CCW seen from
    the normal side), as tools/gen-meshes.py. `tris` fans them into
    triangles: ((p0, p1, p2), color, corner colours (c0, c1, c2) once
    bake() has given the corners their own colours else None, texture
    name or None)."""

    def __init__(self):
        # [points, color, corner colours or None, texture, sun]: sun is
        # how much of the sun reaches it (1 lit, 0 in shadow: shadow_split)
        self.polys = []

    def poly(self, pts, normal, color):
        pts = [tuple(p) for p in pts]
        n = poly_normal(pts)
        d = sum(n[i] * normal[i] for i in range(3))
        if abs(d) < 1e-9:
            return  # degenerate: skip
        if d < 0:
            pts = pts[:1] + pts[1:][::-1]
        self.polys.append([pts, color, None, getattr(color, 'tex', None), 1.0])

    def tri(self, a, b, c, normal, color):
        self.poly((a, b, c), normal, color)

    def quad(self, a, b, c, d, normal, color):
        self.poly((a, b, c, d), normal, color)

    @property
    def tris(self):
        """... and, once night_mesh has run (self.night: per polygon its
        night colour and corner colours or None), a fifth element: the
        triangle's (night colour, night corner colours or None)."""
        out = []
        night = getattr(self, 'night', None)
        if night is not None and len(night) != len(self.polys):
            raise LevelError("internal: night colours out of step")
        for k, (pts, col, cc, tex, _) in enumerate(self.polys):
            for i in range(1, len(pts) - 1):
                a, b, c = pts[0], pts[i], pts[i + 1]
                if not any(abs(v) > 1e-12 for v in tri_area2(a, b, c)):
                    continue
                t = ((a, b, c), col,
                     None if cc is None else (cc[0], cc[i], cc[i + 1]), tex)
                if night is not None:
                    nc, ncc = night[k]
                    t += ((nc, None if ncc is None else (ncc[0], ncc[i], ncc[i + 1])),)
                out.append(t)
        return out

    def split(self, p0, n, which=None, pick=None):
        """Cut every polygon the plane (point p0, normal n) crosses in two,
        so the mesh gets a row of vertices along it. A crossing point is
        computed from the edge's ends in a fixed order, so neighbours
        sharing the edge get the same point (no T-junctions). which(normal)
        (or pick(points, texture)) picks the polygons to cut; the others
        only get the crossing points added to their edges, for their
        neighbours' sake."""
        def cross(a, b, da, db):
            (a, da), (b, db) = sorted(((a, da), (b, db)))
            t = da / (da - db)
            return tuple(a[j] + (b[j] - a[j]) * t for j in range(3))
        # With pick: the others only get the points that the picked ones'
        # edges get (those are the edges they share).
        shared = None
        if pick is not None:
            shared = set()
            for pts, _, _, tex, _ in self.polys:
                if not pick(pts, tex):
                    continue
                d = [sum((q[i] - p0[i]) * n[i] for i in range(3)) for q in pts]
                for i in range(len(pts)):
                    k = (i + 1) % len(pts)
                    if (d[i] > 0 > d[k]) or (d[i] < 0 < d[k]):
                        shared.add(cross(pts[i], pts[k], d[i], d[k]))
        out = []
        for pts, col, cc, tex, sun in self.polys:
            d = [sum((q[i] - p0[i]) * n[i] for i in range(3)) for q in pts]
            if all(x >= -1e-6 for x in d) or all(x <= 1e-6 for x in d):
                out.append([pts, col, cc, tex, sun])
                continue
            if (which is not None and not which(unit(poly_normal(pts)))) or \
                    (pick is not None and not pick(pts, tex)):
                q = []
                for i in range(len(pts)):
                    k = (i + 1) % len(pts)
                    a, b, da, db = pts[i], pts[k], d[i], d[k]
                    q.append(a)
                    if (da > 0 > db) or (da < 0 < db):
                        x = cross(a, b, da, db)
                        if shared is None or x in shared:
                            q.append(x)
                out.append([q, col, cc, tex, sun])
                continue
            pos, neg = [], []
            for i in range(len(pts)):
                k = (i + 1) % len(pts)
                a, b, da, db = pts[i], pts[k], d[i], d[k]
                if da >= 0:
                    pos.append(a)
                if da <= 0:
                    neg.append(a)
                if (da > 0 > db) or (da < 0 < db):
                    x = cross(a, b, da, db)
                    pos.append(x)
                    neg.append(x)
            for q in (pos, neg):
                if len(q) >= 3:
                    out.append([q, col, None, tex, sun])
        self.polys = out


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
        """(top, sides) colours of the item's material, textured as the
        material says unless tex= (top) / sidetex= (sides) name another
        texture (`none`: flat)."""
        name = self.get('mat', default)
        if name not in MATS:
            raise LevelError(f"line {self.line}: unknown material {name!r}")
        out = list(MATS[name])
        for i, key in enumerate(('tex', 'sidetex')):
            t = self.get(key, None)
            if t is None:
                continue
            if t == 'none':
                out[i] = TexCol(out[i], None)
            elif t in TEXINFO:
                out[i] = TexCol(out[i], t)
            else:
                raise LevelError(f"line {self.line}: unknown texture {t!r}")
        return tuple(out)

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


@functools.lru_cache(maxsize=None)
@functools.lru_cache(maxsize=None)
def sun(root):
    """The sun from game/tuning.h: unit vector toward the light, ambient
    share, ambient tint and direct light colour (per channel)."""
    src = read(os.path.join(root, 'game', 'tuning.h'))
    v = {k: float(re.search(r'#define %s (-?[0-9.]+)f' % k, src).group(1))
         for k in ('SUN_DIR_X', 'SUN_DIR_Y', 'SUN_DIR_Z', 'SUN_AMBIENT',
                   'SUN_AMB_R', 'SUN_AMB_G', 'SUN_AMB_B',
                   'SUN_LIGHT_R', 'SUN_LIGHT_G', 'SUN_LIGHT_B')}
    d = unit((-v['SUN_DIR_X'], -v['SUN_DIR_Y'], -v['SUN_DIR_Z']))
    return (d, v['SUN_AMBIENT'], (v['SUN_AMB_R'], v['SUN_AMB_G'], v['SUN_AMB_B']),
            (v['SUN_LIGHT_R'], v['SUN_LIGHT_G'], v['SUN_LIGHT_B']))


def night(root):
    """The night from game/tuning.h: ambient (share, tint), the moon
    (toward it, strength, colour), the lamps (colour, strength, height,
    range) and a lamp head's colour."""
    src = read(os.path.join(root, 'game', 'tuning.h'))
    names = ('NIGHT_AMBIENT', 'NIGHT_AMB_R', 'NIGHT_AMB_G', 'NIGHT_AMB_B',
             'NIGHT_MOON_K', 'NIGHT_MOON_R', 'NIGHT_MOON_G', 'NIGHT_MOON_B',
             'NIGHT_MOON_DIR_X', 'NIGHT_MOON_DIR_Y', 'NIGHT_MOON_DIR_Z',
             'LAMP_R', 'LAMP_G', 'LAMP_B', 'LAMP_K', 'LAMP_H', 'LAMP_RANGE')
    v = {k: float(re.search(r'#define %s (-?[0-9.]+)f' % k, src).group(1)) for k in names}
    head = tuple(int(x) for x in re.search(
        r'#define LAMP_HEAD_RGB (\d+), (\d+), (\d+)', src).groups())
    return dict(
        amb=v['NIGHT_AMBIENT'], amb_rgb=(v['NIGHT_AMB_R'], v['NIGHT_AMB_G'], v['NIGHT_AMB_B']),
        moon=unit((-v['NIGHT_MOON_DIR_X'], -v['NIGHT_MOON_DIR_Y'], -v['NIGHT_MOON_DIR_Z'])),
        moon_k=v['NIGHT_MOON_K'], moon_rgb=(v['NIGHT_MOON_R'], v['NIGHT_MOON_G'], v['NIGHT_MOON_B']),
        lamp_rgb=(v['LAMP_R'], v['LAMP_G'], v['LAMP_B']), lamp_k=v['LAMP_K'],
        lamp_h=v['LAMP_H'], lamp_range=v['LAMP_RANGE'], head=head)


def root_dir():
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


# ----------------------------------------------- the bake: parallel, cached
#
# The bake's dear stages run in worker processes (pmap: fork, BAKE_JOBS of
# them, default every CPU; serial where there's no fork) and keep their
# results in a cache on disk (BAKE_CACHE, default build/bake-cache; off:
# BAKE_CACHE=off), each under a hash of exactly what it reads: the
# converter itself and what it includes (CONVERTER_FILES), and the inputs
# near the piece of work (a chunk's meshes and the casters, colliders,
# segments and lamps round them; a PVS cell's eyes and the tunnels). So
# an edit to one area re-bakes that area and what's round it; an edit to
# the converter re-bakes everything. The output is the same byte for byte
# whatever is cached and however many workers: make check-bake bakes
# again without the cache and compares (make all runs it).
# BAKE_PREVIEW=1: a quick look, never committed (make area): no shadows,
# occlusion, skylines or visibility (every chunk visible), lamps unblocked.
CONVERTER_FILES = ('tools/gen-level.py', 'tools/gen-decals.py', 'tools/gen-textures.py',
                   'tools/pvs.c', 'game/tuning.h', 'game/tricks.h', 'game/meshes.h')
BAKE_PREVIEW = os.environ.get('BAKE_PREVIEW', '') not in ('', '0')
BAKE_STATS = {}   # cache kind -> [hits, misses]
BAKE_TIMES = []   # (stage, seconds), for BAKE_TIMES=1 / make profile


def bake_jobs():
    v = os.environ.get('BAKE_JOBS', '')
    n = int(v) if v.strip() else (os.cpu_count() or 1)
    return max(1, n) if hasattr(os, 'fork') else 1


PMAP_MIN = 16  # fewer items than this: worked out here, not in workers


def pmap(fn, items, jobs=None, isolate=False):
    """[fn(x) for x in items], in forked workers, each taking the next
    item as it's free (a queue: item numbers in a pipe). fn and items
    need no pickling (the workers are forks); the results come back
    pickled. An exception in a worker is raised here (a LevelError as
    itself). isolate: in a fork even with one worker (fn may change
    what it reads; needs fork)."""
    items = list(items)
    jobs = max(1, min(jobs or bake_jobs(), len(items)))
    if not items:
        return []
    if len(items) < PMAP_MIN and not isolate:
        jobs = 1  # (a few: not worth the forks; the converter's tests are many small bakes)
    if jobs <= 1 and not (isolate and hasattr(os, 'fork')):
        return [fn(x) for x in items]
    sys.stdout.flush()
    sys.stderr.flush()
    # the queue: 4-byte item numbers, all written before the workers start
    # (a pipe holds 64 KiB: 16384 items; more go in rounds)
    if len(items) > 16000:
        out = []
        for i in range(0, len(items), 16000):
            out += pmap(fn, items[i:i + 16000], jobs)
        return out
    qr, qw = os.pipe()
    os.write(qw, b''.join(struct.pack('<I', i) for i in range(len(items))))
    os.close(qw)
    procs = []
    for w in range(jobs):
        rfd, wfd = os.pipe()
        pid = os.fork()
        if pid == 0:  # the worker
            code = 0
            try:
                os.close(rfd)
                res = []
                try:
                    while True:
                        b = os.read(qr, 4)  # (a pipe read this small is atomic)
                        if len(b) < 4:
                            break
                        i = struct.unpack('<I', b)[0]
                        res.append((i, fn(items[i])))
                    data = ('ok', res)
                except LevelError as e:
                    data = ('level', str(e))
                except BaseException:
                    data = ('error', traceback.format_exc())
                try:
                    raw = pickle.dumps(data, protocol=pickle.HIGHEST_PROTOCOL)
                except BaseException:
                    raw = pickle.dumps(('error', traceback.format_exc()))
                with os.fdopen(wfd, 'wb') as f:
                    f.write(raw)
            except BaseException:
                code = 1
            finally:
                os._exit(code)
        os.close(wfd)
        procs.append((pid, rfd))
    os.close(qr)
    out = [None] * len(items)
    failed = None
    for pid, rfd in procs:
        with os.fdopen(rfd, 'rb') as f:
            raw = f.read()
        _, status = os.waitpid(pid, 0)
        if failed is not None:
            continue
        if not raw or status != 0:
            failed = RuntimeError(f"bake worker {pid} died (status {status})")
            continue
        kind, res = pickle.loads(raw)
        if kind == 'level':
            failed = LevelError(res)
        elif kind == 'error':
            failed = RuntimeError("in a bake worker:\n" + res)
        else:
            for i, v in res:
                out[i] = v
    if failed is not None:
        raise failed
    return out


CANON_FROZEN = ('Sweep',)  # classes whose objects are hashed once each (_CANON_MEMO)
_CANON_MEMO = {}            # id -> (the object, kept alive so the id isn't reused; hash)


def _canon(x, out, seen):
    """Appends a canonical text of x to out: plain data (numbers exact,
    dicts and sets in sorted order) and objects (their class and every
    attribute not starting with '_', which are caches). Raises on what it
    can't describe, so nothing is hashed by accident as its address.
    CANON: an item's `line` (dict key or attribute) is left out, so an
    edit higher up the file doesn't re-bake everything below it: no
    cached stage may read it (it's only in error messages, never cached)."""
    t = type(x)
    if x is None or t is bool or t is int or t is float or t is str:
        out.append(repr(x))
    elif t is tuple or t is list:
        if all(type(v) is float or type(v) is int for v in x):
            out.append(repr(x))  # (fast: points, colours)
            return
        out.append('(' if t is tuple else '[')
        for v in x:
            _canon(v, out, seen)
            out.append(',')
        out.append(')' if t is tuple else ']')
    elif t is dict:
        out.append('{')
        for k in sorted(x, key=repr):
            if k == 'line':
                continue  # (an item's line: only for messages, CANON)
            _canon(k, out, seen)
            out.append(':')
            _canon(x[k], out, seen)
            out.append(',')
        out.append('}')
    elif t is set or t is frozenset:
        parts = []
        for v in x:
            o = []
            _canon(v, o, seen)
            parts.append(''.join(o))
        out.append('set(' + ','.join(sorted(parts)) + ')')
    elif t is bytes or t is bytearray:
        out.append('b' + bytes(x).hex())
    elif t.__name__ in CANON_FROZEN:
        # (big, and never changed once built: its own hash, worked out once)
        got = _CANON_MEMO.get(id(x))
        if got is None or got[0] is not x:
            sub, sub_seen = [], {}
            _canon(vars(x) and {k: v for k, v in vars(x).items()
                                if not k.startswith('_') and k != 'line'}, sub, sub_seen)
            got = _CANON_MEMO[id(x)] = (x, hashlib.sha256(''.join(sub).encode()).hexdigest())
        out.append(f'{t.__name__}#{got[1]}')
    elif isinstance(x, (tuple, list)) or hasattr(x, '__dict__') and not callable(x):
        # an object (a TexCol: a tuple with its texture; a Mesh, a Sweep):
        # each once per hash (then by its number in this hash)
        if id(x) in seen:
            out.append(f'@{seen[id(x)]}')
            return
        seen[id(x)] = len(seen)
        out.append(t.__name__ + '<')
        if isinstance(x, (tuple, list)):
            _canon(t.__base__(x) if t.__base__ in (tuple, list) else list(x), out, seen)
        _canon({k: v for k, v in vars(x).items() if not k.startswith('_') and k != 'line'},
               out, seen)
        out.append('>')
    else:
        raise TypeError(f"bake cache: can't hash a {t.__name__}")


def canon(*parts):
    out, seen = [], {}
    for p in parts:
        _canon(p, out, seen)
        out.append('|')
    return ''.join(out)


@functools.lru_cache(maxsize=None)
def converter_digest():
    """What every cached result depends on: the converter, what it reads
    besides the levels, and the Python running it."""
    h = hashlib.sha256()
    h.update(sys.version.encode())
    for name in CONVERTER_FILES:
        h.update(name.encode())
        with open(os.path.join(root_dir(), name), 'rb') as f:
            h.update(f.read())
    h.update(b'preview' if BAKE_PREVIEW else b'full')
    return h.hexdigest()


def cache_dir():
    d = os.environ.get('BAKE_CACHE', '')
    if d.lower() in ('off', '0', 'no', 'none'):
        return None
    return d or os.path.join(root_dir(), 'build', 'bake-cache')


def cache_key(kind, text):
    h = hashlib.sha256(converter_digest().encode())
    h.update(kind.encode())
    h.update(text.encode())
    return h.hexdigest()


def cache_get(kind, key):
    """The value cached under key, or None (counted as a miss)."""
    st = BAKE_STATS.setdefault(kind, [0, 0])
    d = cache_dir()
    if d is not None:
        try:
            with open(os.path.join(d, kind, key[:2], key), 'rb') as f:
                v = pickle.load(f)
            st[0] += 1
            return v
        except Exception:  # (unreadable: a miss, made again)
            pass
    st[1] += 1
    return None


def cache_put(kind, key, value):
    d = cache_dir()
    if d is None:
        return
    sub = os.path.join(d, kind, key[:2])
    os.makedirs(sub, exist_ok=True)
    tmp = os.path.join(sub, f".{key}.{os.getpid()}.tmp")
    with open(tmp, 'wb') as f:
        pickle.dump(value, f, protocol=pickle.HIGHEST_PROTOCOL)
    os.replace(tmp, os.path.join(sub, key))  # (atomic: parallel makes)


def verify_hits(kind, keys, out, hits, fresh):
    """BAKE_VERIFY=F: works out again (isolated, so nothing changes here)
    a random share F of the cache's hits and fails if any differs: a key
    that misses an input. fresh(i) is item i's value from scratch."""
    try:
        share = float(os.environ.get('BAKE_VERIFY', '') or 0.0)
    except ValueError:
        share = 0.0
    only = os.environ.get('BAKE_VERIFY_KINDS', '')
    if share <= 0.0 or not hits or not hasattr(os, 'fork') or (only and kind not in only.split(',')):
        return
    rnd = random.Random(os.urandom(8))
    pick = [i for i in hits if rnd.random() < share] or [rnd.choice(hits)]
    st = BAKE_STATS.setdefault(kind + ' verified', [0, 0])
    for i, v in zip(pick, pmap(fresh, pick, isolate=True)):
        st[0] += 1
        if v != out[i]:
            st[1] += 1
            if os.environ.get('BAKE_VERIFY_DUMP'):
                with open(os.environ['BAKE_VERIFY_DUMP'], 'wb') as f:
                    pickle.dump((out[i], v), f)
            raise LevelError(
                f"bake cache: a cached {kind} result differs from a fresh bake (key "
                f"{keys[i][:12]}): its key misses an input it reads. Fix the key in "
                f"tools/gen-level.py; meanwhile bake with BAKE_CACHE=off")


def cached_map(kind, fn, items, keys):
    """[fn(x) for x in items], each from the cache under its key (keys[i]:
    the canonical text of all fn reads for items[i]) or worked out in
    parallel and cached."""
    keys = [cache_key(kind, k) for k in keys]
    out = [cache_get(kind, k) for k in keys]
    todo = [i for i, v in enumerate(out) if v is None]
    verify_hits(kind, keys, out, [i for i, v in enumerate(out) if v is not None],
                lambda i: fn(items[i]))
    for i, v in zip(todo, pmap(lambda i: fn(items[i]), todo)):
        out[i] = v
        cache_put(kind, keys[i], v)
    return out


def cached_split_map(kind, parts, run, join, items, keys):
    """cached_map, for items whose work is uneven: parts(item) is a list
    of pieces of its work, run(item, piece) does one (all of every
    missing item's pieces share the workers), join(item, results)
    makes the item's value."""
    keys = [cache_key(kind, k) for k in keys]
    out = [cache_get(kind, k) for k in keys]
    todo = [i for i, v in enumerate(out) if v is None]
    verify_hits(kind, keys, out, [i for i, v in enumerate(out) if v is not None],
                lambda i: join(items[i], [run(items[i], pc) for pc in parts(items[i])]))
    tasks = [(i, pc) for i in todo for pc in parts(items[i])]
    res = pmap(lambda t: run(items[t[0]], t[1]), tasks)
    got = {}
    for (i, _), r in zip(tasks, res):
        got.setdefault(i, []).append(r)
    for i in todo:
        out[i] = join(items[i], got.get(i, []))
        cache_put(kind, keys[i], out[i])
    return out


class stage_timer:
    """with stage_timer('name'): ... adds (name, seconds) to BAKE_TIMES."""
    def __init__(self, name):
        self.name = name

    def __enter__(self):
        self.t = time.perf_counter()

    def __exit__(self, *exc):
        BAKE_TIMES.append((self.name, time.perf_counter() - self.t))


def light_factor(l, vis):
    """Per-channel light on a surface whose normal makes n.L = l with the
    sun, `vis` of the sun reaching it (0 in shadow)."""
    _, amb, ac, lc = sun(root_dir())
    direct = (1.0 - amb) * max(0.0, l) * vis
    return tuple(amb * ac[i] + direct * lc[i] for i in range(3))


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
        self.big_floors = []  # (x0, z0, x1, z1, tile): plain ground in big tiles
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
        self.prop_group = {}  # props index -> its item's line (its casters' group)
        self.signs = []       # (label, x, y, z): sign labels
        self.decals = []      # dicts (k_decal), checked and baked in emit
        self.shafts = []      # (line, top, bottom, half width)
        self.lamps = []       # (x, y, z, range, aim): street lamps' lights (night light)
        self.pits = []        # dicts (k_pit): tunnel mouths are cut in their walls
        self.pipes = []       # dicts (k_pipe)
        self.sweeps = []      # dicts (k_sweep, its legs: k_leg), built by finish_sweeps
        self.channels = []    # channel Sweeps (their insides: no ground)
        self.tunnels = []     # dicts: tube sweeps under the ground (as pipes)
        self.glows = []       # (x, y, z, day, night, range): light underground
        self.mouths = []      # (E, D, r, pit, pipe, t): tunnel mouths (join_mouths)
        self.slopes = []      # (rect, height(x, z)): drawn slopes (bury_pits)
        self.graffiti = []    # (line, texture, at, face): cut in in emit
        self.casters = []     # (points, opacity, kind, item line): convex shadow casters
        self.skylines = []    # (x, y, z, near): panoramas (k_skyline)
        self.backdrop = None  # k_backdrop's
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
        if mesh.polys:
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

    def near_index(self):
        """Colliders and segments by 4 m cell (with a 1 m margin), for the
        bake's lookups."""
        self._cn, self._sn = {}, {}
        for c in self.cols:
            for j in range(int(math.floor((c['z0'] - 1.5) / 4)), int(math.floor((c['z1'] + 1.5) / 4)) + 1):
                for i in range(int(math.floor((c['x0'] - 1.5) / 4)), int(math.floor((c['x1'] + 1.5) / 4)) + 1):
                    self._cn.setdefault((i, j), []).append(c)
        for sg in self.segs:
            a, b = sg[0], sg[1]
            for j in range(int(math.floor((min(a[2], b[2]) - 1) / 4)), int(math.floor((max(a[2], b[2]) + 1) / 4)) + 1):
                for i in range(int(math.floor((min(a[0], b[0]) - 1) / 4)), int(math.floor((max(a[0], b[0]) + 1) / 4)) + 1):
                    self._sn.setdefault((i, j), []).append(sg)

    def cols_near(self, p):
        return self._cn.get((int(math.floor(p[0] / 4)), int(math.floor(p[2] / 4))), ())

    def segs_near(self, p):
        return self._sn.get((int(math.floor(p[0] / 4)), int(math.floor(p[2] / 4))), ())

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

    def grind_rows(self, it, m, x0, z0, x1, z1):
        """A row of vertices GRIND_INSET in from each grindable edge on the
        top, so the edge's wear (bake) stays a strip along it instead of
        spreading over the whole top."""
        g = it.kv.get('grind', '')
        if g == 'all':
            g = 'nesw'
        for ch in g:
            if ch in 'we' and x1 - x0 > 2 * GRIND_INSET:
                x = x0 + GRIND_INSET if ch == 'w' else x1 - GRIND_INSET
                m.split((x, 0, 0), (1, 0, 0))
            elif ch in 'ns' and z1 - z0 > 2 * GRIND_INSET:
                z = z0 + GRIND_INSET if ch == 'n' else z1 - GRIND_INSET
                m.split((0, 0, z), (0, 0, 1))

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
            n_meshes = len(self.meshes)
            fn(it)
            it.check_unused()
            self.add_casters(it, [m for m, _ in self.meshes[n_meshes:]])
        if not self.spawns:
            raise LevelError("a level needs at least one spawn")
        self.finish_sweeps()
        self.check_over_pits()
        self.join_mouths()
        self.bury_pits()
        self.open_slope_seams()
        # Segment order: rails, then edges, then copings (file order within).
        self.segs.sort(key=lambda s: s[3])
        for i, s in enumerate(self.segs):
            if s[4]:
                self.rails[s[4]] = i
        self.resolve_game()

    # Items whose meshes are height fields over their footprint: every
    # upward face of the mesh, down to the bottom of the mesh, is solid.
    PRISM_KINDS = ('box', 'building', 'slope', 'qp', 'corner', 'stairs')

    def add_casters(self, it, meshes):
        """Shadow casters (convex point sets, shadow_split) for an item's
        drawn meshes: the solid under each upward face of a height-field
        item, explicit boxes and hulls for the rest."""
        def box(x0, x1, y0, y1, z0, z1, opacity=1.0):
            self.casters.append(([(x, y, z) for x in (x0, x1) for y in (y0, y1)
                                  for z in (z0, z1)], opacity, k, it.line))
        k = it.kind
        if k not in SHADOW_KINDS:
            return
        if k in ('box', 'building', 'slope', 'stairs'):
            # convex, or near enough (stairs, ramps: their hull)
            for m in meshes:
                self.casters.append(([q for poly in m.polys for q in poly[0]], 1.0, k, it.line))
        elif k in ('corner', 'qp', 'loft'):
            # concave: the solid under each upward face of its far version
            # (fewer, bigger faces), so a transition doesn't shade itself
            # (its hull would) and a bowl shades its own floor
            for m, far in self.meshes[-len(meshes):]:
                m = far if far is not None else m
                bottom = min(q[1] for poly in m.polys for q in poly[0])
                for poly in m.polys:
                    pts = poly[0]
                    if unit(poly_normal(pts))[1] <= 0.1 or max(q[1] for q in pts) <= bottom + 1e-3:
                        continue
                    self.casters.append((list(pts) + [(q[0], bottom, q[2]) for q in pts], 1.0, k, it.line))
        elif k in self.PRISM_KINDS or k == 'bench':
            for m in meshes:
                ys = [q[1] for poly in m.polys for q in poly[0]]
                bottom = min(ys)
                if k == 'bench':
                    bottom = max(ys) - 0.08  # the seat; the legs are thin
                for poly in m.polys:
                    pts = poly[0]
                    n = unit(poly_normal(pts))
                    if n[1] <= 0.1 or max(q[1] for q in pts) <= bottom + 1e-3:
                        continue
                    self.casters.append((list(pts) + [(q[0], bottom, q[2]) for q in pts], 1.0, k, it.line))
        elif k == 'lamp':
            x, z = it.nums('at', 2)
            b, top = lamp_dims(it)
            box(x - 0.07, x + 0.07, b, top, z - 0.07, z + 0.07)
            hh = 0.2 if not it.has('h') else 0.25
            box(x - 0.25, x + 0.25, top, top + hh, z - 0.25, z + 0.25)
        elif k == 'rail':
            for m in meshes:
                bar = [q for poly in m.polys[:6] for q in poly[0]]
                self.casters.append((bar, 1.0, k, it.line))
                for i in range(6, len(m.polys), 4):  # posts: 4 sides each
                    self.casters.append(([q for poly in m.polys[i:i + 4] for q in poly[0]], 1.0, k, it.line))
        elif k in ('tree', 'bush', 'sign'):
            name, x, y, z, yaw, _ = self.props[-1]
            m = self.shared[name]
            th = yaw * math.pi / 2
            c, sn = math.cos(th), math.sin(th)
            groups = {}
            for poly in m.polys:
                groups.setdefault(tuple(poly[1]), []).extend(poly[0])
            self.prop_group[len(self.props) - 1] = it.line
            for col, pts in groups.items():
                opacity = 0.75 if col in (MATS['leaves'][0], MATS['leaves'][1]) else \
                    0.85 if col in (MATS['bush'][0], MATS['bush'][1]) else 1.0
                self.casters.append(([(x + q[0] * c + q[2] * sn, y + q[1],
                                       z - q[0] * sn + q[2] * c) for q in pts], opacity, k, it.line))
        elif k == 'pit':
            x0, z0, x1, z1 = it.rect()
            fl, w = it.num('floor'), 3.0
            box(x0 - w, x1 + w, fl, 0.0, z0 - w, z0)
            box(x0 - w, x1 + w, fl, 0.0, z1, z1 + w)
            box(x0 - w, x0, fl, 0.0, z0, z1)
            box(x1, x1 + w, fl, 0.0, z0, z1)

    def open_ground(self, x, z):
        """No ground at (x, z): a pit, or within a channel's rim."""
        if any(x0 < x < x1 and z0 < z < z1 for x0, z0, x1, z1 in self.holes):
            return True
        return any(S.hole(x, z) for S in self.channels)

    def check_over_pits(self):
        """Nothing solid may stand on the ground where there is none: a
        box from the ground up (a prop's trunk or pole, a box) over a pit."""
        for c in self.cols:
            if c['kind'] != COL_BOX or abs(c['y0']) > 0.01:
                continue
            cx, cz = (c['x0'] + c['x1']) / 2, (c['z0'] + c['z1']) / 2
            for x0, z0, x1, z1 in self.holes:
                if x0 < cx < x1 and z0 < cz < z1:
                    raise LevelError(f"something solid stands at {cx:g},{cz:g}, over a pit "
                                     f"({x0:g},{z0:g},{x1:g},{z1:g}): move it")
            if any(S.hole(cx, cz) for S in self.channels):
                raise LevelError(f"something solid stands at {cx:g},{cz:g}, over a channel: move it")

    def bury_pits(self):
        """Drops a pit's faces hidden in what lines it: under a drawn slope
        (a ramp down into a trench hides its floor and the sides'
        bottoms) or behind a transition's surface (quarter pipes, lofted
        ramps and bowl corners round its sides): never seen, only drawn.
        A face goes when points spread over it, just in front of it, are
        all inside; faces partly covered stay whole (cutting them would
        leave T-junctions against what covers them)."""
        for pit in self.pits:
            px0, pz0, px1, pz1 = pit['rect']
            slopes = [(r, h) for r, h in self.slopes
                      if r[0] >= px0 - 0.01 and r[1] >= pz0 - 0.01 and
                      r[2] <= px1 + 0.01 and r[3] <= pz1 + 0.01]
            banks = [c for c in self.cols if c['kind'] in (COL_QP, COL_CORNER) and
                     c['x0'] < px1 and c['x1'] > px0 and c['z0'] < pz1 and c['z1'] > pz0]
            if not slopes and not banks:
                continue

            def covered(q):
                for (x0, z0, x1, z1), h in slopes:
                    if x0 - 0.01 <= q[0] <= x1 + 0.01 and z0 - 0.01 <= q[2] <= z1 + 0.01 and \
                            q[1] <= h(min(max(q[0], x0), x1), min(max(q[2], z0), z1)) + 0.01:
                        return True
                for c in banks:
                    if col_solid(c, *q):
                        return True
                    # under a quarter pipe's base (on a slope: nothing's
                    # drawn below its surface)
                    if c['kind'] == COL_QP and c['x0'] <= q[0] <= c['x1'] and \
                            c['z0'] <= q[2] <= c['z1'] and q[1] < qp_frame(c, q[0], q[2])[2]:
                        return True
                return False

            def buried(pts):
                n = unit(poly_normal(pts))
                c = tuple(sum(q[i] for q in pts) / len(pts) for i in range(3))
                probe = [c] + [tuple(q[i] + (c[i] - q[i]) * f for i in range(3))
                               for q in pts for f in (0.02, 0.5)]
                probe += [tuple((pts[k][i] + pts[(k + 1) % len(pts)][i]) / 2 * 0.98 + c[i] * 0.02
                                for i in range(3)) for k in range(len(pts))]
                return all(covered(tuple(q[i] + n[i] * 0.01 for i in range(3))) for q in probe)
            m = pit['mesh']
            m.polys = [poly for poly in m.polys if not buried(poly[0])]

    def join_mouths(self):
        """Tunnel mouths: an open end of a pipe on the plane of a pit's
        side, its axis square to it, the pipe running away from the pit.
        The pit's side gets a window there (its skirt cut away) and a
        headwall round the opening; a pit with walls=1 gets solid sides
        (boxes outside its rim, down past its floor) with a gap for each
        mouth; each mouth lights the tunnel (UNDER_MOUTH)."""
        # Joints: two pipes' open ends at the same point, lined up (the
        # same axis, radius there and sides): one tunnel, no mouth.
        ends = []
        for pp in self.pipes:
            e = pp['shape']
            for end in (0, 1):
                if e['flags'] & (SHAPE_CAP0 if end == 0 else SHAPE_CAP1):
                    continue
                t = 0.0 if end == 0 else e['len']
                E = tuple(e['o'][i] + e['d'][i] * t for i in range(3))
                D = e['d'] if end == 0 else tuple(-x for x in e['d'])  # into the pipe
                r = e['r0'] if end == 0 else e['r1']
                ends.append((pp, end, t, E, D, r))
        self.joints = {}
        for i, (pp, end, _, E, D, r) in enumerate(ends):
            for pp2, end2, _, E2, D2, r2 in ends[i + 1:]:
                if pp2 is pp or math.dist(E, E2) > 0.05:
                    continue
                if (sum(D[k] * D2[k] for k in range(3)) > -0.9999 or abs(r - r2) > 1e-3 or
                        pp['sides'] != pp2['sides'] or pp['under'] != pp2['under']):
                    raise LevelError(f"lines {pp['line']} and {pp2['line']}: pipes joined end to "
                                     f"end must line up (one axis, the same radius and sides)")
                self.joints[(id(pp), end)] = (pp2, end2)
                self.joints[(id(pp2), end2)] = (pp, end)
        # a tube sweep's ends: each as a short straight pipe there (the
        # mouth's opening through a pit's wall), into the tube
        for tun in self.tunnels:
            S = tun['sweep']
            for end, s_ in ((0, 0.0), (1, S.length)):
                o, d, dn, v, pr = S.tube_basis(s_)
                if pr['h'][0] < pr['r'][0] - 0.01:
                    raise LevelError(f"line {tun['line']}: a tube's end must be round (no floor)")
                D = d if end == 0 else tuple(-x for x in d)
                w = unit((D[1] * D[0], D[1] * D[1] - 1.0, D[1] * D[2]))
                shape = dict(o=o, d=D, w=w, len=1.5, r0=pr['r'][0], r1=pr['r'][0], floor=0.0,
                             width=0.0, offset=0.0, dr=0.0, dh=0.0, flags=0)
                pp = dict(shape=shape, sides=tun['sides'], under=tun['under'], line=tun['line'],
                          tunnel=tun, end=end)
                ends.append((pp, 0, 0.0, o, D, pr['r'][0]))
        for pp, end, t, E, D, r in ends:
            if (id(pp), end) in self.joints:
                continue
            for pit in self.pits:
                side = pit_side(pit['rect'], E, D)
                if side:
                    break
            else:
                if pp['under']:
                    raise LevelError(f"line {pp['line']}: an underground pipe's open end "
                                     f"must be on a pit's side (its mouth) or join another's")
                continue
            self.cut_mouth(pp, pit, side, E, D, r, t)
        for pit in self.pits:
            if not pit['walls']:
                continue
            x0, z0, x1, z1 = pit['rect']
            fl = pit['floor']
            sides = {'n': (x0 - 1, x1 + 1, z0 - 1, z0), 's': (x0 - 1, x1 + 1, z1, z1 + 1),
                     'w': (x0 - 1, x0, z0, z1), 'e': (x1, x1 + 1, z0, z1)}
            for k, (bx0, bx1, bz0, bz1) in sides.items():
                if k not in pit['walls']:
                    continue
                along_x = k in 'ns'
                lo, hi = (bx0, bx1) if along_x else (bz0, bz1)
                # A wall with a mouth in it is solid but for the pipe's
                # opening (the box carries the pipe's shape: its hole);
                # with more than one, cut half way between them.
                ms = sorted(pit['gaps'][k], key=lambda g: g[0])
                cuts = [lo] + [(ms[i][1] + ms[i + 1][0]) / 2 for i in range(len(ms) - 1)] + [hi]
                spans = [(cuts[i], cuts[i + 1], ms[i][2] if ms else None)
                         for i in range(len(cuts) - 1)]
                for a, b, shape in spans:
                    extra = dict(shape=shape) if shape else {}
                    if along_x:
                        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=a, z0=bz0, x1=b, z1=bz1,
                                     y0=fl - 1.0, y1=0.0, occ=False, **extra)
                    else:
                        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=bx0, z0=a, x1=bx1, z1=b,
                                     y0=fl - 1.0, y1=0.0, occ=False, **extra)

    def cut_mouth(self, pp, pit, side, E, D, r, t):
        e = pp['shape']
        sides = pp['sides']
        kv = 2.0 / (1.0 + math.cos(math.pi / sides))
        X = 0 if side in 'ew' else 2      # the side's plane: X = E[X]
        A = 2 if X == 0 else 0            # along it
        fl = pit['floor']
        if E[1] - r < fl - 0.05:
            raise LevelError(f"line {pp['line']}: a mouth reaches below its pit's floor")
        ytop = E[1] + r * kv
        if ytop > 0.0:
            raise LevelError(f"line {pp['line']}: a mouth must be under the ground")
        a0, a1 = E[A] - r * kv, E[A] + r * kv
        m = pit['mesh']

        def on_side(pts, tex):
            return all(abs(q[X] - E[X]) < 0.01 for q in pts)
        for c, n in ((a0, A), (a1, A)):
            p0 = [0.0, 0.0, 0.0]
            p0[n] = c
            nn = [0.0, 0.0, 0.0]
            nn[n] = 1.0
            m.split(tuple(p0), tuple(nn), pick=on_side)
        m.split((0.0, ytop, 0.0), (0.0, 1.0, 0.0), pick=on_side)
        keep = []
        for poly in m.polys:
            pts = poly[0]
            ca = sum(q[A] for q in pts) / len(pts)
            cy = sum(q[1] for q in pts) / len(pts)
            if on_side(pts, None) and a0 < ca < a1 and cy < ytop:
                continue
            keep.append(poly)
        m.polys = keep
        # the headwall: the window less the pipe's opening
        sec = pipe_section(e, sides)
        inner = [pipe_point(e, t, c) for c in sec]
        to2 = lambda q: (q[A], q[1])
        def to3(a, y):
            q = [0.0, 0.0, 0.0]
            q[X], q[A], q[1] = E[X], a, y
            return tuple(q)
        rect = [(a0, fl), (a1, fl), (a1, ytop), (a0, ytop)]
        mat = pit['side']
        n_face = tuple(-x for x in D)
        for tri in ring_fill(rect, [to2(q) for q in inner], to2(E)):
            m.tri(*(to3(*q) for q in tri), n_face, mat)
        pit['gaps'][side].append((E[A] - r, E[A] + r, e))
        # The sill: the pipe's end is square to its axis, the pit's side
        # upright, so on a sloping tunnel the bottom stops short of the side
        # (r x the slope); a floor across the wall's thickness, level with
        # the mouth's bottom, closes the gap (no walls: ridden over).
        sx = (E[X], E[X] + (1.0 if D[X] > 0 else -1.0))
        lo, hi = min(sx), max(sx)
        box = dict(x0=lo, x1=hi, z0=E[A] - r, z1=E[A] + r) if X == 0 else \
            dict(x0=E[A] - r, x1=E[A] + r, z0=lo, z1=hi)
        self.add_col(kind=COL_BOX, dir=0, walls=0, y0=fl - 1.0, y1=f32(E[1] - r), occ=False,
                     **box)
        self.mouths.append((E, D, r, pit, pp, t))
        g = tuple(E[i] - D[i] * 1.0 for i in range(3))
        self.glows.append(g + UNDER_MOUTH)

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
        self.lod = it.get('lod', '1') != '0'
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
                     x0=x0, z0=z0, x1=x1, z1=z1, y0=base, y1=top,
                     occ=base <= 0 and self.drawn(it))
        if base <= 0 and self.drawn(it):
            self.solid_floor.append((x0, z0, x1, z1))
        self.edge_segs(it, x0, z0, x1, z1, lambda x, z: top, 1)
        if self.drawn(it):
            t, s = it.mat()
            m = Mesh()
            box_mesh(m, x0, x1, base, top, z0, z1, t, s,
                     skip=('-y',) if base <= 0 else ())
            self.grind_rows(it, m, x0, z0, x1, z1)
            self.add_mesh(m, lod=it.get('lod', '1') != '0')

    def k_building(self, it):
        x0, z0, x1, z1 = it.rect()
        h = it.num('h', required=True)
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x0, z0=z0, x1=x1,
                     z1=z1, y0=0.0, y1=h, occ=True, bldg=True)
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
            # ... the far version too (its box, level 2, has none)
            far.quad((x0 + 1, y0, z1 + e), (x1 - 1, y0, z1 + e), (x1 - 1, y1, z1 + e), (x0 + 1, y1, z1 + e), (0, 0, 1), win)
            far.quad((x0 + 1, y0, z0 - e), (x1 - 1, y0, z0 - e), (x1 - 1, y1, z0 - e), (x0 + 1, y1, z0 - e), (0, 0, -1), win)
            far.quad((x1 + e, y0, z0 + 1), (x1 + e, y0, z1 - 1), (x1 + e, y1, z1 - 1), (x1 + e, y1, z0 + 1), (1, 0, 0), win)
            far.quad((x0 - e, y0, z0 + 1), (x0 - e, y0, z1 - 1), (x0 - e, y1, z1 - 1), (x0 - e, y1, z0 + 1), (-1, 0, 0), win)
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
                     x1=x1, z1=z1, y0=y0, y1=y1, occ=self.drawn(it))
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
        self.slopes.append(((x0, z0, x1, z1), hfun))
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
        self.grind_rows(it, m, x0, z0, x1, z1)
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
            meshes[0].no_band = True  # its arc has rows of its own
            for m in meshes:
                m.soft_shadow = True  # shadows by corner (shadow_split)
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
            near = corner_mesh(cx, cz, r0, r, h, base, R, mask, t, dt, s)
            near.no_band = True  # its arc has rows of its own
            far = corner_mesh(cx, cz, r0, r, h, base, R, mask, t, dt, s, coarse=True)
            near.soft_shadow = far.soft_shadow = True  # (shadow_split)
            self.add_mesh(near, lod=True, coarse=far)

    # -- pipes, loops, lofted ramps (ridden any way up: park.h)
    def k_pipe(self, it):
        """A tube's inside along any axis (a..b), radius r (r1 at b: a
        cone), `sides` flat faces; floor=: a flat floor that far below
        the axis; caps=a/b/ab: closed ends; outside=1: its outer side
        drawn too (out in the open)."""
        a = tuple(f32(v) for v in it.nums('a', 3, required=True))
        b = tuple(f32(v) for v in it.nums('b', 3, required=True))
        r0 = f32(it.num('r', required=True))
        r1 = f32(it.num('r1', r0))
        fl = f32(it.num('floor', 0.0))
        sides = int(it.num('sides', 10))
        caps = it.get('caps', '')
        outside = it.get('outside', '0') != '0'
        grates = [f32(float(v)) for v in it.get('grates', '').split(',') if v]
        if any(ch not in 'ab' for ch in caps):
            raise LevelError(f"line {it.line}: caps= takes a, b or ab")
        ax = tuple(b[i] - a[i] for i in range(3))
        length = math.sqrt(sum(v * v for v in ax))
        if length < 0.5 or sides < 6 or min(r0, r1) < 0.5:
            raise LevelError(f"line {it.line}: pipe too short, thin or few-sided")
        if fl and (r0 != r1 or fl >= min(r0, r1)):
            raise LevelError(f"line {it.line}: a floor needs a round pipe (r1 = r) and floor < r")
        d = unit(ax)
        w = (d[1] * d[0], d[1] * d[1] - 1.0, d[1] * d[2])  # down, square to d
        if math.sqrt(sum(v * v for v in w)) < 1e-3:
            w = (1.0, 0.0, 0.0)  # a vertical shaft: any way
        w = unit(w)
        flags = (SHAPE_CAP0 if 'a' in caps else 0) | (SHAPE_CAP1 if 'b' in caps else 0)
        shape = dict(o=a, d=d, w=w, len=length, r0=r0, r1=r1, floor=fl,
                     width=0.0, offset=0.0, dr=0.0, dh=0.0, flags=flags)
        rm = max(r0, r1) + PIPE_SHELL
        lo = [min(a[i], b[i]) - rm for i in range(3)]
        hi = [max(a[i], b[i]) + rm for i in range(3)]
        self.add_col(kind=COL_PIPE, dir=0, walls=0, x0=lo[0], z0=lo[2], x1=hi[0],
                     z1=hi[2], y0=lo[1], y1=hi[1] - PIPE_SHELL, shape=shape)
        kv = 2.0 / (1.0 + math.cos(math.pi / sides))
        # wholly under the ground, and not standing in a pit (a basin's)
        under = (max(a[1], b[1]) + max(r0, r1) * kv <= 0.01 and
                 not any(all(h[0] < p[0] < h[2] and h[1] < p[2] < h[3] for p in (a, b))
                         for h in self.holes))
        if under and outside:
            raise LevelError(f"line {it.line}: an underground pipe has no outside to draw")
        for g in grates:
            if not 0.6 < g < length - 0.6:
                raise LevelError(f"line {it.line}: grates= are metres along the pipe, inside it")
        pp = dict(shape=shape, sides=sides, under=under, line=it.line, meshes=[])
        self.pipes.append(pp)
        if self.drawn(it):
            t, s = it.mat('concrete')
            capmat = MATS[it.get('capmat', 'metal')][1]
            if not under:
                m = pipe_mesh(shape, sides, t, s, outside=outside, capmat=capmat)
                m.no_band = True
                self.add_mesh(m, lod=True)
                pp['meshes'].append(m)
            else:
                # Underground (a tunnel): in pieces, each a render chunk of
                # its own (culled through the visibility sets), with a
                # water strip along the bottom and the grates' light.
                n = max(1, int(math.ceil(length / UNDER_PIECE)))
                for g in grates:
                    if int((g - 0.5) * n / length) != int((g + 0.5) * n / length):
                        raise LevelError(f"line {it.line}: grate at {g} m straddles two of the "
                                         f"tunnel's pieces (every {length / n:.2f} m): move it")
                for k in range(n):
                    t0, t1 = length * k / n, length * (k + 1) / n
                    m = pipe_mesh(shape, sides, t, s, capmat=capmat, span=(t0, t1), seg=6.0,
                                  water=True, grates=[g for g in grates if t0 <= g < t1])
                    m.no_band = True
                    m.under = True
                    m.shape, m.span = shape, (t0, t1)
                    # far off: one row along it, no grate slot
                    far = pipe_mesh(shape, sides, t, s, capmat=capmat, span=(t0, t1),
                                    seg=1e9, water=True)
                    far.no_band = True
                    self.add_mesh(m, lod=True, coarse=far)
                    pp['meshes'].append(m)
            for g in grates:
                q = tuple(a[i] + d[i] * g - w[i] * (min(r0, r1) - 0.3) for i in range(3))
                self.glows.append(q + UNDER_GRATE)

    def k_sweep(self, it):
        """Starts a sweep: a cross-section carried along a path; the
        `leg` lines after it give the path and how the section changes.
        kind=tube: a tunnel (or a tube in the open), at= its invert (the
        bottom) at the start, head= x,z its heading, r= its radius,
        floor= its axis' height over a flat floor (none: round), sides=
        (flat faces), mat=."""
        kind = it.get('kind', required=True)
        if kind not in SWEEP_KINDS:
            raise LevelError(f"line {it.line}: sweep kind= is tube, channel or strip")
        sw = dict(kind=SWEEP_KINDS[kind], line=it.line, legs=[],
                  at=tuple(f32(v) for v in it.nums('at', 3, required=True)),
                  head=tuple(it.nums('head', 2, required=True)), drawn=self.drawn(it))
        if sw['kind'] == SWEEP_TUBE:
            sw['r'] = f32(it.num('r', required=True))
            sw['floor'] = f32(it.num('floor', sw['r']))
            sw['sides'] = int(it.num('sides', 10))
            sw['mat'] = it.mat('concrete')
            if sw['sides'] < 6 or sw['r'] < 0.5:
                raise LevelError(f"line {it.line}: tube too thin or few-sided")
        elif sw['kind'] == SWEEP_CHANNEL:
            sw.update(self.chan_params(it, None))
            sw['mat'] = it.mat('concrete')
            sw['hillmat'] = MATS[it.get('hillmat', 'grass')][0]
            sw['bermmat'] = MATS[it.get('bermmat', 'parkconcrete')][0]
            sw['pave'] = f32(it.num('pave', 0.0))
        else:  # a strip: a ramp's flat top along the path, solid under it
            sw['w'] = f32(it.num('w', required=True))
            sw['base'] = f32(it.num('base', 0.0))
            sw['slope'] = f32(it.num('slope', 0.0))
            walls = it.get('walls', 'both')
            if walls not in ('none', 'start', 'end', 'both'):
                raise LevelError(f"line {it.line}: a strip's walls= is none, start, end or both")
            sw['walls'] = walls
            sw['batter'] = f32(it.num('batter', 0.0))
            if sw['batter'] < 0.0:
                raise LevelError(f"line {it.line}: a strip's batter= is 0 or more")
            sw['mat'] = it.mat('ramp')
            if it.has('sidemat'):  # (its sides another material: grass, an embankment)
                sm = it.get('sidemat')
                if sm not in MATS:
                    raise LevelError(f"line {it.line}: unknown material {sm!r}")
                sw['mat'] = (sw['mat'][0], MATS[sm][0])
            if sw['w'] < 0.2:
                raise LevelError(f"line {it.line}: strip too narrow")
        self.sweeps.append(sw)

    CHAN_KEYS = ('floor', 'r', 'h', 'berm', 'hill')

    def chan_params(self, it, prev):
        """A channel's section (per side: left, right) from floor= (half
        width), r=, h=, berm=, hill= (degrees, or wall): `a` both sides or
        `a,b`; carried on from prev where not given."""
        out = {}
        for key in self.CHAN_KEYS:
            if not it.has(key):
                if prev is None:
                    raise LevelError(f"line {it.line}: a channel needs {key}=")
                out[key] = prev[key]
                continue
            vals = it.get(key).split(',')
            if len(vals) not in (1, 2):
                raise LevelError(f"line {it.line}: {key}= is one value or two (left, right)")
            vs = []
            for v in vals:
                if key == 'hill' and v == 'wall':
                    vs.append(90.0)
                    continue
                try:
                    vs.append(f32(float(v)))
                except ValueError:
                    raise LevelError(f"line {it.line}: bad {key}= value {v!r}")
            if len(vs) == 1:
                vs = vs * 2
            if key == 'hill' and not all(5.0 <= v <= 90.0 for v in vs):
                raise LevelError(f"line {it.line}: hill= is 5..90 degrees, or wall")
            if key != 'hill' and any(v < 0 for v in vs):
                raise LevelError(f"line {it.line}: {key}= can't be negative")
            out[key] = tuple(vs)
        return out

    def k_leg(self, it):
        """A piece of the last sweep's path: len= m straight, or R= m and
        turn= degrees (+ left) an arc; grade= its fall per m; for a tube
        r= and floor= at its end (from the last's: a cone), grates= m
        along it (a grate's daylight in the roof)."""
        if not self.sweeps:
            raise LevelError(f"line {it.line}: a leg needs a sweep before it")
        sw = self.sweeps[-1]
        lg = dict(line=it.line, grade=f32(it.num('grade', 0.0)))
        if sw['kind'] == SWEEP_STRIP:
            lg['shape'] = it.get('shape', 'line')
            if lg['shape'] not in ('line', 'arc', 'cycloid'):
                raise LevelError(f"line {it.line}: a strip leg's shape= is line, arc or cycloid")
            lg['y'] = f32(it.num('y')) if it.has('y') else None
            lg['slope'] = f32(it.num('slope')) if it.has('slope') else None
            prev = sw['legs'][-1] if sw['legs'] else sw
            lg['base'] = f32(it.num('base', prev['base']))
            lg['w'] = f32(it.num('w', prev['w']))
            if lg['shape'] == 'arc' and lg['slope'] is None:
                raise LevelError(f"line {it.line}: an arc leg needs slope= (degrees at its end)")
            if lg['shape'] == 'cycloid':
                if lg['y'] is None or it.has('R') or it.has('len'):
                    raise LevelError(f"line {it.line}: a cycloid leg takes y= (its foot) "
                                     "and its length from the drop: no len= or R=")
                lg['len'] = None  # (from the drop, finish_strip)
                sw['legs'].append(lg)
                return
        if it.has('R'):
            lg['R'] = f32(it.num('R'))
            lg['turn'] = f32(it.num('turn', required=True))
            if lg['R'] < 1.0 or not 0 < abs(lg['turn']) <= 180:
                raise LevelError(f"line {it.line}: an arc needs R >= 1 and a turn up to 180")
            lg['len'] = lg['R'] * math.radians(abs(lg['turn']))
        else:
            lg['len'] = f32(it.num('len', required=True))
            if lg['len'] < 0.5:
                raise LevelError(f"line {it.line}: leg too short")
        if sw['kind'] == SWEEP_CHANNEL:
            prev = sw['legs'][-1] if sw['legs'] else sw
            lg.update(self.chan_params(it, prev))
            lg['steps'] = [f32(float(v)) for v in it.get('steps', '').split(',') if v]
            lg['drop'] = f32(it.num('drop', 0.5))
            for st in lg['steps']:
                if not 1.0 < st < lg['len'] - 1.0:
                    raise LevelError(f"line {it.line}: steps= are m along the leg, inside it")
        if sw['kind'] == SWEEP_TUBE:
            prev = sw['legs'][-1] if sw['legs'] else sw
            lg['r'] = f32(it.num('r', prev['r']))
            # a floor carries on unless the radius changes (then: give it)
            lg['floor'] = f32(it.num('floor', prev['floor'] if lg['r'] == prev['r'] else lg['r']))
            lg['grates'] = [f32(float(v)) for v in it.get('grates', '').split(',') if v]
            for g in lg['grates']:
                if not 0.6 < g < lg['len'] - 0.6:
                    raise LevelError(f"line {it.line}: grates= are m along the leg, inside it")
        sw['legs'].append(lg)

    def finish_sweeps(self):
        for sw in self.sweeps:
            if not sw['legs']:
                raise LevelError(f"line {sw['line']}: a sweep needs legs")
            if sw['kind'] == SWEEP_CHANNEL:
                self.finish_channel(sw)
            elif sw['kind'] == SWEEP_STRIP:
                self.finish_strip(sw)
            else:
                self.finish_tube(sw)
        self.sink_into_tubes()

    def sink_into_tubes(self):
        """A mesh wholly inside an underground tube (a loop in it) goes
        into the tube's piece where its middle is: drawn, lit and seen
        (under_pvs) as part of the tunnel."""
        pieces = [(m, far) for m, far in self.meshes if getattr(m, 'under', False) and
                  hasattr(m, 'sweep')]
        if not pieces:
            return
        keep = []
        for m, far in self.meshes:
            if getattr(m, 'under', False) or not m.polys:
                keep.append((m, far))
                continue
            pts = [q for poly in m.polys for q in poly[0]]
            home = None
            for S in {id(pm.sweep): pm.sweep for pm, _ in pieces}.values():
                if all(S.tube_inside(q, m=-0.3) for q in pts):
                    c = tuple(sum(q[i] for q in pts) / len(pts) for i in range(3))
                    fr = S.frame(c[0], c[2])
                    if fr is None:
                        continue
                    home = next(((pm, pf) for pm, pf in pieces if pm.sweep is S and
                                 pm.span[0] - 1e-6 <= fr[0] <= pm.span[1] + 1e-6), None)
                    break
            if home is None:
                keep.append((m, far))
                continue
            pm, pf = home
            pm.polys.extend(m.polys)
            if pf is not None and pf is not pm:
                pf.polys.extend((far if far is not None else m).polys)
        self.meshes = keep

    def finish_strip(self, sw):
        """A strip (a ramp at any angle): its top's height along it from
        the legs' shapes (line: on at its slope, or to y=; arc: the slope
        turning evenly to slope=; cycloid: down to y= from 75 degrees to
        level, CYCLOID_TOP), stations every 0.5 m on the curves and two at
        a kink; a collider a piece; its mesh: the top and both sides down
        to its base, the ends closed where they're walls."""
        legs = sw['legs']
        y, ang = sw['at'][1], math.radians(sw['slope'])
        prof = []  # (s, y, slope angle in, slope angle out, w, base)
        s = 0.0
        prof.append((0.0, y, ang, ang, sw['w'], sw['base']))
        prev_w, prev_b = sw['w'], sw['base']
        for lg in legs:
            samples = []  # (u along the leg, y, angle)
            if lg['shape'] == 'cycloid':
                H = y - lg['y']
                if H <= 0.1:
                    raise LevelError(f"line {lg['line']}: a cycloid falls: y= below its top")
                t0 = math.radians(180.0 - 2.0 * CYCLOID_TOP)
                Rc = H / (1.0 + math.cos(t0))
                L = Rc * (math.pi - t0 + math.sin(t0))
                lg['len'] = f32(L)
                n = 24
                for k in range(n + 1):
                    t = t0 + (math.pi - t0) * k / n
                    u = Rc * ((t - math.sin(t)) - (t0 - math.sin(t0)))
                    yy = y - Rc * ((1 - math.cos(t)) - (1 - math.cos(t0)))
                    a = -(math.pi / 2 - t / 2)
                    samples.append((u, yy, a))
                if abs(ang - samples[0][2]) > 1e-3:  # a kink at its top
                    prof.append((s, y, ang, samples[0][2], prev_w, prev_b))
            else:
                L = lg['len']
                if lg['shape'] == 'arc':
                    a1 = math.radians(lg['slope'])
                    n = max(2, int(math.ceil(L / 0.5)))
                    yy = y
                    samples.append((0.0, y, ang))
                    for k in range(1, n + 1):
                        u0, u1 = L * (k - 1) / n, L * k / n
                        am = ang + (a1 - ang) * (k - 0.5) / n
                        yy += math.tan(am) * (u1 - u0)
                        samples.append((u1, yy, ang + (a1 - ang) * k / n))
                else:
                    y1 = lg['y'] if lg['y'] is not None else y + math.tan(ang) * L
                    a = math.atan2(y1 - y, L)
                    if abs(a - ang) > 1e-3:
                        prof.append((s, y, ang, a, prev_w, prev_b))
                    samples = [(0.0, y, a), (L, y1, a)]
            for u, yy, a in samples[1:]:
                f = u / lg['len']
                prof.append((s + u, yy, a, a, prev_w + (lg['w'] - prev_w) * f,
                             prev_b + (lg['base'] - prev_b) * f))
            s += lg['len']
            y, ang = samples[-1][1], samples[-1][2]
            prev_w, prev_b = lg['w'], lg['base']
        S = Sweep(SWEEP_STRIP, sw['line'])
        x, _, z = sw['at']
        S.pieces = [tuple(f32(v) for v in p) for p in walk_path(x, z, *sw['head'], legs)]
        S.flags = (SWEEP_WALL0 if sw['walls'] in ('start', 'both') else 0) | \
            (SWEEP_WALL1 if sw['walls'] in ('end', 'both') else 0)
        for ps, yy, ain, aout, w, b in prof:
            if b > yy - 0.05:
                raise LevelError(f"line {sw['line']}: the strip's base is above its top "
                                 f"{ps:.1f} m along it")
            z0 = (f32(0.0), f32(0.0))
            # (a kink: two stations 1 cm apart, the slope in, then out)
            if abs(ain - aout) > 1e-3:
                S.st.append((f32(ps), f32(yy), f32(math.tan(ain)), (f32(w), f32(0.0)), z0,
                             (f32(b), f32(0.0)), z0, z0))
                ps += 0.01
                yy += math.tan(aout) * 0.01
            S.st.append((f32(ps), f32(yy), f32(math.tan(aout)), (f32(w), f32(0.0)), z0,
                         (f32(b), f32(0.0)), z0, z0))
        sw['S'] = S
        L = S.length
        for i, (px, pz, hx, hz, Lp, k, s0) in enumerate(S.pieces):
            xs, zs, ys, bs = [], [], [], []
            for j in range(17):
                sj = s0 + Lp * j / 16
                (cx, cz), (tx, tz) = S.place(sj)
                pr = S.prof(sj)
                for sg in (1.0, -1.0):
                    xs.append(cx + tz * sg * (pr['w'][0] + 0.5))
                    zs.append(cz - tx * sg * (pr['w'][0] + 0.5))
                ys.append(pr['y'])
                bs.append(pr['h'][0])
            self.add_col(kind=COL_SWEEP, dir=0, walls=0, x0=min(xs), x1=max(xs),
                         z0=min(zs), z1=max(zs), y0=min(bs), y1=max(ys) + 0.05,
                         sweep=S, i0=i, i1=i + 1)
        if not sw['drawn']:
            return
        # rings: where the slope has turned STRIP_RING_DEG since the last,
        # or STRIP_RING_M on; every leg's ends
        rings, last_a, last_s = [0.0], prof[0][3], 0.0
        for ps, yy, ain, aout, w, b in prof[1:]:
            if abs(ain - last_a) >= math.radians(STRIP_RING_DEG) or ps - last_s >= STRIP_RING_M:
                rings.append(ps)
                last_a, last_s = aout, ps
        rings = sorted(set(rings) | {L} | {p[6] for p in S.pieces})
        rings = [r for i, r in enumerate(rings) if i == 0 or r - rings[i - 1] > 0.05]
        t_, sm = sw['mat']
        m = strip_mesh(S, rings, t_, sm, sw['walls'], batter=sw['batter'])
        # far off: rings where the slope has turned STRIP_FAR_DEG, sides
        # only where they stand tall
        far, last_a = [0.0], prof[0][3]
        for ps, yy, ain, aout, w, b in prof[1:]:
            if abs(ain - last_a) >= math.radians(STRIP_FAR_DEG):
                far.append(ps)
                last_a = aout
        far = sorted(set(far) | {L})
        far = [r for i, r in enumerate(far) if i == 0 or r - far[i - 1] > 0.3]
        coarse = strip_mesh(S, far, t_, sm, sw['walls'], tall=1.6, batter=sw['batter'])
        # (its LOD levels go as STRIP_LOD_R, not its length; furthest: the
        # coarse one again, never a box round a long ramp)
        m.lod_r = STRIP_LOD_R
        # furthest: rings where it has turned STRIP_FAR2_DEG (a tall
        # roll-in seen from across the city: a few pixels)
        far2, last_a = [0.0], prof[0][3]
        for ps, yy, ain, aout, w, b in prof[1:]:
            if abs(ain - last_a) >= math.radians(STRIP_FAR2_DEG):
                far2.append(ps)
                last_a = aout
        far2 = sorted(set(far2) | {L})
        far2 = [r for i, r in enumerate(far2) if i == 0 or r - far2[i - 1] > 0.3]
        m.far2 = strip_mesh(S, far2, t_, sm, sw['walls'], tall=1.6,
                            batter=sw['batter'])  # (its own: baked apart)
        # no ambient occlusion: its sides reach down into the hill it lies
        # on, and their buried corners would shade the strip of them that
        # shows black
        for mm in (m, coarse, m.far2):
            mm.no_ao = True
        self.add_mesh(m, lod=True, coarse=coarse)

    def finish_channel(self, sw):
        """A channel (an open valley): its stations every SWEEP_STATION m
        (two at a step: the floor drops across it), a collider a piece of
        its path, the ground opened within its rim, and its meshes: the
        floor and transitions, and each side's berm, hill or retaining
        wall and a skirt of ground just past the rim."""
        legs = sw['legs']
        S = Sweep(SWEEP_CHANNEL, sw['line'])
        x, y, z = sw['at']
        S.pieces = [tuple(f32(v) for v in p) for p in walk_path(x, z, *sw['head'], legs)]
        L = S.length
        starts = [p[6] for p in S.pieces]
        eases = []
        for i in range(1, len(legs)):
            if legs[i]['grade'] != legs[i - 1]['grade']:
                vc = min(SWEEP_VC, legs[i - 1]['len'] / 2, legs[i]['len'] / 2)
                eases.append((starts[i], vc, legs[i - 1]['grade'], legs[i]['grade']))

        def grade(s):
            for b, vc, g0, g1 in eases:
                if b - vc <= s <= b + vc:
                    return g0 + (g1 - g0) * (s - (b - vc)) / (2 * vc)
            return legs[S.piece_at(s)]['grade']
        n = int(math.ceil(L / 0.02))
        inv = [y]
        for k in range(n):
            a, b = L * k / n, L * (k + 1) / n
            inv.append(inv[-1] - (grade(a) + grade(b)) / 2 * (b - a))
        steps = sorted((starts[i] + st, lg['drop']) for i, lg in enumerate(legs)
                       for st in lg['steps'])

        def floor_y(s, after):
            f = min(n, max(0.0, s / L * n))
            k = min(n - 1, int(f))
            yy = inv[k] + (inv[k + 1] - inv[k]) * (f - k)
            return yy - sum(d for ss, d in steps if ss < s or (after and ss == s))

        def sect(s):
            i = S.piece_at(s)
            prev = legs[i - 1] if i else sw
            t = min(1.0, max(0.0, (s - starts[i]) / legs[i]['len']))
            return {key: tuple(prev[key][j] + (legs[i][key][j] - prev[key][j]) * t
                               for j in (0, 1)) for key in self.CHAN_KEYS}

        def station(s, after):
            yy, sc = floor_y(s, after), sect(s)
            runs = []
            for j in (0, 1):
                top = yy + sc['h'][j]
                if top > -0.05:
                    raise LevelError(f"line {sw['line']}: the channel's coping is above "
                                     f"the ground {s:.1f} m along it")
                a = sc['hill'][j]
                runs.append(0.0 if a >= 89.99 else -top / math.tan(math.radians(a)))
            return (f32(s), f32(yy), f32(-grade(s)), tuple(f32(v) for v in sc['floor']),
                    tuple(f32(v) for v in sc['r']), tuple(f32(v) for v in sc['h']),
                    tuple(f32(v) for v in sc['berm']), tuple(f32(v) for v in runs))
        cuts = sorted(set([0.0, L] + starts + [ss for ss, _ in steps] +
                          [b + d for b, vc, _, _ in eases for d in (-vc, vc)]))
        ss = []
        for a, b in zip(cuts, cuts[1:]):
            m = max(1, int(math.ceil((b - a) / SWEEP_STATION)))
            ss += [a + (b - a) * k / m for k in range(m)]
        ss.append(L)
        step_s = {st for st, _ in steps}
        for st in ss:
            if st in step_s:
                S.st.append(station(st, False))
            S.st.append(station(st, True))
        sw['S'] = S
        self.channels.append(S)
        # a collider a piece: its footprint out to the rims
        for i, (px, pz, hx, hz, Lp, k, s0) in enumerate(S.pieces):
            xs, zs, ys = [], [], []
            for j in range(17):
                sj = s0 + Lp * j / 16
                (cx, cz), (tx, tz) = S.place(sj)
                pr = S.prof(sj)
                for side, sg in ((0, 1.0), (1, -1.0)):
                    wd = S.chan_width(pr, side) + 1.0
                    xs.append(cx + tz * sg * wd)
                    zs.append(cz - tx * sg * wd)
                ys.append(pr['y'])
            self.add_col(kind=COL_SWEEP, dir=0, walls=0, x0=min(xs), x1=max(xs),
                         z0=min(zs), z1=max(zs), y0=min(ys) - 2.0, y1=0.0,
                         sweep=S, i0=i, i1=i + 1)
        chan_cols = [c for c in self.cols if c['kind'] == COL_SWEEP and c['sweep'] is S]
        S.bbox = (min(c['x0'] for c in chan_cols), min(c['z0'] for c in chan_cols),
                  max(c['x1'] for c in chan_cols), max(c['z1'] for c in chan_cols))
        if not sw['drawn']:
            return
        # rings: 3 m on arcs and where the section changes, 8 m elsewhere,
        # closer over eased grades; both sides of a step
        rings = set([0.0, L] + starts)
        for i, lg in enumerate(legs):
            prev = legs[i - 1] if i else sw
            fine = lg.get('R') or any(lg[key] != prev[key] for key in self.CHAN_KEYS)
            step = 3.0 if fine else 8.0
            m = max(1, int(math.ceil(lg['len'] / step)))
            rings |= {starts[i] + lg['len'] * k / m for k in range(m)}
        for b, vc, _, _ in eases:
            rings |= {b + vc * k / 2 for k in range(-2, 3)}
        rings = sorted(rings | step_s)
        # pieces of about CHAN_PIECE m: the floor and each side apart
        npc = max(1, int(math.ceil(L / CHAN_PIECE)))
        cutsp = [L * k / npc for k in range(npc + 1)]
        for k in range(1, npc):  # (not at a step)
            for st in step_s:
                if abs(cutsp[k] - st) < 0.5:
                    cutsp[k] = st + 0.5
        pave = [sw['pave']] if 0.0 < sw['pave'] < L else []
        rings = sorted(set(rings) | set(cutsp) | set(pave))
        for k in range(npc):
            t0, t1 = cutsp[k], cutsp[k + 1]
            span = [r for r in rings if t0 - 1e-6 <= r <= t1 + 1e-6]
            # further off: fewer rings (CHAN_RING_*), always the piece's
            # ends, where legs start, its steps and where the paving stops
            keep = {t0, t1} | {r for r in span if r in step_s or
                               any(abs(r - b) < 1e-6 for b in starts) or
                               any(abs(r - p) < 1e-6 for p in pave)}
            span = chan_rings(S, span, keep, 0)  # (full: 3 m rings thinned)
            mid_span = chan_rings(S, span, keep, 1)
            far_span = chan_rings(S, span, keep, 2)
            for part in ('floor', 0, 1):
                near = chan_mesh(S, sw, span, step_s, part, coarse=0)
                mid = chan_mesh(S, sw, mid_span, step_s, part, coarse=1)
                far = chan_mesh(S, sw, far_span, step_s, part, coarse=2)
                if near.polys:
                    near.no_band = True
                    near.lod_r = CHAN_LOD_R
                    # the floor and its walls, all below the rim: a chunk
                    # of its own (the ground hides it from afar: chunk_pvs)
                    near.deep = part == 'floor'
                    if far.polys:
                        near.far2 = far  # (not a box: a solid block in the valley)
                    else:
                        near.no_box = True
                    self.add_mesh(near, lod=True, coarse=mid)

    def finish_tube(self, sw):
        legs = sw['legs']
        S = Sweep(SWEEP_TUBE, sw['line'])
        x, y, z = sw['at']
        S.pieces = [tuple(f32(v) for v in p) for p in walk_path(x, z, *sw['head'], legs)]
        L = S.length
        starts = [p[6] for p in S.pieces]
        # the grade, eased over SWEEP_VC either side of a change
        eases = []
        for i in range(1, len(legs)):
            if legs[i]['grade'] != legs[i - 1]['grade']:
                vc = min(SWEEP_VC, legs[i - 1]['len'] / 2, legs[i]['len'] / 2)
                eases.append((starts[i], vc, legs[i - 1]['grade'], legs[i]['grade']))

        def leg_of(s):
            return S.piece_at(s)

        def grade(s):
            for b, vc, g0, g1 in eases:
                if b - vc <= s <= b + vc:
                    return g0 + (g1 - g0) * (s - (b - vc)) / (2 * vc)
            return legs[leg_of(s)]['grade']
        n = int(math.ceil(L / 0.02))
        inv = [y]
        for k in range(n):
            a, b = L * k / n, L * (k + 1) / n
            inv.append(inv[-1] - (grade(a) + grade(b)) / 2 * (b - a))

        def invert(s):
            f = min(n, max(0.0, s / L * n))
            k = min(n - 1, int(f))
            return inv[k] + (inv[k + 1] - inv[k]) * (f - k)

        def rf(s):
            i = leg_of(s)
            prev = legs[i - 1] if i else sw
            t = min(1.0, max(0.0, (s - starts[i]) / legs[i]['len']))
            return (prev['r'] + (legs[i]['r'] - prev['r']) * t,
                    prev['floor'] + (legs[i]['floor'] - prev['floor']) * t,
                    (legs[i]['floor'] - prev['floor']) / legs[i]['len'])
        cuts = sorted(set([0.0, L] + starts + [b + d for b, vc, _, _ in eases for d in (-vc, vc)]))
        ss = []
        for a, b in zip(cuts, cuts[1:]):
            m = max(1, int(math.ceil((b - a) / SWEEP_STATION)))
            ss += [a + (b - a) * k / m for k in range(m)]
        ss.append(L)
        for st in ss:
            r, f, df = rf(st)
            if st in starts[1:]:
                i = starts.index(st)
                df = (df + rf(st - 1e-6)[2]) / 2
            yy = invert(st) + f
            g = -grade(st) + df
            S.st.append(tuple([f32(st), f32(yy), f32(g), (0.0, 0.0), (f32(r), 0.0), (f32(f), 0.0),
                               (0.0, 0.0), (0.0, 0.0)]))
        kv = 2.0 / (1.0 + math.cos(math.pi / sw['sides']))
        top = max(st[1] + st[4][0] * kv for st in S.st)
        under = top <= 0.01 and not any(
            all(h[0] < q[0] < h[2] and h[1] < q[1] < h[3] for q in (S.place(0)[0], S.place(L)[0]))
            for h in self.holes)
        if under:
            S.flags |= SWEEP_UNDER
        sw['S'] = S
        # a collider a piece
        for i, (px, pz, hx, hz, Lp, k, s0) in enumerate(S.pieces):
            pts = [S.place(s0 + Lp * j / 16) for j in range(17)]
            prs = [S.prof(s0 + Lp * j / 16) for j in range(17)]
            rm = max(pr['r'][0] for pr in prs) + PIPE_SHELL
            self.add_col(kind=COL_SWEEP, dir=0, walls=0,
                         x0=min(q[0][0] for q in pts) - rm, x1=max(q[0][0] for q in pts) + rm,
                         z0=min(q[0][1] for q in pts) - rm, z1=max(q[0][1] for q in pts) + rm,
                         y0=min(pr['y'] for pr in prs) - rm,
                         y1=max(pr['y'] + pr['r'][0] for pr in prs),
                         sweep=S, i0=i, i1=i + 1)
        # the grates: m along the whole tube
        grates = []
        for i, lg in enumerate(legs):
            grates += [starts[i] + g for g in lg['grates']]
        tun = dict(sweep=S, sides=sw['sides'], under=under, line=sw['line'], meshes=[],
                   grates=grates)
        self.tunnels.append(tun)
        if not sw['drawn']:
            return
        t_, s_ = sw['mat']
        # rings: every 2 m on arcs, cones and eased grades, 6 m elsewhere
        rings = set([0.0, L] + starts)
        for i, lg in enumerate(legs):
            prev = legs[i - 1] if i else sw
            fine = lg.get('R') or lg['r'] != prev['r'] or lg['floor'] != prev['floor']
            step = 2.0 if fine else 6.0
            m = max(1, int(math.ceil(lg['len'] / step)))
            rings |= {starts[i] + lg['len'] * k / m for k in range(m)}
        for b, vc, _, _ in eases:
            rings |= {b + vc * k / 2 for k in range(-2, 3)}
        rings |= {g + d for g in grates for d in (-0.5, 0.5)}
        if not under:
            m = sweep_tube_mesh(S, sw['sides'], t_, sorted(rings), (0.0, L), grates=grates)
            m.no_band = True
            self.add_mesh(m, lod=True)
            tun['meshes'].append(m)
            return
        n = max(1, int(math.ceil(L / UNDER_PIECE)))
        cutsp = [L * k / n for k in range(n + 1)]
        for k in range(1, n):  # (not through a grate's slot)
            for g in grates:
                if g - 0.6 < cutsp[k] < g + 0.6:
                    cutsp[k] = g + 0.6 if cutsp[k] > g else g - 0.6
        rings |= set(cutsp)
        rings = sorted(rings)
        for k in range(n):
            t0, t1 = cutsp[k], cutsp[k + 1]
            span = [r for r in rings if t0 - 1e-6 <= r <= t1 + 1e-6]
            m = sweep_tube_mesh(S, sw['sides'], t_, span, (t0, t1), water=True,
                                grates=[g for g in grates if t0 <= g < t1])
            far_rings = [t0] + [r for r in span[1:-1] if r - t0 > 0] [::6] + [t1]
            far_rings = sorted(set(far_rings))
            far = sweep_tube_mesh(S, sw['sides'], t_, far_rings, (t0, t1), water=True)
            for mm in (m, far):
                mm.no_band = True
                mm.under = True
                mm.sweep, mm.span = S, (t0, t1)
            self.add_mesh(m, lod=True, coarse=far)
            tun['meshes'].append(m)
        for g in grates:
            o, d, dn, v, pr = S.tube_basis(g)
            q = tuple(o[i] - dn[i] * (pr['r'][0] - 0.3) for i in range(3))
            self.glows.append(q + UNDER_GRATE)

    def k_loop(self, it):
        """A loop: at= the floor under the bottom of its entry lane, fwd=
        the way in, side= the way the exit lane is from the entry lane
        (offset= m over the turn), r= radius, width= the band's."""
        at = tuple(f32(v) for v in it.nums('at', 3, required=True))
        fwd, side = it.get('fwd', required=True), it.get('side', required=True)
        if fwd not in VECS or side not in VECS:
            raise LevelError(f"line {it.line}: fwd= and side= are n, e, s or w")
        F, X = VECS[fwd], VECS[side]
        if abs(sum(F[i] * X[i] for i in range(3))) > 1e-6:
            raise LevelError(f"line {it.line}: fwd= and side= must be square")
        r = f32(it.num('r', required=True))
        width = f32(it.num('width', 2.5))
        offset = f32(it.num('offset', width + 0.5))
        if offset < width:
            raise LevelError(f"line {it.line}: offset= must be at least the width (lanes apart)")
        # forward = up x axis, or the other way (SHAPE_FWD_NEG)
        f0 = (X[2], 0.0, -X[0])
        flags = 0 if f0 == F else SHAPE_FWD_NEG
        o = (at[0], f32(at[1] + r), at[2])
        shape = dict(o=o, d=X, w=(0.0, -1.0, 0.0), len=0.0, r0=r, r1=r, floor=0.0,
                     width=width, offset=offset, dr=0.0, dh=0.0, flags=flags)
        ends = [tuple(o[i] + X[i] * s_ for i in range(3)) for s_ in (-width, offset + width)]
        rm = r + 0.5
        lo = [min(e[i] for e in ends) - rm for i in range(3)]
        hi = [max(e[i] for e in ends) + rm for i in range(3)]
        self.add_col(kind=COL_LOOP, dir=0, walls=0, x0=lo[0], z0=lo[2], x1=hi[0],
                     z1=hi[2], y0=at[1], y1=o[1] + r, shape=shape)
        if self.drawn(it):
            t, s = it.mat('concrete')
            stripe = MATS[it.get('stripe', 'yellow')][0]
            m = loop_mesh(shape, F, t, s, stripe)
            m.no_band = True
            self.add_mesh(m, lod=True)

    def k_loft(self, it):
        """A quarter pipe (qp) whose radius and height change along it:
        r=r0,r1 h=h0,h1 from its x0/z0 end to the other; for walls that
        go from a shallow bank to a steep transition. rise=: its base
        rising that much along it (as qp's: a bank beside a ramp; down
        into a pit too)."""
        x0, z0, x1, z1 = it.rect()
        face = it.get('face', required=True)
        if face not in DIRS:
            raise LevelError(f"line {it.line}: face= must be n, e, s or w")
        r0, r1 = (f32(v) for v in it.nums('r', 2, required=True))
        h0, h1 = (f32(v) for v in it.nums('h', 2, required=True))
        base = f32(it.num('base', 0.0))

        def ext_of(r, h):
            return r if h >= r else math.sqrt(r * r - (r - h) * (r - h))
        if face == 's':
            foot, back, sgn = z1, z0, -1
        elif face == 'n':
            foot, back, sgn = z0, z1, 1
        elif face == 'e':
            foot, back, sgn = x1, x0, -1
        else:
            foot, back, sgn = x0, x1, 1
        depth = abs(foot - back)
        if depth + 1e-4 < max(ext_of(r0 + (r1 - r0) * f / 20, h0 + (h1 - h0) * f / 20)
                              for f in range(21)):
            raise LevelError(f"line {it.line}: loft footprint is shallower than its transition")
        u0, u1 = (x0, x1) if face in 'ns' else (z0, z1)
        span = u1 - u0
        rise = it.num('rise', 0.0)
        kr = f32(rise / span)
        walls = self.walls_mask(it, 15 & ~SIDE_BIT[face])
        shape = dict(o=(0.0, 0.0, 0.0), d=(0.0, 0.0, 0.0), w=(0.0, 0.0, 0.0), len=0.0,
                     r0=0.0, r1=0.0, floor=0.0, width=0.0, offset=0.0,
                     dr=f32((r1 - r0) / span), dh=f32((h1 - h0) / span), flags=0)
        if self.drawn(it):
            self.solid_floor.append((x0, z0, x1, z1))
        self.add_col(kind=COL_QP, dir=DIRS[face], walls=walls, x0=x0, z0=z0, x1=x1,
                     z1=z1, y0=base, y1=f32(base + max(h0, h1)), r=r0, h=h0, a=foot,
                     b=f32(foot + sgn * ext_of(r0, h0)), c=back, k=kr, shape=shape,
                     loft=(r0, r1, h0, h1))
        step = it.num('step', 2.0)
        if step < 0.5:
            raise LevelError(f"line {it.line}: loft step= must be at least 0.5 m")
        n = max(1, int(math.ceil(span / step)))
        cops = []
        for k in range(n + 1):
            u = u0 + span * k / n
            r, h = r0 + (r1 - r0) * k / n, h0 + (h1 - h0) * k / n
            cop = foot + sgn * ext_of(r, h)
            cops.append((u, base + kr * (u - u0) + h, cop))
        for (ua, ya, ca), (ub, yb, cb) in zip(cops, cops[1:]):
            if face in 'ns':
                self.add_seg((ua, ya, ca), (ub, yb, cb), 1, 2)
            else:
                self.add_seg((ca, ya, ua), (cb, yb, ub), 1, 2)
        if self.drawn(it):
            t, s = it.mat('ramp')
            dt = MATS[it.get('deckmat', 'concrete')][0]
            sides = it.get('sides', '1') != '0'
            meshes = [loft_mesh(face, u0, u1, r0, r1, h0, h1, base, foot, back, t, dt, s,
                                sides=sides, coarse=c, step=step) for c in (False, True)]
            if rise:
                meshes = [tilt_qp_mesh(m, face, u0, kr, base, foot, back, (u0, u1), sides, s)
                          for m in meshes]
            meshes[0].no_band = True
            for m in meshes:
                m.soft_shadow = True
            self.add_mesh(meshes[0], lod=True, coarse=meshes[1])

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
                         x1=bx1, z1=bz1, y0=min(0.0, bottom), y1=hk)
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
            posts = int(it.num('posts', 2))
            feet = [self.post_foot(x, z, y, it) for x, y, z in rail_posts(a, b, posts)]
            m = rail_mesh(a, b, w, t, MATS['lamp'][0], posts, feet)
            # far off: the bar alone (top and sides), not the box round it
            # all (a rail on a diagonal: a block across a channel)
            m.far2 = Mesh()
            m.far2.polys = [list(p) for k, p in enumerate(m.polys[:6]) if k in (0, 2, 3)]
            self.add_mesh(m, lod=False)

    def post_foot(self, x, z, top, it):
        """Where a post under a rail at (x, top, z) stands: on the ground
        (y = 0) unless that's open (a pit, a tunnel) or above the rail; then
        on the highest solid under it (a pit's floor, a box). A post with
        nothing under it is an error: it would run to y = 0 (14 m poles up
        out of a deep pit, seen as black lines against the sky)."""
        hole = self.open_ground(x, z)
        if top > 0 and not hole:
            return 0.0
        y = min(top, 0.0) if not hole else top
        cols = [c for c in self.cols if c['x0'] < x < c['x1'] and c['z0'] < z < c['z1']]
        while y > top - 40:
            if any(col_solid(c, x, y, z) for c in cols):
                lo, hi = y, y + 0.05
                for _ in range(12):
                    mid = (lo + hi) / 2
                    lo, hi = (mid, hi) if any(col_solid(c, x, mid, z) for c in cols) else (lo, mid)
                return round(lo, 3)
            if y <= 0 and not hole and not in_tube(self.cols, (x, y, z)):
                return 0.0
            y -= 0.05
        raise LevelError(f"line {it.line}: a post under this rail stands on nothing "
                         f"(at {x:.2f},{z:.2f}): put the rail over a floor")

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
        big = int(it.num('big', 0))
        if big:
            if big < 2 * self.chunk:
                raise LevelError(f"line {it.line}: big= is at least two chunks")
            self.big_floors.append((x0, z0, x1, z1, big))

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
        b, top = lamp_dims(it)
        nt = night(root_dir())
        rng = it.num('range', nt['lamp_range'])
        if rng <= 0:
            raise LevelError(f"line {it.line}: lamp: range= must be > 0")
        # the light just under the head (LAMP_H on a street lamp)
        aim = None
        if it.has('aim'):  # a floodlight: nothing behind it is lit (the bake)
            ax, az = it.nums('aim', 2)
            ln = math.hypot(ax, az)
            if ln < 1e-6:
                raise LevelError(f"line {it.line}: lamp: aim= needs a direction")
            aim = (ax / ln, az / ln)
        self.lamps.append((f32(x), f32(top + nt['lamp_h'] - 4.2), f32(z), f32(rng), aim))
        m = Mesh()
        m.lamp_head = (x, z, top)  # its head lights up at night
        c = MATS['lamp'][0]
        if not it.has('h'):  # a street lamp
            box_mesh(m, x - 0.07, x + 0.07, b, top, z - 0.07, z + 0.07, c, c, skip=('-y', '+y'))
            box_mesh(m, x - 0.25, x + 0.25, top, top + 0.2, z - 0.25, z + 0.25, MATS['light'][0], c)
            self.add_mesh(m)
        else:  # a mast: few triangles (seen from afar, many at once)
            mid, m.far2 = Mesh(), Mesh()
            mast_mesh(m, x, z, b, top, c, MATS['light'][0])
            mast_mesh(mid, x, z, b, top, c, MATS['light'][0], hood=False)
            mast_mesh(m.far2, x, z, b, top, c, MATS['light'][0], hood=False, pole=False)
            mid.lamp_head = m.far2.lamp_head = m.lamp_head
            self.add_mesh(m, coarse=mid)
        # The pole blocks (a little wider than drawn); nothing to land on.
        self.add_col(kind=COL_BOX, dir=0, walls=15, x0=x - 0.1, z0=z - 0.1,
                     x1=x + 0.1, z1=z + 0.1, y0=b, y1=top + 0.2)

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
        self.grind_rows(it, m, x0, z0, x1, z1)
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
        c['clean'] = it.get('clean', '0')
        if c['clean'] not in ('0', '1'):
            raise LevelError(f"line {it.line}: clean= is 0 or 1")
        c['at'] = it.nums('at', 3, required=True)
        c['line'] = it.line
        for k in ('name', 'area', 'type', 'spawn', 'intro'):
            if c[k] is None:
                raise LevelError(f"line {it.line}: challenge needs {k}=")
        self.challenges.append(c)

    def k_zone(self, it):
        x0, z0, x1, z1 = it.rect()
        f0, f1 = it.nums('fog', 2, required=True)
        self.zones.append((x0, z0, x1, z1, f0, f1, it.num('blend', 10.0),
                           it.num('below', ZONE_ANY_Y)))

    def k_skyline(self, it):
        """A panorama of the distant scene, seen from (x, y, z): emit_level
        bakes it (skyline_bake)."""
        x, z = it.nums('at', 2, required=True)
        y = it.num('y', 2.0)
        near = it.num('near', SKY_NEAR)
        self.skylines.append((f32(x), f32(y), f32(z), near))

    def k_backdrop(self, it):
        """Hills round the world, beyond its bounds: only in the skylines
        (backdrop_ridge)."""
        if self.backdrop is not None:
            raise LevelError(f"line {it.line}: one backdrop only")
        d0, d1 = it.nums('dist', 2, required=True)
        h0, h1 = it.nums('h', 2, required=True)
        self.backdrop = (d0, d1, h0, h1, int(it.num('seed', 1)),
                         it.get('mat', 'grass'))
        if self.backdrop[5] not in MATS:
            raise LevelError(f"line {it.line}: unknown material {self.backdrop[5]!r}")

    def k_pit(self, it):
        """A hole in the ground with a floor `floor` m down (negative).
        Its rim must be covered by bowl decks or transitions: the pit
        itself has no side walls."""
        x0, z0, x1, z1 = it.rect()
        fl = f32(it.num('floor', required=True))
        if fl >= 0:
            raise LevelError(f"line {it.line}: pit floor= must be below 0")
        w = it.get('walls', '0')
        walls = set('nesw') if w == '1' else set() if w == '0' else set(w)
        if not walls <= set('nesw'):
            raise LevelError(f"line {it.line}: pit walls= is 0, 1 or sides (n e s w)")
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
            if w not in ('0', '1') and 'nesw'[i] not in walls:
                continue  # open: something else (a channel) carries on there
            (ax, az), (bx, bz) = rim[i], rim[(i + 1) % 4]
            nx, nz = bz - az, ax - bx  # outward for this winding
            for sgn in (1, -1):
                m.quad((ax, fl, az), (bx, fl, bz), (bx, 0, bz), (ax, 0, az),
                       (sgn * nx, 0, sgn * nz), side)
        m.no_ao = True  # one quad whose corners are under the bowl's walls
        self.add_mesh(m, lod=True)
        self.pits.append(dict(rect=(x0, z0, x1, z1), floor=fl, walls=walls, mesh=m,
                              side=side, line=it.line,
                              gaps={'n': [], 'e': [], 's': [], 'w': []}))

    def k_lift(self, it):
        x0, z0, x1, z1 = it.rect()
        self.lifts.append((x0, z0, x1, z1, it.get('spawn', required=True),
                           it.line, int(it.num('teleport', 0)) != 0))

    def k_fly(self, it):
        e = it.nums('eye', 3, required=True)
        t = it.nums('look', 3, required=True)
        self.fly.append(tuple(e) + tuple(t))

    DECAL_NORMALS = {'n': (0.0, 0.0, -1.0), 'e': (1.0, 0.0, 0.0),
                     's': (0.0, 0.0, 1.0), 'w': (-1.0, 0.0, 0.0),
                     'up': (0.0, 1.0, 0.0)}

    def k_decal(self, it):
        names = {t[0]: (t[2], t[3]) for t in gen_decals.TEXTURES}
        tex = it.get('tex', required=True)
        if tex not in names:
            raise LevelError(f"line {it.line}: unknown decal texture {tex!r}")
        mode, pal = names[tex]
        if it.has('pal'):
            pal = it.get('pal')
            if mode == 'darken' or pal not in gen_decals.PALETTES or pal in gen_decals.DARK_PALETTES:
                raise LevelError(f"line {it.line}: decal {tex}: bad pal= {pal!r}")
        if it.has('normal'):  # any surface: right is level, down along it
            face = None
            n = unit(it.nums('normal', 3))
            if math.hypot(n[0], n[2]) < 1e-3:
                raise LevelError(f"line {it.line}: decal normal= straight up: use face=up")
        else:
            face = it.get('face', 'up')
            if face not in self.DECAL_NORMALS:
                raise LevelError(f"line {it.line}: face= must be n, e, s, w or up")
            n = self.DECAL_NORMALS[face]
        c = it.nums('at', 3, required=True)
        w, h = it.nums('size', 2, required=True)
        if w <= 0 or h <= 0:
            raise LevelError(f"line {it.line}: empty decal")
        rot = math.radians(it.num('rot', 0.0))
        # as game.c draw_decals: rotation in Q14, sizes in mm
        rc, rs = round(math.cos(rot) * 16384), round(math.sin(rot) * 16384)
        hw, hh = round(w * 500), round(h * 500)
        if max(hw, hh) > 32767:
            raise LevelError(f"line {it.line}: decal too big")
        if face == 'up':  # texture right = east, down = south
            u, v = (1.0, 0.0, 0.0), (0.0, 0.0, 1.0)
        elif face is not None:  # right as seen from in front, down = -y
            u, v = (n[2], 0.0, -n[0]), (0.0, -1.0, 0.0)
        else:  # right level, as seen from in front; down along the surface
            u = unit((n[2], 0.0, -n[0]))
            v = cross(u, n)
        cr, sr = rc / 16384, rs / 16384  # turned counter-clockwise
        # (game.c draw_decals: right and normal in Q14, down = right x normal)
        ru = [u[i] * cr - v[i] * sr for i in range(3)]
        q_u = tuple(round(x * 16384) for x in ru)
        q_n = tuple(round(x * 16384) for x in n)
        u, v = ([(u[i] * cr - v[i] * sr) * hw / 1000 for i in range(3)],
                [(u[i] * sr + v[i] * cr) * hh / 1000 for i in range(3)])
        self.decals.append(dict(
            line=it.line, tex=tex, pal=pal, n=n, w=w, h=h, face=face,
            hw=hw, hh=hh, q_n=q_n, q_u=q_u,
            c=[c[i] + n[i] * DECAL_LIFT for i in range(3)], u=u, v=v))

    def k_shaft(self, it):
        top = tuple(it.nums('at', 3, required=True))
        w = it.num('w', 3.0)
        if w <= 0 or top[1] <= 0:
            raise LevelError(f"line {it.line}: shaft: w= and the top's height must be > 0")
        d = [-c for c in sun(root_dir())[0]]  # the way the light goes
        t = top[1] / -d[1]
        bottom = tuple(top[i] + d[i] * t for i in range(3))
        self.shafts.append((it.line, top, bottom, w / 2))

    def k_graffiti(self, it):
        tex = it.get('tex', required=True)
        if tex not in TEXINFO or TEXINFO[tex][5] is None:
            raise LevelError(f"line {it.line}: unknown graffiti texture {tex!r} "
                             f"(tools/gen-textures.py GRAFFITI)")
        face = it.get('face', required=True)
        if face not in 'nesw' or len(face) != 1:
            raise LevelError(f"line {it.line}: face= must be n, e, s or w")
        at = it.nums('at', 3, required=True)
        self.graffiti.append((it.line, tex, tuple(at), face))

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
            if kind in ('gap', 'reach', 'carve') and gap < 0:
                raise LevelError(f"line {line}: a {kind} challenge needs gap=")
            if kind == 'grind' and seg < 0:
                raise LevelError(f"line {line}: a grind challenge needs rail=")
            if kind in ('score', 'combo') and c['target'] <= 0:
                raise LevelError(f"line {line}: a {kind} challenge needs target=")
            self.ch_rows.append(dict(
                name=c['name'], intro=c['intro'], kind=CH_KINDS[kind],
                area=area_ids[c['area']], spawn=self.spawn_index(c['spawn'], line),
                trick=trick, gap=gap, seg=seg, target=int(c['target']),
                time=int(c['time']), clean=int(c['clean']), at=c['at']))
        self.lift_rows = [(x0, z0, x1, z1, self.spawn_index(sp, line), tele)
                          for x0, z0, x1, z1, sp, line, tele in self.lifts]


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
    for pts0, col, _, tex, sun in m.polys:
        pts = []
        for x, y, z in pts0:
            u = x if along_x else z
            pts.append((x, y + k * (u - u0), z))
        out.polys.append([pts, col, None, tex, sun])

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


def pit_side(rect, E, D):
    """The side of a pit (rect) a pipe's end E lies on, the pipe running
    away from the pit along D (n/e/s/w), or None."""
    x0, z0, x1, z1 = rect
    if abs(D[0]) > 0.95:
        if D[0] > 0 and abs(E[0] - x1) < 0.05 and z0 < E[2] < z1:
            return 'e'
        if D[0] < 0 and abs(E[0] - x0) < 0.05 and z0 < E[2] < z1:
            return 'w'
    if abs(D[2]) > 0.95:
        if D[2] > 0 and abs(E[2] - z1) < 0.05 and x0 < E[0] < x1:
            return 's'
        if D[2] < 0 and abs(E[2] - z0) < 0.05 and x0 < E[0] < x1:
            return 'n'
    return None


def ring_fill(outer, inner, c):
    """Triangles (2D) covering the convex polygon `outer` less the convex
    polygon `inner` inside it, both round the point c: per inner edge,
    the wedge from c through its ends out to the outer boundary."""
    def ang(p):
        return math.atan2(p[1] - c[1], p[0] - c[0])

    def ray_out(p):
        dx, dy = p[0] - c[0], p[1] - c[1]
        best = None
        for i in range(len(outer)):
            a, b = outer[i], outer[(i + 1) % len(outer)]
            ex, ey = b[0] - a[0], b[1] - a[1]
            den = dx * ey - dy * ex
            if abs(den) < 1e-12:
                continue
            s_ = ((a[0] - c[0]) * ey - (a[1] - c[1]) * ex) / den
            u = ((a[0] - c[0]) * dy - (a[1] - c[1]) * dx) / den
            if s_ > 0 and -1e-9 <= u <= 1 + 1e-9 and (best is None or s_ < best):
                best = s_
        return (c[0] + dx * best, c[1] + dy * best)
    pts = sorted(inner, key=ang)
    out = []
    for i in range(len(pts)):
        p, q = pts[i], pts[(i + 1) % len(pts)]
        a_p, a_q = ang(p), ang(q)
        if a_q <= a_p:
            a_q += 2 * math.pi
        chain = [ray_out(p)]
        for o in sorted(outer, key=lambda o: (ang(o) - a_p) % (2 * math.pi)):
            ao = ang(o)
            while ao <= a_p:
                ao += 2 * math.pi
            if ao < a_q:
                chain.append(o)
        chain.append(ray_out(q))
        for k in range(len(chain) - 1):
            out.append((p, chain[k], chain[k + 1]))
        out.append((p, chain[-1], q))
    return out


def tube_basis(shape):
    d, w = shape['d'], shape['w']
    v = (d[1] * w[2] - d[2] * w[1], d[2] * w[0] - d[0] * w[2], d[0] * w[1] - d[1] * w[0])
    return d, w, v


def pipe_section(shape, sides):
    """A pipe's cross-section at unit radius (pipe_mesh): (down, side)
    points, CCW seen from the start looking along the axis; with a
    floor, cut off by it."""
    half = math.pi / sides
    kv = 2.0 / (1.0 + math.cos(half))  # vertex radius / true radius
    sec = [(kv * math.cos(half + 2 * half * i), kv * math.sin(half + 2 * half * i))
           for i in range(sides)]
    fl = shape['floor']
    if fl:
        f = fl / shape['r0']
        clipped = []
        for i in range(sides):
            p, q = sec[i], sec[(i + 1) % sides]
            if p[0] <= f + 1e-9:
                clipped.append(p)
            if (p[0] - f) * (q[0] - f) < 0:
                t = (f - p[0]) / (q[0] - p[0])
                clipped.append((f, p[1] + (q[1] - p[1]) * t))
        sec = clipped
    return sec


def pipe_point(shape, t, c, scale=1.0):
    """The point at t along a pipe, at (down, side) c of its radius."""
    d, w, v = tube_basis(shape)
    o, length = shape['o'], shape['len']
    r = (shape['r0'] + (shape['r1'] - shape['r0']) * t / length) * scale
    return tuple(o[i] + d[i] * t + (w[i] * c[0] + v[i] * c[1]) * r for i in range(3))


WATER = (54, 62, 58)   # a tunnel's water strip (flat: no texture)
GRATE = (250, 240, 190)  # a grate's daylight in a tunnel's roof (lit as is)


def pipe_mesh(shape, sides, inner, outer, outside=False, capmat=None, seg=4.0,
              span=None, water=False, grates=()):
    """A pipe's inside: `sides` flat faces whose vertices are a little
    outside the true circle and middles a little inside (half each way),
    a flat face at the bottom; with a floor, the faces below it cut off
    by it. Rows of vertices every `seg` m along it (lighting, culling).
    span=(t0, t1): only that stretch (its caps only at the pipe's ends).
    water: a dark strip of water along the bottom face. grates: m along
    it, a grate's slot of daylight in the roof face there."""
    m = Mesh()
    d, w, v = tube_basis(shape)
    length = shape['len']
    half = math.pi / sides
    kv = 2.0 / (1.0 + math.cos(half))
    sec = pipe_section(shape, sides)
    t0, t1 = span if span else (0.0, length)
    nl = max(1, int(math.ceil((t1 - t0) / seg)))
    # rows of vertices: every seg m, and round each grate's slots
    slots = [(g - 0.5, g + 0.5) for g in grates]
    ts = sorted(set([t0 + (t1 - t0) * k / nl for k in range(nl + 1)] +
                    [x for sl in slots for x in sl]))

    def P(t, c, scale=1.0):
        return pipe_point(shape, t, c, scale)
    kc = kv * math.cos(half)  # the bottom and top faces' distance (unit radius)
    top = sides // 2 - 1 if sides % 2 == 0 else None  # the face along the roof
    for ta, tb in zip(ts, ts[1:]):
        r = shape['r0'] + (shape['r1'] - shape['r0']) * (ta + tb) / 2 / length
        slot = any(a <= ta + 1e-6 and tb <= b + 1e-6 for a, b in slots)
        for i in range(len(sec)):
            c0, c1 = sec[i], sec[(i + 1) % len(sec)]
            mid = ((c0[0] + c1[0]) / 2, (c0[1] + c1[1]) / 2)
            n_in = tuple(-(w[j] * mid[0] + v[j] * mid[1]) for j in range(3))
            # the bottom face: water down its middle; the roof's: a slot
            strip = None
            if water and i == len(sec) - 1 and not shape['floor']:
                strip = (0.32 / r, TexCol(WATER, None))
            elif slot and i == top:
                strip = (0.4 / r, TexCol(GRATE, None))
            if strip is None:
                m.quad(P(ta, c0), P(ta, c1), P(tb, c1), P(tb, c0), n_in, inner)
            else:
                hw, col = strip
                sg = 1.0 if c0[1] < c1[1] else -1.0
                e0, e1 = (c0[0], -sg * hw), (c0[0], sg * hw)
                for a, b, cc in ((c0, e0, inner), (e0, e1, col), (e1, c1, inner)):
                    m.quad(P(ta, a), P(ta, b), P(tb, b), P(tb, a), n_in, cc)
            if outside:
                th = 1.0 + 0.25 / shape['r0']
                m.quad(P(ta, c0, th), P(ta, c1, th), P(tb, c1, th), P(tb, c0, th),
                       tuple(-x for x in n_in), outer)
    for end, t, nd in ((0, 0.0, d), (1, length, tuple(-x for x in d))):
        if (end == 0 and t0 > 0.0) or (end == 1 and t1 < length):
            continue
        capped = shape['flags'] & (SHAPE_CAP0 if end == 0 else SHAPE_CAP1)
        if capped:
            m.poly([P(t, c) for c in sec], nd, capmat or outer)
        elif outside:
            th = 1.0 + 0.25 / shape['r0']
            for i in range(len(sec)):
                c0, c1 = sec[i], sec[(i + 1) % len(sec)]
                m.quad(P(t, c0), P(t, c1), P(t, c1, th), P(t, c0, th),
                       tuple(-x for x in nd), outer)
    return m


def chan_section(S, pr, sw, part, coarse, paved=False):
    """A channel's cross-section at a ring as [(u, y, mat of the segment
    up to it)], u along the outward side direction: part 'floor' from the
    left coping across to the right one (u signed: + left), or side 0/1
    out from its coping (berm, hill or wall, the skirt)."""
    t_, _ = sw['mat']
    y = pr['y']
    hm = t_ if paved else sw['hillmat']  # (paved: concrete up the hill)

    def side(j):
        fw, r, h = pr['w'][j], pr['r'][j], pr['h'][j]
        ext = Sweep.chan_ext(r, h)
        pts = [(fw, y, t_)]
        na = CHAN_ARC[coarse]
        thm = math.pi / 2 if h >= r else math.acos(max(-1.0, min(1.0, (r - h) / r))) if r > 0 else 0.0
        for i in range(1, na + 1):
            th = thm * i / na
            pts.append((fw + r * math.sin(th), y + r * (1 - math.cos(th)), t_))
        pts.append((fw + ext, y + h, t_))
        return pts

    if part == 'floor':
        left = [(u, yy, m) for u, yy, m in side(0)]
        right = side(1)
        # left coping .. left floor edge (u +), then the floor across to
        # the right side (u -)
        out = []
        for i in range(len(left) - 1, -1, -1):
            u, yy, _ = left[i]
            out.append((u, yy, left[i + 1][2] if i + 1 < len(left) else t_))
        for u, yy, m in right:
            out.append((-u, yy, m))
        return out
    j = part
    fw, r, h = pr['w'][j], pr['r'][j], pr['h'][j]
    wb = fw + Sweep.chan_ext(r, h) + pr['berm'][j]
    run = pr['run'][j]
    rim = wb + run
    return [(fw + Sweep.chan_ext(r, h), y + h, t_), (wb, y + h, sw['bermmat']),
            (rim, 0.0, hm if run > 0.05 else t_),
            (rim + CHAN_SKIRT, -0.03, sw['hillmat'])]


def strip_mesh(S, rings, top, side, walls, tall=0.0, batter=0.0):
    """A strip's top (quads between rings), its two sides down to its
    base (where they stand over `tall` m: all of them by default), and
    its ends. Its sides lean out `batter` m a metre down (0: upright; a
    path along a hillside: an embankment, lit, not a black wall)."""
    m = Mesh()
    secs = []
    for s in rings:
        pr = S.prof(s)
        (cx, cz), (tx, tz) = S.place(s)
        lx, lz = tz, -tx
        w, y, b = pr['w'][0], pr['y'], pr['h'][0]
        wb = w + batter * max(0.0, y - b)
        secs.append(((cx + lx * w, y, cz + lz * w), (cx - lx * w, y, cz - lz * w),
                     (cx + lx * wb, b, cz + lz * wb), (cx - lx * wb, b, cz - lz * wb),
                     (tx, tz), (lx, lz)))
    for A, B in zip(secs, secs[1:]):
        m.quad(A[0], A[1], B[1], B[0], (0.0, 1.0, 0.0), top)
        if (A[0][1] - A[2][1] + B[0][1] - B[2][1]) / 2 <= tall:
            continue
        lx, lz = A[5]
        m.quad(A[0], B[0], B[2], A[2], (lx, 0.0, lz), side)
        m.quad(A[1], B[1], B[3], A[3], (-lx, 0.0, -lz), side)
    for sec, out in ((secs[0], -1.0),
                     (secs[-1], 1.0)):  # (closed: walls or not)
        if sec[0][1] - sec[2][1] <= tall:
            continue
        tx, tz = sec[4]
        m.quad(sec[0], sec[1], sec[3], sec[2], (out * tx, 0.0, out * tz), side)
    return m


def chan_mesh(S, sw, rings, step_s, part, coarse):
    """A channel's mesh between rings (s along it; a step's s: two rings,
    before and after the drop) for one part (chan_section). A coarser
    piece takes the full section at its two end rings (where it meets a
    finer neighbour: no gap between them, whatever their levels), zipped
    to its coarse rings by triangles."""
    m = Mesh()
    secs = []
    for k, s in enumerate(rings):
        # (the full section at the piece's ends, not the channel's own)
        lvl = 0 if k in (0, len(rings) - 1) and 1e-3 < s < S.length - 1e-3 else coarse
        for after in ((False, True) if s in step_s else (True,)):
            pr = S.prof(s if after else s - 1e-4)
            (cx, cz), (tx, tz) = S.place(s)
            lx, lz = tz, -tx
            sg = -1.0 if part == 1 else 1.0
            paved = s < sw['pave'] - 1e-6
            sec = chan_section(S, pr, sw, part, lvl, paved=paved)
            secs.append((s, (tx, tz), [((cx + lx * sg * u, yy, cz + lz * sg * u), u, yy, mt)
                                       for u, yy, mt in sec], sg, None))

    def emit(quad, mt, sa, sb, ta):
        pts = []
        for q in quad:
            if not pts or max(abs(q[k] - pts[-1][k]) for k in range(3)) > 1e-4:
                pts.append(q)
        if len(pts) > 2 and max(abs(pts[0][k] - pts[-1][k]) for k in range(3)) <= 1e-4:
            pts.pop()
        if len(pts) < 3:
            return
        if abs(sb - sa) < 1e-6:
            n = (ta[0], 0.0, ta[1])  # a step's face: faces downstream
        else:
            n = poly_normal(pts)
            # toward the open air, high over the path
            (cx, cz), _ = S.place((sa + sb) / 2)
            mid = [sum(q[k] for q in pts) / len(pts) for k in range(3)]
            if (n[0] * (cx - mid[0]) + n[1] * (60.0 - mid[1]) + n[2] * (cz - mid[2])) < 0:
                n = tuple(-v for v in n)
        m.poly(pts, n, mt)

    def fractions(sec):  # how far along the section each point is, 0 .. 1
        d = [0.0]
        for p, q in zip(sec, sec[1:]):
            d.append(d[-1] + math.hypot(q[1] - p[1], q[2] - p[2]))
        return [v / d[-1] if d[-1] > 0 else 0.0 for v in d]
    for (sa, ta, A, _, _), (sb, tb, B, _, _) in zip(secs, secs[1:]):
        if len(A) == len(B):
            for i in range(len(A) - 1):
                emit((A[i][0], A[i + 1][0], B[i + 1][0], B[i][0]), A[i + 1][3], sa, sb, ta)
            continue
        # a full ring next to a coarse one: triangles, each side stepping
        # on by how far along its section it is
        fa, fb = fractions(A), fractions(B)
        i = j = 0
        while i < len(A) - 1 or j < len(B) - 1:
            if j == len(B) - 1 or (i < len(A) - 1 and fa[i + 1] <= fb[j + 1]):
                emit((A[i][0], A[i + 1][0], B[j][0]), A[i + 1][3], sa, sb, ta)
                i += 1
            else:
                emit((A[i][0], B[j + 1][0], B[j][0]), B[j + 1][3], sa, sb, ta)
                j += 1
    return m


def chan_rings(S, span, keep, level):
    """A coarser channel piece's rings: of the full one's (span), those in
    keep and enough others that the path turns (in plan plus in grade) at
    most CHAN_RING_DEG[level], runs at most CHAN_RING_MAX[level] m and a
    hill's reach changes at most CHAN_RING_SEC[level] m between two kept."""
    def dirn(s):
        (_, _), (tx, tz) = S.place(s)
        h = 0.05
        a, b = max(0.0, s - h), min(S.length, s + h)
        g = (S.prof(b)['y'] - S.prof(a)['y']) / max(1e-6, b - a)
        return math.atan2(tz, tx), math.atan(g)

    def turned(a, b):
        (ha, ga), (hb, gb) = dirn(a), dirn(b)
        dh = abs((hb - ha + math.pi) % (2 * math.pi) - math.pi)
        return math.degrees(dh + abs(gb - ga))
    def changed(a, b):
        pa, pb = S.prof(a), S.prof(b)
        return max(abs(pa['run'][j] - pb['run'][j]) for j in (0, 1))
    out = [span[0]]
    for i in range(1, len(span) - 1):
        r, nxt = span[i], span[i + 1]
        if r in keep or turned(out[-1], nxt) > CHAN_RING_DEG[level] or \
                nxt - out[-1] > CHAN_RING_MAX[level] + 1e-6 or \
                (CHAN_RING_SEC[level] and changed(out[-1], nxt) > CHAN_RING_SEC[level]):
            out.append(r)
    out.append(span[-1])
    return sorted(set(out))


def sweep_tube_mesh(S, sides, inner, rings, span, water=False, grates=()):
    """A tube sweep's inside between rings (s along it): `sides` flat
    faces as pipe_mesh; below a floor, the section's points are pulled
    up onto it (the faces there: the floor). water: a dark strip down the
    bottom face (no floor); grates: a slot of daylight in the roof."""
    m = Mesh()
    half = math.pi / sides
    kv = 2.0 / (1.0 + math.cos(half))
    sec = [(kv * math.cos(half + 2 * half * i), kv * math.sin(half + 2 * half * i))
           for i in range(sides)]
    slots = [(g - 0.5, g + 0.5) for g in grates]
    top = sides // 2 - 1 if sides % 2 == 0 else None

    def ring(s):
        o, d, dn, v, pr = S.tube_basis(s)
        r, f = pr['r'][0], pr['h'][0]
        floored = f < r - 0.01
        hc = math.sqrt(max(0.0, r * r - f * f))
        pts = []
        for c in sec:
            if floored and c[0] * r > f:
                a = (f, math.copysign(hc, c[1]))
            else:
                a = (c[0] * r, c[1] * r)
            pts.append(tuple(o[i] + dn[i] * a[0] + v[i] * a[1] for i in range(3)))
        return o, pts, floored, r
    rs = [ring(s) for s in rings]
    for k in range(len(rings) - 1):
        ta, tb = rings[k], rings[k + 1]
        (oa, A, fa, ra), (ob, B, fb, rb) = rs[k], rs[k + 1]
        slot = any(a <= ta + 1e-6 and tb <= b + 1e-6 for a, b in slots)
        r = (ra + rb) / 2
        for i in range(sides):
            j = (i + 1) % sides
            quad = (A[i], A[j], B[j], B[i])
            mid = tuple(sum(q[x] for q in quad) / 4 for x in range(3))
            ax = tuple((oa[x] + ob[x]) / 2 for x in range(3))
            n_in = tuple(ax[x] - mid[x] for x in range(3))
            strip = None
            if water and i == sides - 1 and not (fa or fb):
                strip = (0.32 / r, TexCol(WATER, None))
            elif slot and i == top:
                strip = (0.4 / r, TexCol(GRATE, None))
            if strip is None:
                m.quad(*quad, n_in, inner)
                continue
            hw, col = strip
            # across the face: its middle hw of a radius either side
            def at(P, Q, f):
                return tuple(P[x] + (Q[x] - P[x]) * f for x in range(3))
            wa = math.dist(A[i], A[j]) / r
            f0, f1 = 0.5 - hw / wa, 0.5 + hw / wa
            ea0, ea1 = at(A[i], A[j], f0), at(A[i], A[j], f1)
            eb0, eb1 = at(B[i], B[j], f0), at(B[i], B[j], f1)
            m.quad(A[i], ea0, eb0, B[i], n_in, inner)
            m.quad(ea0, ea1, eb1, eb0, n_in, col)
            m.quad(ea1, A[j], B[j], eb1, n_in, inner)
    return m


def loop_mesh(shape, F, inner, outer, stripe, n=24, edge=0.3):
    """A loop's band: n pieces round, its inner face in three strips
    across (the edges striped), its outer face one."""
    m = Mesh()
    X, o, R = shape['d'], shape['o'], shape['r0']
    width, offset = shape['width'], shape['offset']
    kv = 2.0 / (1.0 + math.cos(math.pi / n))
    dark = (40, 40, 44)

    def P(a, s_, rr):
        c = s_ + offset * a / (2 * math.pi)
        return tuple(o[i] + X[i] * c + rr * (math.sin(a) * F[i] - math.cos(a) * (1.0 if i == 1 else 0.0))
                     for i in range(3))
    across = [-width / 2, -width / 2 + edge, width / 2 - edge, width / 2]
    for k in range(n):
        a0, a1 = 2 * math.pi * k / n, 2 * math.pi * (k + 1) / n
        am = (a0 + a1) / 2
        n_in = tuple(-(math.sin(am) * F[i] - math.cos(am) * (1.0 if i == 1 else 0.0)) for i in range(3))
        for j in range(3):
            sa, sb = across[j], across[j + 1]
            col = inner if j == 1 else (stripe if k % 2 == 0 else dark)
            m.quad(P(a0, sa, R * kv), P(a0, sb, R * kv), P(a1, sb, R * kv), P(a1, sa, R * kv),
                   n_in, col)
        ro = R * kv + 0.15
        m.quad(P(a0, across[0], ro), P(a0, across[3], ro), P(a1, across[3], ro),
               P(a1, across[0], ro), tuple(-x for x in n_in), outer)
    return m


def loft_mesh(face, u0, u1, r0, r1, h0, h1, base, foot, back, top, deck, side,
              sides=True, coarse=False, step=2.0):
    """A quarter pipe whose radius and height change from the u0 end to
    the u1 end: sections every ~step m (one at each end if coarse), each
    the same number of arc pieces (so they join), quads between."""
    m = Mesh()
    span = u1 - u0
    n = 1 if coarse else max(1, int(math.ceil(span / step)))
    depth = abs(foot - back)

    def ang_of(r, h):
        return math.pi / 2 if h >= r else math.acos((r - h) / r)
    segs = max(arc_segments(r, ang_of(r, h)) for r, h in ((r0, h0), (r1, h1)))
    if coarse:
        segs = max(2, segs // 3)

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
    secs = []
    for k in range(n + 1):
        f = k / n
        r, h = r0 + (r1 - r0) * f, h0 + (h1 - h0) * f
        ang = ang_of(r, h)
        prof = [(-r * math.sin(a), r - r * math.cos(a)) for a in (ang * i / segs for i in range(segs + 1))]
        prof.append((-r, h) if h > r else prof[-1])
        secs.append((u0 + span * f, h, prof))
    for k in range(n):
        (ua, ha, pa), (ub, hb, pb) = secs[k], secs[k + 1]
        for i in range(segs + 1):
            if pa[i] == pa[i + 1] and pb[i] == pb[i + 1]:
                continue
            dw, dy = (pa[i + 1][0] - pa[i][0]) + (pb[i + 1][0] - pb[i][0]),                      (pa[i + 1][1] - pa[i][1]) + (pb[i + 1][1] - pb[i][1])
            nn = (0, -dw, dy)  # square to the profile, toward the front
            ln = math.hypot(dw, dy) or 1.0
            m.quad(W(ua, pa[i][1], pa[i][0]), W(ub, pb[i][1], pb[i][0]), W(ub, pb[i + 1][1], pb[i + 1][0]),
                   W(ua, pa[i + 1][1], pa[i + 1][0]), N(0, nn[1] / ln, nn[2] / ln), top)
        wa, wb = pa[-1][0], pb[-1][0]
        if -depth < min(wa, wb) - 1e-4:
            m.quad(W(ua, ha, wa), W(ub, hb, wb), W(ub, hb, -depth), W(ua, ha, -depth), N(0, 1, 0), deck)
        m.quad(W(ua, 0, -depth), W(ub, 0, -depth), W(ub, hb, -depth), W(ua, ha, -depth), N(0, 0, -1), side)
    if sides:
        for (u, h, prof), nu in ((secs[0], -1), (secs[-1], 1)):
            pts = prof + [(-depth, h)]
            for i in range(len(pts) - 1):
                (wa, ya), (wb, yb) = pts[i], pts[i + 1]
                if (wa, ya) == (wb, yb):
                    continue
                m.tri(W(u, 0, -depth), W(u, ya, wa), W(u, yb, wb), N(nu, 0, 0), side)
    return m


def rail_mesh(a, b, w, bar, post, posts, feet=None):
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
    for (x, y, z), foot in zip(rail_posts(a, b, posts), feet or [0.0] * posts):
        y -= th
        if y > foot:
            box_mesh(m, x - 0.05, x + 0.05, foot, y, z - 0.05, z + 0.05, post,
                     post, skip=('-y', '+y'))
    return m


def rail_posts(a, b, posts):
    """Where a rail's posts meet its bar: (x, top of the bar, z) each."""
    out = []
    for k in range(posts):
        s = 0.12 + 0.76 * (k / (posts - 1) if posts > 1 else 0.5)
        out.append(tuple(a[i] + (b[i] - a[i]) * s for i in range(3)))
    return out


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
    # Channels: no ground tile reaching inside the rim, cut in whole
    # CHAN_CUT blocks (few, big tiles; the channel's skirt, a little
    # below, covers what's left open past the rim)
    cut = set()
    for c in lv.cols:
        if c['kind'] != COL_SWEEP or c['sweep'].kind != SWEEP_CHANNEL:
            continue
        for j in range(max(0, int(math.floor(c['z0'] - gz0))), min(H, int(math.ceil(c['z1'] - gz0)))):
            for i in range(max(0, int(math.floor(c['x0'] - gx0))), min(W, int(math.ceil(c['x1'] - gx0)))):
                if (i // CHAN_CUT, j // CHAN_CUT) not in cut and c['sweep'].hole(
                        gx0 + i + 0.5, gz0 + j + 0.5, c['i0'], c['i1'], m=0.75):
                    cut.add((i // CHAN_CUT, j // CHAN_CUT))
    for bi, bj in cut:
        for j in range(bj * CHAN_CUT, min(H, (bj + 1) * CHAN_CUT)):
            for i in range(bi * CHAN_CUT, min(W, (bi + 1) * CHAN_CUT)):
                # (only where the skirt covers: not past the channel's ends)
                if any(S.hole(gx0 + i + 0.5, gz0 + j + 0.5, m=CHAN_SKIRT - 1.0) for S in lv.channels):
                    grid[j][i] = None
    holes = set(lv.holes)
    for sx0, sz0, sx1, sz1 in lv.solid_floor:
        m = 0 if (sx0, sz0, sx1, sz1) in holes else 1
        for j in range(max(0, int(math.ceil(sz0 - gz0)) + m), min(H, int(math.floor(sz1 - gz0)) - m)):
            for i in range(max(0, int(math.ceil(sx0 - gx0)) + m), min(W, int(math.floor(sx1 - gx0)) - m)):
                grid[j][i] = None
    rects = []
    # big tiles first (from the floor's corner, clipped to it): wherever
    # one is a single material through; where not, its quarters, down
    # to two chunks across
    done = set()

    def big_tile(i, j, ie, je, size):
        mat = grid[j][i]
        if mat is not None and not any((ii, jj) in done or grid[jj][ii] != mat
                                       for jj in range(j, je) for ii in range(i, ie)):
            for jj in range(j, je):
                for ii in range(i, ie):
                    done.add((ii, jj))
            rects.append((gx0 + i, gz0 + j, gx0 + ie, gz0 + je, mat))
            return
        half = size // 2
        if half < 2 * lv.chunk:
            return
        for jq in range(j, je, half):
            for iq in range(i, ie, half):
                big_tile(iq, jq, min(ie, iq + half), min(je, jq + half), half)

    for bx0, bz0, bx1, bz1, big in lv.big_floors:
        i0, j0 = int(math.ceil(bx0 - gx0)), int(math.ceil(bz0 - gz0))
        i1, j1 = min(W, int(math.floor(bx1 - gx0))), min(H, int(math.floor(bz1 - gz0)))
        for j in range(max(0, j0), j1, big):
            for i in range(max(0, i0), i1, big):
                big_tile(i, j, min(i1, i + big), min(j1, j + big), int(big))
        # what's left of it (along a road's edge, round a pit): greedy
        # rectangles, rows first, within the smallest big tiles' grid (so
        # their corners line up: fewer tiles fanned round T-junctions)
        cell = int(2 * lv.chunk)
        for j in range(max(0, j0), j1):
            for i in range(max(0, i0), i1):
                mat = grid[j][i]
                if mat is None or (i, j) in done:
                    continue
                ie = i + 1
                while ie < i1 and (ie - i0) % cell and (ie, j) not in done and grid[j][ie] == mat:
                    ie += 1
                je = j + 1
                while je < j1 and (je - j0) % cell and all(
                        (ii, je) not in done and grid[je][ii] == mat for ii in range(i, ie)):
                    je += 1
                for jj in range(j, je):
                    for ii in range(i, ie):
                        done.add((ii, jj))
                rects.append((gx0 + i, gz0 + j, gx0 + ie, gz0 + je, mat))
    ch = int(lv.chunk)
    for cj in range(0, H, ch):
        for ci in range(0, W, ch):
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


# ------------------------------------------------------------ vertex colour

class Solids:
    """Point-in-solid over the level's colliders (as park.c col_solid, no
    margin) and the ground (solid below y = 0 outside the holes)."""
    CELL = 4.0

    def __init__(self, lv, strips=True):
        """(strips=False: without the strips, thin ramps over the ground,
        which would darken the corners of what's under them, AO)"""
        self.cols, self.holes = lv.cols, lv.holes
        if not strips:
            self.cols = [c for c in lv.cols if not (
                c['kind'] == COL_SWEEP and c['sweep'].kind == SWEEP_STRIP)]
        self.open_ground = lv.open_ground
        self.grid = {}
        for k, c in enumerate(self.cols):
            for j in range(int(math.floor(c['z0'] / self.CELL)), int(math.floor(c['z1'] / self.CELL)) + 1):
                for i in range(int(math.floor(c['x0'] / self.CELL)), int(math.floor(c['x1'] / self.CELL)) + 1):
                    self.grid.setdefault((i, j), []).append(c)

    def solid(self, x, y, z):
        near = self.grid.get((int(math.floor(x / self.CELL)), int(math.floor(z / self.CELL))), ())
        tunnel = False
        if y < 0 and not self.open_ground(x, z):
            if not in_tube(near, (x, y, z)):
                return True
            tunnel = y < -0.25  # in a tunnel: only the tunnels' shells (park.c)
        for c in near:
            if tunnel and c['kind'] not in (COL_PIPE, COL_LOOP) and not (
                    c['kind'] == COL_SWEEP and c['sweep'].kind == SWEEP_TUBE):
                continue
            if col_solid(c, x, y, z):
                return True
        return False


def qp_frame(c, x, z):
    """A quarter pipe's local frame at (x, z): depth in front of the foot
    (negative: into the ramp), position along it from its x0/z0 end, and
    the base raised for that position (a ramp on a slope)."""
    d = c['dir']
    if d == DIRS['s']:
        lz, u = z - c['a'], x - c['x0']
    elif d == DIRS['n']:
        lz, u = c['a'] - z, x - c['x0']
    elif d == DIRS['e']:
        lz, u = x - c['a'], z - c['z0']
    else:
        lz, u = c['a'] - x, z - c['z0']
    return lz, u, c['y0'] + c['k'] * u


def qp_rh(c, u):
    """A quarter pipe's radius and height at u along it (a loft's
    change; held at its ends)."""
    if not c.get('loft'):
        return c['r'], c['h']
    along = c['x1'] - c['x0'] if c['dir'] in (0, 2) else c['z1'] - c['z0']
    f = max(0.0, min(1.0, u / along))
    r0, r1, h0, h1 = c['loft']
    return r0 + (r1 - r0) * f, h0 + (h1 - h0) * f


def tube_local(e, p):
    """A point in a pipe's or loop's frame (park.c tube_local): t along
    the axis, the rest q, |q|."""
    rel = [p[i] - e['o'][i] for i in range(3)]
    t = sum(rel[i] * e['d'][i] for i in range(3))
    q = [rel[i] - e['d'][i] * t for i in range(3)]
    return t, q, math.sqrt(sum(v * v for v in q))


def loop_angle(e, q):
    X = e['d']
    f = (X[2], 0.0, -X[0])
    if e['flags'] & SHAPE_FWD_NEG:
        f = tuple(-v for v in f)
    a = math.atan2(sum(q[i] * f[i] for i in range(3)), -q[1])
    return a + 2 * math.pi if a < 0 else a


def in_tube(cols, p, m=0.0):
    """p is inside a pipe or a loop (open space below the ground)."""
    for c in cols:
        if c['kind'] == COL_PIPE:
            e = c['shape']
            t, q, dd = tube_local(e, p)
            if not 0 <= t <= e['len']:
                continue
            r = e['r0'] + (e['r1'] - e['r0']) * t / e['len']
            if dd < r - m and not (e['floor'] and sum(q[i] * e['w'][i] for i in range(3)) > e['floor'] - m):
                return True
        elif c['kind'] == COL_LOOP:
            e = c['shape']
            t, q, dd = tube_local(e, p)
            if dd < e['r0'] - m and -e['width'] < t < e['offset'] + e['width']:
                return True
        elif c['kind'] == COL_SWEEP and c['sweep'].flags & SWEEP_UNDER:
            if c['sweep'].tube_inside(p, c['i0'], c['i1'], m):
                return True
    return False


# ------------------------------------------------------------------ sweeps
# A cross-section carried along a path in plan (park.c sweeps): the path
# is pieces, straight or arcs, (x, z, hx, hz, len, k, s0); the cross-
# section is given at stations (s, y, g, w[2], r[2], h[2], berm[2],
# run[2]) along it, y cubic between them (from y and its slope g), the
# rest linear. Tubes: y the axis, r[0] the radius, h[0] the axis' height
# over a flat floor (none if >= r).

class Sweep:
    def __init__(self, kind, line):
        self.kind, self.line = kind, line
        self.flags = 0
        self.pieces = []
        self.st = []

    @property
    def length(self):
        p = self.pieces[-1]
        return p[6] + p[4]

    def piece_at(self, s):
        for i, p in enumerate(self.pieces):
            if s <= p[6] + p[4] or i == len(self.pieces) - 1:
                return i
        return len(self.pieces) - 1

    def place(self, s):
        """((x, z), tangent (tx, tz)) at s along the path."""
        i = self.piece_at(s)
        x, z, hx, hz, L, k, s0 = self.pieces[i]
        u = s - s0
        if k == 0.0:
            return (x + hx * u, z + hz * u), (hx, hz)
        a = k * u
        ca, sa = math.cos(a), math.sin(a)
        tx, tz = hx * ca + hz * sa, -hx * sa + hz * ca
        cx, cz = x + hz / k, z - hx / k
        return (cx - tz / k, cz + tx / k), (tx, tz)

    def frame(self, x, z, i0=0, i1=None, ext=0.0):
        """(s, w, (tx, tz)): (x, z) in the frame of pieces i0..i1-1 (w
        to the left), or None (park.c sweep_frame)."""
        i1 = len(self.pieces) if i1 is None else i1
        for i in range(i0, i1):
            px, pz, hx, hz, L, k, s0 = self.pieces[i]
            dx, dz = x - px, z - pz
            if k == 0.0:
                u = dx * hx + dz * hz
                w = dx * hz - dz * hx
                tx, tz = hx, hz
            else:
                sg = 1.0 if k > 0 else -1.0
                R = sg / k
                cx, cz = px + hz / k, pz - hx / k
                ax, az, bx, bz = px - cx, pz - cz, x - cx, z - cz
                rho = math.hypot(bx, bz)
                if rho < 1e-3:
                    continue
                a = math.atan2(az * bx - ax * bz, ax * bx + az * bz)
                u = sg * a * R
                w = sg * (R - rho)
                ca, sa = math.cos(a), math.sin(a)
                tx, tz = hx * ca + hz * sa, -hx * sa + hz * ca
            lo = -ext if i == 0 else 0.0
            hi = L + ext if i == len(self.pieces) - 1 else L
            if lo <= u <= hi:
                return s0 + u, w, (tx, tz)
        return None

    def piece_at(self, s):
        """The index of the piece s is along."""
        for i, p in enumerate(self.pieces):
            if s < p[6] + p[4]:
                return i
        return len(self.pieces) - 1

    def station(self, s):
        lo, hi = 0, len(self.st) - 1
        while hi - lo > 1:
            mid = (lo + hi) // 2
            if self.st[mid][0] <= s:
                lo = mid
            else:
                hi = mid
        return lo

    def prof(self, s):
        """dict(y, g, dr, w, r, h, berm, run) at s (park.c sweep_prof)."""
        i = self.station(s)
        a, b = self.st[i], self.st[i + 1]
        L = b[0] - a[0]
        t = (s - a[0]) / L if L > 1e-6 else 1.0
        t = min(1.0, max(0.0, t))
        t2, t3 = t * t, t * t * t
        y = (2 * t3 - 3 * t2 + 1) * a[1] + (t3 - 2 * t2 + t) * L * a[2] + \
            (3 * t2 - 2 * t3) * b[1] + (t3 - t2) * L * b[2]
        g = ((6 * t2 - 6 * t) / L * (a[1] - b[1]) + (3 * t2 - 4 * t + 1) * a[2] +
             (3 * t2 - 2 * t) * b[2]) if L > 1e-6 else b[2]
        out = dict(y=y, g=g, dr=(b[4][0] - a[4][0]) / L if L > 1e-6 else 0.0)
        for k, name in ((3, 'w'), (4, 'r'), (5, 'h'), (6, 'berm'), (7, 'run')):
            out[name] = [a[k][j] + (b[k][j] - a[k][j]) * t for j in (0, 1)]
        return out

    # -- tubes
    def tube_basis(self, s):
        """The axis point, its direction d, down square to it (dn) and
        the side v = d x dn at s."""
        (x, z), (tx, tz) = self.place(s)
        pr = self.prof(s)
        d = unit((tx, pr['g'], tz))
        dn = unit((d[0] * d[1], d[1] * d[1] - 1.0, d[2] * d[1]))
        v = (d[1] * dn[2] - d[2] * dn[1], d[2] * dn[0] - d[0] * dn[2], d[0] * dn[1] - d[1] * dn[0])
        return (x, pr['y'], z), d, dn, v, pr

    def tube_point(self, s, c, scale=1.0):
        """The point at s along a tube at (down, side) c of its radius."""
        o, d, dn, v, pr = self.tube_basis(s)
        r = pr['r'][0] * scale
        return tuple(o[i] + (dn[i] * c[0] + v[i] * c[1]) * r for i in range(3))

    def tube_off(self, p, fr):
        s, w, (tx, tz) = fr
        pr = self.prof(s)
        a = (p[0] - tz * w, pr['y'], p[2] + tx * w)
        d = unit((tx, pr['g'], tz))
        rel = [p[i] - a[i] for i in range(3)]
        dd = sum(rel[i] * d[i] for i in range(3))
        q = [rel[i] - d[i] * dd for i in range(3)]
        dn = unit((d[0] * d[1], d[1] * d[1] - 1.0, d[2] * d[1]))
        return q, math.sqrt(sum(x * x for x in q)), dn, pr

    def tube_inside(self, p, i0=0, i1=None, m=0.0):
        fr = self.frame(p[0], p[2], i0, i1)
        if fr is None:
            return False
        q, dd, dn, pr = self.tube_off(p, fr)
        if dd >= pr['r'][0] - m:
            return False
        return pr['h'][0] >= pr['r'][0] - 0.01 or sum(q[i] * dn[i] for i in range(3)) < pr['h'][0] - m

    def tube_voxels(self, size=0.25):
        """The tube's inside as voxels (size m): {(i, j, k): s along it},
        for marching rays (under_pvs)."""
        vox = getattr(self, '_vox', None)
        if vox is not None:
            return vox
        vox = {}
        step = size * 0.5
        L = self.length
        n = int(math.ceil(L / step))
        for a in range(n + 1):
            s = L * a / n
            o, d, dn, v, pr = self.tube_basis(s)
            r, f = pr['r'][0], pr['h'][0]
            m = int(r / step)
            for i in range(-m, m + 1):
                for j in range(-m, m + 1):
                    cd, cs = i * step, j * step
                    if cd * cd + cs * cs >= r * r or (f < r - 0.01 and cd >= f):
                        continue
                    q = (o[0] + dn[0] * cd + v[0] * cs, o[1] + dn[1] * cd + v[1] * cs,
                         o[2] + dn[2] * cd + v[2] * cs)
                    key = (int(math.floor(q[0] / size)), int(math.floor(q[1] / size)),
                           int(math.floor(q[2] / size)))
                    vox.setdefault(key, s)
        self._vox = vox
        return vox

    # -- channels
    @staticmethod
    def chan_ext(r, h):
        return r if h >= r else math.sqrt(max(0.0, r * r - (r - h) ** 2))

    def chan_width(self, pr, k):
        return pr['w'][k] + self.chan_ext(pr['r'][k], pr['h'][k]) + pr['berm'][k] + pr['run'][k]

    def chan_height(self, pr, k, uw):
        fw, r, h = pr['w'][k], pr['r'][k], pr['h'][k]
        ext = self.chan_ext(r, h)
        wb = fw + ext + pr['berm'][k]
        if uw <= fw:
            return pr['y']
        if uw < fw + ext:
            dw = uw - fw
            return pr['y'] + r - math.sqrt(max(0.0, r * r - dw * dw))
        if uw <= wb or pr['run'][k] <= 0.0:
            return pr['y'] + h
        f = min(1.0, (uw - wb) / pr['run'][k])
        return pr['y'] + h - (pr['y'] + h) * f

    def solid(self, p, i0=0, i1=None):
        """park.c sweep_solid with no margin."""
        fr = self.frame(p[0], p[2], i0, i1)
        if fr is None:
            return False
        s, w, _ = fr
        if self.kind == SWEEP_TUBE:
            q, dd, dn, pr = self.tube_off(p, fr)
            if dd >= pr['r'][0] + PIPE_SHELL:
                return False
            return dd > pr['r'][0] or (pr['h'][0] < pr['r'][0] - 0.01 and
                                       sum(q[i] * dn[i] for i in range(3)) > pr['h'][0])
        pr = self.prof(s)
        if self.kind == SWEEP_STRIP:
            return abs(w) < pr['w'][0] and pr['h'][0] < p[1] < pr['y']
        k = 0 if w >= 0 else 1
        uw = abs(w)
        if uw > self.chan_width(pr, k):
            return False
        if pr['h'][k] > pr['r'][k] and uw > pr['w'][k] + pr['r'][k] and p[1] < pr['y'] + pr['h'][k]:
            return True
        return p[1] < self.chan_height(pr, k, uw)

    def hole(self, x, z, i0=0, i1=None, m=0.0):
        """Within a channel's rim (no ground there), or m beyond it."""
        if self.kind != SWEEP_CHANNEL:
            return False
        fr = self.frame(x, z, i0, i1)
        if fr is None:
            return False
        pr = self.prof(fr[0])
        return abs(fr[1]) < self.chan_width(pr, 0 if fr[1] >= 0 else 1) + m


def walk_path(x, z, hx, hz, legs):
    """Pieces (x, z, hx, hz, len, k, s0) from a start and legs (dict:
    len= for a straight, R= and turn= degrees, + left, for an arc)."""
    out, s = [], 0.0
    n = math.hypot(hx, hz)
    hx, hz = hx / n, hz / n
    for lg in legs:
        if lg.get('R'):
            L = lg['R'] * math.radians(abs(lg['turn']))
            k = (1.0 if lg['turn'] > 0 else -1.0) / lg['R']
        else:
            L, k = lg['len'], 0.0
        out.append((x, z, hx, hz, L, k, s))
        sw = Sweep(0, 0)
        sw.pieces = [out[-1]]
        (x, z), (hx, hz) = sw.place(s + L)
        s += L
    return out


def box_hole(e, p, slack=0.0):
    """In the opening a pipe's mouth makes through a pit's wall: within
    the pipe's radius (at its nearest point along it) of its axis."""
    t, q, dd = tube_local(e, p)
    t = min(max(t, 0.0), e['len'])
    return dd < e['r0'] + (e['r1'] - e['r0']) * t / e['len'] + slack


def col_solid(c, x, y, z):
    kind = c['kind']
    if not (c['x0'] < x < c['x1'] and c['z0'] < z < c['z1']):
        return False
    if kind == COL_BOX:
        if c.get('shape') and box_hole(c['shape'], (x, y, z)):
            return False  # a pit's wall: the tunnel's mouth through it
        return y < c['y1'] and (c['y0'] <= 0 or y > c['y0'])
    if kind == COL_SLOPE:
        t = {0: (c['z1'] - z) / (c['z1'] - c['z0']), 2: (z - c['z0']) / (c['z1'] - c['z0']),
             1: (x - c['x0']) / (c['x1'] - c['x0']), 3: (c['x1'] - x) / (c['x1'] - c['x0'])}[c['dir']]
        return y < c['y0'] + (c['y1'] - c['y0']) * t
    if kind == COL_QP:
        lz, u, base = qp_frame(c, x, z)
        r, h = qp_rh(c, u)
        if y >= base + h:
            return False
        dy = y - (base + r)
        if h > r and dy > 0:
            return lz < -r
        return math.hypot(dy, lz) > r
    if kind == COL_PIPE:
        e = c['shape']
        t, q, dd = tube_local(e, (x, y, z))
        if not -0.0 <= t <= e['len']:
            return bool(e['flags'] & SHAPE_CAP0 and -PIPE_SHELL < t < 0 and dd < e['r0']) or \
                bool(e['flags'] & SHAPE_CAP1 and e['len'] < t < e['len'] + PIPE_SHELL and dd < e['r1'])
        r = e['r0'] + (e['r1'] - e['r0']) * t / e['len']
        if dd > r + PIPE_SHELL:
            return False
        if e['floor'] and sum(q[i] * e['w'][i] for i in range(3)) > e['floor']:
            return True
        return dd > r
    if kind == COL_LOOP:
        e = c['shape']
        t, q, dd = tube_local(e, (x, y, z))
        if not e['r0'] < dd < e['r0'] + 0.3:
            return False
        mid = e['offset'] * loop_angle(e, q) / (2 * math.pi)
        return abs(t - mid) < e['width'] / 2
    if kind == COL_SWEEP:
        return c['sweep'].solid((x, y, z), c['i0'], c['i1'])
    if kind == COL_CORNER:
        dx, dz = x - c['a'], z - c['b']
        quad = (1 if dz <= 0 else 2) if dx >= 0 else (4 if dz >= 0 else 8)
        if not c['dir'] & quad or y >= c['y0'] + c['h']:
            return False
        lz = c['c'] - math.hypot(dx, dz)
        if lz > 0:
            return False
        dy = y - (c['y0'] + c['r'])
        if c['h'] > c['r'] and dy > 0:
            return lz < -c['r']
        return math.hypot(dy, lz) > c['r']
    return False


def basis(n):
    a = (1.0, 0.0, 0.0) if abs(n[0]) < 0.9 else (0.0, 1.0, 0.0)
    t = (n[1] * a[2] - n[2] * a[1], n[2] * a[0] - n[0] * a[2], n[0] * a[1] - n[1] * a[0])
    lt = math.sqrt(sum(v * v for v in t))
    t = tuple(v / lt for v in t)
    b = (n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0])
    return t, b


# AO directions in a normal's frame (tangent, bitangent, normal) and their
# weights (cosine: grazing directions count less).
AO_DIRS = []
for _elev, _n in ((25, 8), (60, 4)):
    for _k in range(_n):
        _az = 2 * math.pi * (_k + 0.5 * (_elev == 60)) / _n
        _ce, _se = math.cos(math.radians(_elev)), math.sin(math.radians(_elev))
        AO_DIRS.append(((_ce * math.cos(_az), _ce * math.sin(_az), _se), _se))
AO_DIRS.append(((0.0, 0.0, 1.0), 1.0))


def occlusion(solids, p, n):
    """0 (open) .. 1 (enclosed): the weighted share of AO_DIRS blocked
    within AO_DIST of p (the near sample counts fully, the far one half)."""
    if BAKE_PREVIEW:
        return 0.0
    t, b = basis(n)
    tot = hit = 0.0
    for (u, v, w), wt in AO_DIRS:
        d = [t[i] * u + b[i] * v + n[i] * w for i in range(3)]
        tot += wt
        for k, dist in enumerate(AO_DIST):
            q = [p[i] + n[i] * 0.02 + d[i] * dist for i in range(3)]
            if solids.solid(*q):
                hit += wt * (1.0 if k == 0 else 0.5)
                break
    return hit / tot


def seg_dist(p, a, b):
    ab = [b[i] - a[i] for i in range(3)]
    L = sum(v * v for v in ab)
    t = 0.0 if L == 0 else max(0.0, min(1.0, sum((p[i] - a[i]) * ab[i] for i in range(3)) / L))
    return math.dist(p, [a[i] + ab[i] * t for i in range(3)])


def wear_at(lv, p, n):
    """0 .. 1: grind edges (within WEAR_EDGE) and a ramp's transition
    near its foot."""
    w = 0.0
    for a, b, flags, _, _ in lv.segs_near(p):
        if flags & 1:
            continue  # a coping: its wear would spread over the deck
        d = seg_dist(p, a, b)
        if d < WEAR_EDGE:
            w = max(w, 1.0 - d / WEAR_EDGE)
    for c in lv.cols_near(p):
        if c['kind'] == COL_QP:
            lz, u, base = qp_frame(c, p[0], p[2])
            along = c['x1'] - c['x0'] if c['dir'] in (0, 2) else c['z1'] - c['z0']
            if not -1e-3 <= u <= along + 1e-3:
                continue
            cr, chh = qp_rh(c, u)
            ext = cr if chh > cr else math.sqrt(cr ** 2 - (cr - chh) ** 2)
            # the riding surface (not its ends or back), near the foot
            ax = (1, 0, 0) if c['dir'] in (0, 2) else (0, 0, 1)
            if abs(sum(n[i] * ax[i] for i in range(3))) > 0.5 or n[1] < -0.1:
                continue
            depth = -lz
            if -1e-3 <= depth < ext * 0.5 and p[1] < base + chh * 0.5:
                w = max(w, 1.0 - depth / (ext * 0.5))
        elif c['kind'] == COL_CORNER:
            rho = math.hypot(p[0] - c['a'], p[2] - c['b'])
            ext = c['r'] if c['h'] > c['r'] else math.sqrt(c['r'] ** 2 - (c['r'] - c['h']) ** 2)
            depth = rho - c['c']
            if -1e-3 <= depth < ext * 0.5 and p[1] < c['y0'] + c['h'] * 0.5 and n[1] > -0.1:
                w = max(w, 1.0 - depth / (ext * 0.5))
    return w


PAINTED = {MATS[k][i] for k in ('yellow', 'red', 'blue') for i in (0, 1)}
BARE_METAL = (150, 156, 166)


def worn(col):
    """What wear turns a colour into: painted metal scrapes to bare metal,
    everything else darkens a little warmer (wheels, wax)."""
    if col in PAINTED:
        return BARE_METAL
    return (col[0] * 0.66 + 8, col[1] * 0.64 + 5, col[2] * 0.6 + 2)


def hash01(*key):
    """Deterministic pseudo-random numbers in [-1, 1] from a key."""
    h = zlib.crc32(repr(key).encode())
    return [((h >> (8 * i)) & 255) / 127.5 - 1.0 for i in range(4)]


def q565(c):
    """An RGB888 colour, rounded and clamped, as the RGB888 value of its
    RGB565 level (what the RGB565() macro keeps)."""
    r, g, b = (max(0, min(255, int(v + 0.5))) for v in c)
    return (r & 0xF8, g & 0xFC, b & 0xF8)


def unit(v):
    ln = math.sqrt(sum(x * x for x in v)) or 1.0
    return tuple(x / ln for x in v)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def thickness(pts, n):
    """A planar polygon's smaller extent within its plane."""
    t, b = basis(n)
    us = [sum(p[i] * t[i] for i in range(3)) for p in pts]
    vs = [sum(p[i] * b[i] for i in range(3)) for p in pts]
    return min(max(us) - min(us), max(vs) - min(vs))


def bake(lv, mesh, key, solids, prop=False, detail=DETAIL, band=True):
    """Colour every polygon of a mesh from its corners: ambient occlusion
    (bases, corners, under ledges), a slight random tint per surface (per
    material in this mesh) and wear (grind edges, ramp bottoms). Polygons
    no thicker than `detail` keep the corners' colours (Gouraud), others
    take their average. Props are shared between places, so they only
    darken toward their base. A wall standing on the ground is first cut
    at AO_BAND, so its darkening has a band to sit in."""
    if getattr(mesh, 'baked', False):
        return
    mesh.baked = True
    if band and not prop and not getattr(mesh, 'no_band', False):
        pts = [q for poly in mesh.polys for q in poly[0]]
        lo = [min(q[i] for q in pts) for i in range(3)]
        hi = [max(q[i] for q in pts) for i in range(3)]
        if lo[1] <= 0.0 < AO_BAND < hi[1] - AO_BAND and max(hi[0] - lo[0], hi[2] - lo[2]) > 1.0:
            mesh.split((0.0, AO_BAND, 0.0), (0.0, 1.0, 0.0),
                       which=lambda n: abs(n[1]) < 0.3)  # walls only
    cache = {}
    for poly in mesh.polys:
        pts, col = poly[0], poly[1]
        n = unit(poly_normal(pts))
        tex = poly[3]
        if not prop and tex is not None and TEXINFO[tex][4] is not None:
            # A grime variant where it's dirty (occluded or worn), and on a
            # share of the rest.
            m = tuple(sum(p[i] for p in pts) / len(pts) for i in range(3))
            occ = 0.0 if getattr(mesh, 'no_ao', False) else occlusion(solids, m, n)
            if (occ > GRIME_OCC or wear_at(lv, m, n) > 0.0 or
                    (hash01('grime', key, col)[0] + 1) / 2 < GRIME_SHARE):
                poly[3] = TEXINFO[tex][4]
        if not prop:
            hb = hash01(key, col)
            tint = [1.0 + TINT * hb[0] + TINT_HUE * hb[1 + i] for i in range(3)]
        corners = []
        for p in pts:
            ck = (p, n)
            if ck not in cache:
                if prop:
                    f = 1.0 - PROP_AO * max(0.0, 1.0 - p[1] / PROP_AO_H)
                    c = tuple(v * f for v in col)
                else:
                    occ = 0.0 if getattr(mesh, 'no_ao', False) else occlusion(solids, p, n)
                    f = 1.0 - AO_STRENGTH * occ
                    w = WEAR * wear_at(lv, p, n)
                    wc = worn(col)
                    c = tuple((col[i] * (1 - w) + wc[i] * w) * tint[i] * f for i in range(3))
                cache[ck] = c
            corners.append(cache[ck])
        cq = [q565(c) for c in corners]
        if len(set(cq)) > 1 and thickness(pts, n) <= detail:
            poly[2] = cq
            continue
        poly[2] = None
        if prop:
            poly[1] = q565([sum(c[i] for c in corners) / len(corners) for i in range(3)])
            continue
        # One colour: from the middle (the corners' occlusion and wear
        # would spread over the whole polygon).
        m = tuple(sum(p[i] for p in pts) / len(pts) for i in range(3))
        occ = 0.0 if getattr(mesh, 'no_ao', False) else occlusion(solids, m, n)
        f = 1.0 - AO_STRENGTH * occ
        w = WEAR * wear_at(lv, m, n)
        wc = worn(col)
        poly[1] = q565([(col[i] * (1 - w) + wc[i] * w) * tint[i] * f for i in range(3)])


def contact_runs(lv, solids):
    """Contact darkening along wall bases: (x, z, y, length, dir, soft)
    runs on the surface in front of every wall of a box or a quarter pipe's
    back or sides, from (x, z) along +x (walls facing n/s) or +z (e/w).
    A step of a run needs the wall there (at least CONTACT_H[1] tall) and
    the strip on a solid surface, open above it; soft where the wall is
    under CONTACT_H[0]. Runs are at most 25.5 m (stored in dm)."""
    if lv.ground == 'none':
        return []
    normals = {0: (0, -1), 1: (1, 0), 2: (0, 1), 3: (-1, 0)}
    bits = {0: SIDE_BIT['n'], 1: SIDE_BIT['e'], 2: SIDE_BIT['s'], 3: SIDE_BIT['w']}
    runs = []
    for c in lv.cols:
        if c['kind'] not in (COL_BOX, COL_QP):
            continue
        for d, (nx, nz) in normals.items():
            if not c['walls'] & bits[d] or (c['kind'] == COL_QP and c['dir'] == d):
                continue
            if nx:
                a0, a1, w = c['z0'], c['z1'], c['x1'] if nx > 0 else c['x0']
            else:
                a0, a1, w = c['x0'], c['x1'], c['z1'] if nz > 0 else c['z0']
            if a1 - a0 < CONTACT_MIN:
                continue
            y = c['y0']
            n = max(1, int(round((a1 - a0) / CONTACT_STEP)))
            step = (a1 - a0) / n
            kinds = []
            for k in range(n):
                t = a0 + (k + 0.5) * step
                px, pz = (w, t) if nx else (t, w)
                inside = (px - nx * 0.05, pz - nz * 0.05)
                if not solids.solid(inside[0], y + CONTACT_H[1], inside[1]):
                    kinds.append(None)
                    continue
                soft = 0 if solids.solid(inside[0], y + CONTACT_H[0], inside[1]) else 1
                wd = CONTACT_W[soft]
                ok = True
                for f in (0.02, wd / 2, wd - 0.02):
                    for e in (-step / 2 + 0.02, step / 2 - 0.02):
                        qx, qz = px + nx * f + (0 if nx else e), pz + nz * f + (e if nx else 0)
                        if not solids.solid(qx, y - 0.03, qz) or solids.solid(qx, y + 0.03, qz):
                            ok = False
                kinds.append(soft if ok else None)
            k = 0
            while k < n:
                if kinds[k] is None:
                    k += 1
                    continue
                j = k
                while j + 1 < n and kinds[j + 1] == kinds[k] and (j + 1 - k + 1) * step <= 25.5:
                    j += 1
                start = a0 + k * step
                x, z = (w, start) if nx else (start, w)
                runs.append((x, z, y, (j - k + 1) * step, d, kinds[k]))
                k = j + 1
    return runs


def under_light(lv, p, n, night):
    """The light at a point of a tunnel (facing n), of full daylight: a
    little everywhere, and each opening's (lv.glows) falling off with
    distance, more on surfaces facing it."""
    k = UNDER_AMB * (0.5 if night else 1.0)
    for gx, gy, gz, day, nt, rng in lv.glows:
        d = math.dist(p, (gx, gy, gz))
        if d > rng * 12:
            continue
        u = ((gx - p[0]) / max(d, 1e-6), (gy - p[1]) / max(d, 1e-6), (gz - p[2]) / max(d, 1e-6))
        face = 0.55 + 0.45 * max(0.0, sum(n[i] * u[i] for i in range(3)))
        k += (nt if night else day) * face / (1.0 + (d / rng) ** 2)
    return min(UNDER_MAX, k)


def under_bake(lv, mesh, key):
    """Bakes a tunnel piece's colours (instead of bake, light_mesh,
    night_mesh and the sun's shadows): stains and grime on the concrete
    (darker streaks down the walls, a green-black tide line low down, the
    grime texture on the lower half and here and there), then its light
    from the openings per corner (under_light), by day and by night. The
    water strip takes the same light; a grate's slots are daylight."""
    mesh.baked = mesh.lit = mesh.shadowed = True
    mesh.overlays = []
    night_out = []
    for poly in mesh.polys:
        pts, col = poly[0], poly[1]
        n = unit(poly_normal(pts))
        if tuple(col) == GRATE:
            poly[2] = None
            night_out.append((q565([v * 0.1 for v in col]), None))
            continue
        c = list(col)
        if tuple(col) != WATER:
            mid = tuple(round(sum(q[i] for q in pts) / len(pts) / 2.0) for i in range(3))
            h = hash01('stain', key, mid)
            if n[1] > 0.55:      # low down: the tide line
                c = [c[0] * 0.62, c[1] * 0.7, c[2] * 0.6]
            elif n[1] > -0.2:    # the walls: streaks
                f = 0.72 + 0.2 * (h[0] + 1) / 2
                c = [v * f for v in c]
            else:                # the roof: soot
                c = [v * 0.84 for v in c]
            tex = poly[3]
            if tex is not None and TEXINFO[tex][4] is not None and (n[1] > 0.2 or h[1] > 0.2):
                poly[3] = TEXINFO[tex][4]
        day = [q565([c[i] * under_light(lv, q, n, False) for i in range(3)]) for q in pts]
        nite = [q565([c[i] * under_light(lv, q, n, True) for i in range(3)]) for q in pts]
        flat = q565([sum(x[i] for x in day) / len(day) for i in range(3)])
        nflat = q565([sum(x[i] for x in nite) / len(nite) for i in range(3)])
        steps = (8, 4, 8)
        spread = lambda cs: any(max(x[i] for x in cs) - min(x[i] for x in cs) > steps[i] for i in range(3))
        poly[1] = flat
        poly[2] = day if spread(day) else None
        night_out.append((nflat, nite if spread(nite) else None))
    mesh.night = night_out


def light_mesh(mesh, shadows=None):
    """Bakes the sun into a level mesh's colours (as raster.c lights a face:
    ambient + the rest * max(0, n.L), per corner), so it's drawn prelit.
    Each corner is lit with its vertex normal: the polygons meeting there
    within SMOOTH_ANGLE of its own polygon averaged, so curved surfaces
    (transitions, bowls) shade smoothly across their facets while walls
    keep their edges. Corners that come out at most one RGB565 level apart
    make one colour (Gouraud wouldn't show)."""
    if getattr(mesh, 'lit', False):
        return
    mesh.lit = True
    to_sun = sun(root_dir())[0]
    normals = [unit(poly_normal(poly[0])) for poly in mesh.polys]
    at = {}
    for i, poly in enumerate(mesh.polys):
        for q in poly[0]:
            at.setdefault(q, []).append(i)
    cos_s = math.cos(math.radians(SMOOTH_ANGLE))
    for i, poly in enumerate(mesh.polys):
        n = normals[i]
        cols = poly[2] if poly[2] is not None else [poly[1]] * len(poly[0])
        out = []
        for q, c in zip(poly[0], cols):
            vn = [0.0, 0.0, 0.0]
            for j in at[q]:
                m = normals[j]
                if sum(n[k] * m[k] for k in range(3)) >= cos_s:
                    vn = [vn[k] + m[k] for k in range(3)]
            vn = unit(vn)
            l = sum(vn[k] * to_sun[k] for k in range(3))
            vis = poly[4]
            if shadows is not None and getattr(mesh, 'soft_shadow', False):
                vis *= point_vis(shadows, q, tuple(vn))
            f = light_factor(l, vis)
            out.append(q565([c[k] * f[k] for k in range(3)]))
        # Gouraud only where it shows: corners at most one RGB565 level
        # apart in every channel take their average.
        steps = (8, 4, 8)
        if any(max(c[k] for c in out) - min(c[k] for c in out) > steps[k] for k in range(3)):
            poly[2] = out
        else:
            poly[1] = q565([sum(c[k] for c in out) / len(out) for k in range(3)])
            poly[2] = None


LAMP_STEP = 0.4  # m: a lamp's light is tested for blockers this often


LAMP_AIM_SOFT = 0.25  # a floodlight's edge: lit fully from this far in front (cos)


def lamp_aim(aim, x, z, p):
    """How much of a lamp at (x, z) aimed `aim` (level, unit; None: all
    round) reaches p: all in front of it and right under it, none behind,
    eased over LAMP_AIM_SOFT round the side. (The bake only: the rider is
    lit all round, game.c lamp_share.)"""
    if aim is None:
        return 1.0
    dx, dz = p[0] - x, p[2] - z
    d = math.hypot(dx, dz)
    if d < 0.3:
        return 1.0
    c = (dx * aim[0] + dz * aim[1]) / d
    return max(0.0, min(1.0, (c + LAMP_AIM_SOFT) / (2 * LAMP_AIM_SOFT)))


def mast_mesh(m, x, z, b, top, c, light, hood=True, pole=True):
    """A lamp mast: a three-sided pole from b to top, a light panel (0.6 m
    square) facing down at the top under a four-sided hood (6 + 2 + 4
    triangles; its far versions: without the hood, then the panel alone,
    a light at night)."""
    r = 0.09
    ring = [(x + r * math.cos(a), z + r * math.sin(a))
            for a in (math.radians(90 + 120 * k) for k in range(3))]
    for k in range(3 if pole else 0):
        (ax, az), (bx, bz) = ring[k], ring[(k + 1) % 3]
        n = (az - bz, 0.0, bx - ax)  # (counter-clockwise ring: outward)
        if sum(n[i] * ((ax + bx) / 2 - x, 0, (az + bz) / 2 - z)[i] for i in range(3)) < 0:
            n = tuple(-v for v in n)
        m.quad((ax, b, az), (bx, b, bz), (bx, top, bz), (ax, top, az), n, c)
    h = 0.3
    sq = [(x - h, z - h), (x + h, z - h), (x + h, z + h), (x - h, z + h)]
    m.quad(*[(px, top, pz) for px, pz in sq], (0.0, -1.0, 0.0), light)
    if hood:
        apex = (x, top + 0.25, z)
        for k in range(4):
            (ax, az), (bx, bz) = sq[k], sq[(k + 1) % 4]
            mx, mz = (ax + bx) / 2 - x, (az + bz) / 2 - z
            m.tri((ax, top, az), (bx, top, bz), apex, (mx, 0.6, mz), c)


def lamp_dims(it):
    """A `lamp` item's foot (base=, y) and pole top (h= over the foot; its
    head is the 0.2 m above, its light just under the head)."""
    b = it.num('base', 0.0)
    h = it.num('h', 4.2)
    if h < 1.0:
        raise LevelError(f"line {it.line}: lamp: h= must be >= 1")
    return b, b + h


class NightLight:
    """The night's light at a point (tuning.h NIGHT_*, LAMP_*): ambient,
    the moon, and each lamp in range that the point can see."""

    def __init__(self, lv, solids):
        self.nt = night(root_dir())
        self.solids = solids
        self.lamps = lv.lamps
        self.cell = {}
        # the farthest any lamp reaches (what a bake stage must read round it)
        self.reach = max([self.nt['lamp_range']] + [lp[3] for lp in self.lamps])
        for i, (x, _, z, r, _) in enumerate(self.lamps):
            for j in range(int(math.floor((z - r) / 8)), int(math.floor((z + r) / 8)) + 1):
                for k in range(int(math.floor((x - r) / 8)), int(math.floor((x + r) / 8)) + 1):
                    self.cell.setdefault((k, j), []).append(i)
        self.cache = {}

    def lamp_vis(self, i, p, n):
        """Whether point p (normal n) sees lamp i: nothing solid on the
        way (but the lamp's own pole)."""
        key = (i, p, n)  # (n too: it moves the ray's start; by p alone the
        # first normal seen there won, so the result hung on the order)
        if BAKE_PREVIEW:
            return True
        if key in self.cache:
            return self.cache[key]
        x, ly, z, _, _ = self.lamps[i]
        q0 = tuple(p[k] + n[k] * 0.05 for k in range(3))
        q1 = (x, ly, z)
        d = math.dist(q0, q1)
        steps = int(d / LAMP_STEP)
        ok = True
        for s in range(1, steps):
            f = s / steps
            q = tuple(q0[k] + (q1[k] - q0[k]) * f for k in range(3))
            if math.hypot(q[0] - x, q[2] - z) < 0.25:
                break  # at the pole: past what could block
            if self.solids.solid(*q):
                ok = False
                break
        self.cache[key] = ok
        return ok

    def lamp_share(self, p):
        """The lamps' light at p (sum of w(d) of those in range), at
        most 1: what lights a prop at run time (lvl_inst_t.lamp)."""
        share = 0.0
        for x, ly, z, R, aim in self.lamps:
            d = math.dist(p, (x, ly, z))
            if d < R:
                share += (1.0 - (d / R) ** 2) ** 2 * lamp_aim(aim, x, z, p)
        return min(1.0, share)

    def factor(self, p, n):
        nt = self.nt
        f = [nt['amb'] * c for c in nt['amb_rgb']]
        m = max(0.0, sum(n[k] * nt['moon'][k] for k in range(3)))
        for c in range(3):
            f[c] += nt['moon_k'] * nt['moon_rgb'][c] * m
        for i in self.cell.get((int(math.floor(p[0] / 8)), int(math.floor(p[2] / 8))), ()):
            x, ly, z, R, aim = self.lamps[i]
            l = (x - p[0], ly - p[1], z - p[2])
            d = math.sqrt(sum(v * v for v in l))
            if d >= R or d < 1e-6:
                continue
            cos = sum(n[k] * l[k] for k in range(3)) / d
            if cos <= 0.0:
                continue
            w = (1.0 - (d / R) ** 2) ** 2 * lamp_aim(aim, x, z, p)
            if w <= 0.0 or not self.lamp_vis(i, p, n):
                continue
            for c in range(3):
                f[c] += nt['lamp_k'] * nt['lamp_rgb'][c] * w * cos
        return f


def night_mesh(mesh, light):
    """Bakes the night (NightLight) into mesh.night, from its colours as
    they are before light_mesh (occlusion, tint, wear): per polygon its
    flat colour and corner colours (None: flat), as light_mesh does the
    sun. A lamp's head lights up."""
    if getattr(mesh, 'night', None) is not None:
        return
    normals = [unit(poly_normal(poly[0])) for poly in mesh.polys]
    at = {}
    for i, poly in enumerate(mesh.polys):
        for q in poly[0]:
            at.setdefault(q, []).append(i)
    cos_s = math.cos(math.radians(SMOOTH_ANGLE))
    head = getattr(mesh, 'lamp_head', None)
    out_all = []
    for i, poly in enumerate(mesh.polys):
        if head is not None and min(q[1] for q in poly[0]) >= head[2] - 0.01:
            out_all.append((light.nt['head'], None))
            continue
        n = normals[i]
        cols = poly[2] if poly[2] is not None else [poly[1]] * len(poly[0])
        out = []
        for q, c in zip(poly[0], cols):
            vn = [0.0, 0.0, 0.0]
            for j in at[q]:
                m = normals[j]
                if sum(n[k] * m[k] for k in range(3)) >= cos_s:
                    vn = [vn[k] + m[k] for k in range(3)]
            vn = tuple(unit(vn))
            f = light.factor(q, vn)
            out.append(q565([c[k] * f[k] for k in range(3)]))
        steps = (8, 4, 8)
        if any(max(c[k] for c in out) - min(c[k] for c in out) > steps[k] for k in range(3)):
            flat = q565([sum(c[k] for c in out) / len(out) for k in range(3)])
            out_all.append((flat, out))
        else:
            out_all.append((q565([sum(c[k] for c in out) / len(out) for k in range(3)]), None))
    mesh.night = out_all


# ------------------------------------------------------------- sun shadows
#
# The sun's shadows are baked: every level polygon facing the sun is cut
# along the outlines of the shadows falling on it, and each piece gets how
# much of the sun reaches it (Mesh poly[4], used by light_mesh). Casters
# are convex point sets (Level.add_casters: the solid under each upward
# face of a box, slope, ramp, bowl or stairs, boxes for lamps and rails,
# hulls for the parts of trees, bushes and signs). A caster's shadow on a
# plane is its part on the sun's side of the plane, projected along the
# sun onto it: a convex polygon, exact for a convex caster.
SHADOW_MIN_AREA = 0.01  # m^2: shadows overlapping a polygon less are ignored
SHADOW_CELL = 4.0       # m: caster grid
SHADOW_LOW = -16.0      # m: lowest receiver (shadows are swept down to it)
SHADOW_KINDS = ('box', 'building', 'slope', 'stairs', 'qp', 'loft', 'corner', 'pit',
                'lamp', 'rail', 'bench', 'tree', 'bush', 'sign')
SHADOW_DARK_TILE = 36.0  # m^2: ground tiles this big wholly in shadow are baked
SHADOW_SPLIT_MIN = 1.5  # m: polygons thinner than this aren't cut: they
                        # take the share of them in sun


def hull2d(pts):
    """Convex hull, counter-clockwise, of 2D points (monotone chain)."""
    pts = sorted(set(pts))
    if len(pts) < 3:
        return pts

    def half(seq):
        h = []
        for p in seq:
            while len(h) >= 2 and ((h[-1][0] - h[-2][0]) * (p[1] - h[-2][1]) -
                                   (h[-1][1] - h[-2][1]) * (p[0] - h[-2][0])) <= 0:
                h.pop()
            h.append(p)
        return h
    lo, hi = half(pts), half(pts[::-1])
    return lo[:-1] + hi[:-1]


def area2d(poly):
    return 0.5 * sum(poly[i][0] * poly[(i + 1) % len(poly)][1] -
                     poly[(i + 1) % len(poly)][0] * poly[i][1] for i in range(len(poly)))


def clip2d(poly, clip):
    """poly (convex) clipped to the convex counter-clockwise polygon clip."""
    out = poly
    for i in range(len(clip)):
        if not out:
            break
        a, b = clip[i], clip[(i + 1) % len(clip)]
        inp, out = out, []
        side = [(b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]) for p in inp]
        for j in range(len(inp)):
            p, q, dp, dq = inp[j], inp[(j + 1) % len(inp)], side[j], side[(j + 1) % len(inp)]
            if dp >= 0:
                out.append(p)
            if (dp > 0 > dq) or (dp < 0 < dq):
                t = dp / (dp - dq)
                out.append((p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t))
    return out


class Shadows:
    """Shadows of a level's casters on the planes of its polygons."""

    def __init__(self, lv):
        self.to_sun = sun(root_dir())[0]
        self.casters = [] if BAKE_PREVIEW else lv.casters
        self.grid = {}
        L = self.to_sun
        for k, (pts, *_) in enumerate(self.casters):
            sw = [(q[0] - L[0] * (q[1] - SHADOW_LOW) / L[1], q[2] - L[2] * (q[1] - SHADOW_LOW) / L[1])
                  for q in pts] + [(q[0], q[2]) for q in pts]
            i0, i1 = (int(math.floor(f(p[0] for p in sw) / SHADOW_CELL)) for f in (min, max))
            j0, j1 = (int(math.floor(f(p[1] for p in sw) / SHADOW_CELL)) for f in (min, max))
            for j in range(j0, j1 + 1):
                for i in range(i0, i1 + 1):
                    self.grid.setdefault((i, j), []).append(k)
        self.cache = {}
        self.pcache = {}
        self.dark_tiles = []  # ground tiles baked in shadow (x0, z0, x1, z1)
        # casters whose shadow on the ground (y = 0) is a shadow decal
        # (ground_shadow_decals): the ground's overlays and dark tiles
        # leave them out
        self.ground_skip = set()
        self.stats = dict(receivers=0, split=0, pieces=0, shadowed=0, overlays=0)

    def near(self, pts):
        i0 = int(math.floor(min(q[0] for q in pts) / SHADOW_CELL))
        i1 = int(math.floor(max(q[0] for q in pts) / SHADOW_CELL))
        j0 = int(math.floor(min(q[2] for q in pts) / SHADOW_CELL))
        j1 = int(math.floor(max(q[2] for q in pts) / SHADOW_CELL))
        found = set()
        for j in range(j0, j1 + 1):
            for i in range(i0, i1 + 1):
                found.update(self.grid.get((i, j), ()))
        return sorted(found)

    @staticmethod
    def plane_key(pts):
        n = unit(poly_normal(pts))
        n = tuple(round(v, 5) + 0.0 for v in n)
        d = round(sum(n[i] * pts[0][i] for i in range(3)), 4) + 0.0
        return n, d

    def shadow(self, k, key):
        """Caster k's shadow on the plane `key`, as points in the plane's
        basis (counter-clockwise), or None."""
        ck = (k, key)
        if ck in self.cache:
            return self.cache[ck]
        n, d = key
        L = self.to_sun
        ln = sum(L[i] * n[i] for i in range(3))
        pts = self.casters[k][0]
        dist = [sum(q[i] * n[i] for i in range(3)) - d for q in pts]
        res = None
        if max(dist) > 1e-4 and ln > 1e-6:
            # the caster's part on the sun's side: its points there, and
            # where any two of them on either side cross the plane
            keep = [q for q, e in zip(pts, dist) if e >= 0]
            for i in range(len(pts)):
                for j in range(i + 1, len(pts)):
                    if (dist[i] > 0 > dist[j]) or (dist[i] < 0 < dist[j]):
                        t = dist[i] / (dist[i] - dist[j])
                        keep.append(tuple(pts[i][c] + (pts[j][c] - pts[i][c]) * t for c in range(3)))
            t, b = basis(n)
            p0 = tuple(n[i] * d for i in range(3))
            flat = []
            for q, e in zip(keep, [sum(q[i] * n[i] for i in range(3)) - d for q in keep]):
                e = max(0.0, e)
                pr = [q[i] - L[i] * e / ln - p0[i] for i in range(3)]
                flat.append((round(sum(pr[i] * t[i] for i in range(3)), 6),
                             round(sum(pr[i] * b[i] for i in range(3)), 6)))
            h = hull2d(flat)
            if len(h) >= 3 and area2d(h) > 1e-4:
                res = h
        self.cache[ck] = res
        return res

    def split_poly(self, pts, skip=()):
        """[(points, sun)]: the polygon cut along the shadows on it (of
        the casters not in skip)."""
        n = unit(poly_normal(pts))
        L = self.to_sun
        if sum(n[i] * L[i] for i in range(3)) <= 1e-3:
            return [(pts, 1.0)]  # facing away: no direct light anyway
        self.stats['receivers'] += 1
        key = self.plane_key(pts)
        kn, kd = key
        t, b = basis(kn)
        p0 = tuple(kn[i] * kd for i in range(3))

        def flat(q):
            pr = [q[i] - p0[i] for i in range(3)]
            return (sum(pr[i] * t[i] for i in range(3)), sum(pr[i] * b[i] for i in range(3)))
        pieces = [(list(pts), 1.0)]
        # Small polygons aren't cut: they take the share of them in sun.
        small = thickness(pts, n) < SHADOW_SPLIT_MIN
        for k in self.near(pts):
            if k in skip:
                continue
            S = self.shadow(k, key)
            if S is None:
                continue
            opacity = self.casters[k][1]
            out = []
            for q, vis in pieces:
                if vis <= 0.0:
                    out.append((q, vis))
                    continue
                q2 = [flat(v) for v in q]
                inter = clip2d(q2, S)
                ia = area2d(inter) if len(inter) >= 3 else 0.0
                if ia < SHADOW_MIN_AREA:
                    out.append((q, vis))
                    continue
                newvis = vis * (1.0 - opacity)
                if ia >= area2d(q2) - 1e-6:
                    out.append((q, newvis))
                    continue
                if small:
                    out.append((q, vis * (1.0 - opacity * ia / area2d(q2))))
                    continue
                # cut along each edge of S that crosses the piece
                rest = q
                for i in range(len(S)):
                    a, c = S[i], S[(i + 1) % len(S)]
                    e = (c[1] - a[1], -(c[0] - a[0]))  # outward (counter-clockwise S)
                    P = tuple(p0[j] + t[j] * a[0] + b[j] * a[1] for j in range(3))
                    N = tuple(t[j] * e[0] + b[j] * e[1] for j in range(3))
                    outside, inside = cut_poly(rest, P, N)
                    if outside is not None and inside is not None:
                        out.append((outside, vis))
                        rest = inside
                    elif inside is None:
                        rest = None
                        out.append((outside, vis))
                        break
                if rest is not None:
                    out.append((rest, newvis))
            pieces = out
        if len(pieces) > 1:
            self.stats['split'] += 1
        self.stats['pieces'] += len(pieces)
        self.stats['shadowed'] += sum(1 for _, v in pieces if v < 1.0)
        return pieces


def point_vis(shadows, p, n):
    """How much of the sun reaches point p on a surface of normal n."""
    key = (p, n)
    if key in shadows.pcache:
        return shadows.pcache[key]
    L = shadows.to_sun
    q0 = tuple(p[i] + n[i] * 0.03 for i in range(3))
    t, b = basis(L)
    vis = 1.0
    if sum(n[i] * L[i] for i in range(3)) > 1e-3:
        for k in shadows.near([q0]):
            pts, opacity = shadows.casters[k][:2]
            dist = [sum((q[i] - q0[i]) * L[i] for i in range(3)) for q in pts]
            if max(dist) <= 1e-4:
                continue
            keep = [q for q, e in zip(pts, dist) if e >= 0]
            for i in range(len(pts)):
                for j in range(i + 1, len(pts)):
                    if (dist[i] > 0 > dist[j]) or (dist[i] < 0 < dist[j]):
                        tt = dist[i] / (dist[i] - dist[j])
                        keep.append(tuple(pts[i][c] + (pts[j][c] - pts[i][c]) * tt for c in range(3)))
            flat = [(sum((q[i] - q0[i]) * t[i] for i in range(3)),
                     sum((q[i] - q0[i]) * b[i] for i in range(3))) for q in keep]
            h = hull2d(flat)
            if len(h) < 3:
                continue
            if all((h[(i + 1) % len(h)][0] - h[i][0]) * (-h[i][1]) -
                   (h[(i + 1) % len(h)][1] - h[i][1]) * (-h[i][0]) > 1e-9 for i in range(len(h))):
                vis *= 1.0 - opacity
                if vis <= 0.0:
                    break
    shadows.pcache[key] = vis
    return vis


def merge_pieces(polys, n):
    """Joins neighbouring pieces (same origin and sun) whose union is
    convex, greedily: undoes cuts that turned out not to separate light
    from shadow."""
    changed = True
    while changed:
        changed = False
        edges = {}
        for i, (pts, tag) in enumerate(polys):
            if pts is None:
                continue
            for k in range(len(pts)):
                edges[(pts[k], pts[(k + 1) % len(pts)])] = i
        for i in range(len(polys)):
            P, tag = polys[i]
            if P is None:
                continue
            for ia in range(len(P)):
                a, b = P[ia], P[(ia + 1) % len(P)]
                j = edges.get((b, a))
                if j is None or j == i or polys[j][0] is None or polys[j][1] != tag:
                    continue
                Q = polys[j][0]
                jb = Q.index(b)
                rp = P[ia + 1:] + P[:ia + 1]          # b ... a
                rq = Q[jb:] + Q[:jb]                  # b, a, ... (back to b)
                m = rp + rq[2:]
                ok = True
                for k in range(len(m)):
                    u, v, w = m[k - 1], m[k], m[(k + 1) % len(m)]
                    c = tri_area2(u, v, w)
                    if sum(c[x] * n[x] for x in range(3)) < -1e-9:
                        ok = False
                        break
                if not ok or len(m) > 12:
                    continue
                polys[i] = (m, tag)
                polys[j] = (None, tag)
                changed = True
                break
    return [(p, t) for p, t in polys if p is not None]


def cut_poly(pts, P, N):
    """A convex polygon cut by the plane through P with normal N: (the part
    on N's side, the rest), either None if empty (as Mesh.split: crossing
    points from the edge's ends in a fixed order)."""
    d = [sum((q[i] - P[i]) * N[i] for i in range(3)) for q in pts]
    if all(x >= -1e-9 for x in d):
        return pts, None
    if all(x <= 1e-9 for x in d):
        return None, pts
    pos, neg = [], []
    for i in range(len(pts)):
        k = (i + 1) % len(pts)
        a, b, da, db = pts[i], pts[k], d[i], d[k]
        if da >= 0:
            pos.append(a)
        if da <= 0:
            neg.append(a)
        if (da > 0 > db) or (da < 0 < db):
            (p, dp), (q, dq) = sorted(((a, da), (b, db)))
            tt = dp / (dp - dq)
            x = tuple(p[j] + (q[j] - p[j]) * tt for j in range(3))
            pos.append(x)
            neg.append(x)
    return (pos if len(pos) >= 3 else None), (neg if len(neg) >= 3 else None)


def shadow_split(mesh, shadows, soft=False):
    """Bakes the shadows falling on a mesh's polygons (once per mesh): a
    polygon wholly in one shadow, or thinner than SHADOW_SPLIT_MIN, takes
    the share of it the sun reaches (poly[4], light_mesh). A bigger one
    that's partly in shadow stays lit, and the shadowed parts become
    overlays (mesh.overlays: (points, sun)), drawn over it as darkening
    polygons (raster.h, prelit 2): its outline stays exact without
    cutting the surface up. Soft meshes (curved ramps and bowls, far
    versions) get the sun per corner instead (light_mesh)."""
    if getattr(mesh, 'shadowed', False):
        return
    mesh.shadowed = True
    mesh.overlays = []
    if soft or getattr(mesh, 'soft_shadow', False):
        mesh.soft_shadow = True
        return
    if getattr(mesh, 'floor', False):
        # The ground's shadows are ground_overlays, but for tiles wholly
        # in shadow, baked (lv.dark_tiles: the overlays leave them out).
        for poly in mesh.polys:
            xs, zs = [q[0] for q in poly[0]], [q[2] for q in poly[0]]
            if (max(xs) - min(xs)) * (max(zs) - min(zs)) < SHADOW_DARK_TILE:
                continue
            pieces = shadows.split_poly(poly[0], shadows.ground_skip)
            if len(pieces) == 1 and pieces[0][1] < 1.0:
                poly[4] *= pieces[0][1]
                shadows.dark_tiles.append((min(xs), min(zs), max(xs), max(zs)))
        return
    for poly in mesh.polys:
        pieces = shadows.split_poly(poly[0])
        if len(pieces) == 1:
            poly[4] *= pieces[0][1]
            continue
        n = unit(poly_normal(poly[0]))
        dark = merge_pieces([(list(q), v) for q, v in pieces if v < 1.0], n)
        for q, v in dark:
            area2 = math.sqrt(sum(c * c for c in poly_normal(q)))
            per = sum(math.dist(q[i], q[(i + 1) % len(q)]) for i in range(len(q)))
            if area2 >= 2e-4 * per:  # not a sliver (under 0.1 mm across)
                mesh.overlays.append((q, poly[4] * v, n))
    shadows.stats['overlays'] += len(mesh.overlays)


def subtract2d(A, P):
    """The parts of convex A outside convex counter-clockwise P, as convex
    pieces."""
    out, rest = [], A
    for i in range(len(P)):
        a, b = P[i], P[(i + 1) % len(P)]
        side = [(b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]) for p in rest]
        if all(x >= -1e-9 for x in side):
            continue
        if all(x <= 1e-9 for x in side):
            return out + [rest]
        pos, neg = [], []
        for j in range(len(rest)):
            p, q, dp, dq = rest[j], rest[(j + 1) % len(rest)], side[j], side[(j + 1) % len(rest)]
            if dp >= 0:
                pos.append(p)
            if dp <= 0:
                neg.append(p)
            if (dp > 0 > dq) or (dp < 0 < dq):
                t = dp / (dp - dq)
                x = (p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t)
                pos.append(x)
                neg.append(x)
        if len(neg) >= 3:
            out.append(neg)
        if len(pos) < 3:
            return out
        rest = pos
    return out  # rest is inside P


# Shadow decals: the ground shadows of small casters (props, boxes,
# ramps...) as one textured quad each (game.c draw_shadow_decals: a shade
# decal, raster.h), drawn whatever the draw distance; the big casters'
# (buildings, pits, anything longer or wider than SHADOW_DECAL_MAX) stay
# ground overlays and baked tiles.
SHADOW_DECAL_BIG = ('building', 'pit')
SHADOW_DECAL_MAX = 12.0   # m: the longest small caster's ground shadow
SHADOW_DECAL_TEXEL = 0.3  # m: texels about this big (8 .. 32 a side)
SHADOW_DECAL_SS = 4       # samples a texel side, for its coverage
SHADOW_DECAL_PAD = 0.15   # m: round the shadow


def poly_spans(P, v):
    """The u interval where convex polygon P ((u, v) points) crosses row
    v, or None."""
    lo, hi = None, None
    n = len(P)
    for i in range(n):
        (u0, v0), (u1, v1) = P[i], P[(i + 1) % n]
        if (v0 <= v < v1) or (v1 <= v < v0):
            u = u0 + (u1 - u0) * (v - v0) / (v1 - v0)
            lo = u if lo is None or u < lo else lo
            hi = u if hi is None or u > hi else hi
    return None if lo is None else (lo, hi)


def ground_shadow_decals(lv, shadows, solids):
    """[(centre, hw, hh, (rc, rs), w_log2, h_log2, texels)]: each small
    caster group's (an item's) shadow on the ground at y = 0, in a rectangle
    along the sun (texture right: the way the shadow points, down: across
    it), 4-bit coverage (15: its full shadow, 0: none). Texels where the
    ground isn't there (something solid on it, a hole) or a big caster's
    shadow already is are 0. Adds the groups' casters to
    shadows.ground_skip."""
    if lv.ground == 'none':
        return []
    key = ((0.0, 1.0, 0.0), 0.0)
    t, b = basis(key[0])
    L = shadows.to_sun
    ln = math.hypot(L[0], L[2])
    ux, uz = -L[0] / ln, -L[2] / ln  # along the shadow
    vx, vz = -uz, ux

    def uvw(p2):  # plane basis -> (u, v)
        x = p2[0] * t[0] + p2[1] * b[0]
        z = p2[0] * t[2] + p2[1] * b[2]
        return (x * ux + z * uz, x * vx + z * vz)
    groups = {}
    for k, c in enumerate(shadows.casters):
        if c[2] not in SHADOW_DECAL_BIG:
            groups.setdefault(c[3], []).append(k)
    out = []
    for g in sorted(groups):
        polys = []
        for k in groups[g]:
            S = shadows.shadow(k, key)
            if S is not None:
                polys.append(([uvw(q) for q in S], shadows.casters[k][1]))
        if not polys:
            continue
        us = [q[0] for P, _ in polys for q in P]
        vs = [q[1] for P, _ in polys for q in P]
        u0, u1 = min(us) - SHADOW_DECAL_PAD, max(us) + SHADOW_DECAL_PAD
        v0, v1 = min(vs) - SHADOW_DECAL_PAD, max(vs) + SHADOW_DECAL_PAD
        if max(u1 - u0, v1 - v0) > SHADOW_DECAL_MAX:
            continue  # big: overlays
        shadows.ground_skip.update(groups[g])

        def size_log2(length):
            n = 3
            while n < 5 and (1 << n) * SHADOW_DECAL_TEXEL < length:
                n += 1
            return n
        wl, hl = size_log2(u1 - u0), size_log2(v1 - v0)
        w, h = 1 << wl, 1 << hl
        cu, cv = (u0 + u1) / 2, (v0 + v1) / 2
        # big casters' shadows here: already dark
        corners = [(cu + su * (u1 - u0) / 2, cv + sv * (v1 - v0) / 2)
                   for su in (-1, 1) for sv in (-1, 1)]
        world = [(a * ux + c * vx, 0.0, a * uz + c * vz) for a, c in corners]
        big = []
        for k in shadows.near(world):
            if shadows.casters[k][2] in SHADOW_DECAL_BIG:
                S = shadows.shadow(k, key)
                if S is not None:
                    big.append([uvw(q) for q in S])
        ss = SHADOW_DECAL_SS
        du, dv = (u1 - u0) / w, (v1 - v0) / h
        tex = []
        for j in range(h):
            row = [0.0] * (w * ss)
            for sj in range(ss):
                v = v0 + (j + (sj + 0.5) / ss) * dv
                spans = [(poly_spans(P, v), op) for P, op in polys]
                spans = [(sp, op) for sp, op in spans if sp is not None]
                bigs = [sp for sp in (poly_spans(P, v) for P in big) if sp is not None]
                if not spans:
                    continue
                for i in range(w * ss):
                    u = u0 + (i + 0.5) / ss * du
                    if any(lo <= u <= hi for lo, hi in bigs):
                        continue
                    light = 1.0
                    for (lo, hi), op in spans:
                        if lo <= u <= hi:
                            light *= 1.0 - op
                    row[i] += 1.0 - light
            for i in range(w):
                cov = sum(row[i * ss:(i + 1) * ss]) / (ss * ss)
                if cov > 0.0:
                    # the ground there? (texel middle)
                    u, v = u0 + (i + 0.5) * du, v0 + (j + 0.5) * dv
                    x, z = u * ux + v * vx, u * uz + v * vz
                    if solids.solid(x, 0.03, z) or lv.open_ground(x, z):
                        cov = 0.0
                tex.append(max(0, min(15, int(cov * 15 + 0.5))))
        if not any(tex):
            continue
        texels = []
        for j in range(h):
            r = tex[j * w:(j + 1) * w]
            texels += [r[i] | (r[i + 1] << 4) for i in range(0, w, 2)]
        c = (cu * ux + cv * vx, DECAL_LIFT, cu * uz + cv * vz)
        out.append((c, (u1 - u0) / 2, (v1 - v0) / 2,
                    (ux, -uz), wl, hl, bytes(texels)))
    return out


def prop_sun(lv, shadows):
    """Per prop (lv.props order): the share of the sun reaching it, at
    three heights up its middle, its own shadow left out."""
    L = shadows.to_sun
    t, b = basis(L)
    out = []
    for idx, (name, x, y, z, yaw, _) in enumerate(lv.props):
        own = lv.prop_group.get(idx)
        top = max(q[1] for poly in lv.shared[name].polys for q in poly[0])
        vis = 0.0
        for f in (0.25, 0.55, 0.85):
            q0 = (x, y + top * f, z)
            v = 1.0
            for k in shadows.near([q0]):
                pts, opacity, _, g = shadows.casters[k]
                if g == own:
                    continue
                dist = [sum((q[i] - q0[i]) * L[i] for i in range(3)) for q in pts]
                if max(dist) <= 1e-4:
                    continue
                keep = [q for q, e in zip(pts, dist) if e >= 0]
                for i in range(len(pts)):
                    for j in range(i + 1, len(pts)):
                        if (dist[i] > 0 > dist[j]) or (dist[i] < 0 < dist[j]):
                            tt = dist[i] / (dist[i] - dist[j])
                            keep.append(tuple(pts[i][c] + (pts[j][c] - pts[i][c]) * tt for c in range(3)))
                flat = [(sum((q[i] - q0[i]) * t[i] for i in range(3)),
                         sum((q[i] - q0[i]) * b[i] for i in range(3))) for q in keep]
                h = hull2d(flat)
                if len(h) >= 3 and all(
                        (h[(i + 1) % len(h)][0] - h[i][0]) * (-h[i][1]) -
                        (h[(i + 1) % len(h)][1] - h[i][1]) * (-h[i][0]) > 1e-9
                        for i in range(len(h))):
                    v *= 1.0 - opacity
            vis += v / 3.0
        out.append(vis)
    return out


def ground_overlays(lv, shadows, x0, z0, size, cw, chh):
    """The shadows on the ground (y = 0) as overlays, by render chunk: in
    each chunk's square the union of the casters' shadows there, in convex
    pieces. Drawn over whatever ground is there (raster.c: only where
    the surface lies in their plane), so the ground tiles aren't cut."""
    key = ((0.0, 1.0, 0.0), 0.0)
    out = {}
    for j in range(chh):
        for i in range(cw):
            sx0, sz0 = x0 + i * size, z0 + j * size
            sq = [(sx0, 0.0, sz0), (sx0 + size, 0.0, sz0), (sx0 + size, 0.0, sz0 + size),
                  (sx0, 0.0, sz0 + size)]
            t, b = basis(key[0])
            Q = [(sum(q[c] * t[c] for c in range(3)), sum(q[c] * b[c] for c in range(3))) for q in sq]
            if area2d(Q) < 0:
                Q = Q[::-1]
            pieces = []
            for k in shadows.near(sq):
                if k in shadows.ground_skip:
                    continue
                S = shadows.shadow(k, key)
                if S is None:
                    continue
                Sc = clip2d(S, Q)
                if len(Sc) < 3 or area2d(Sc) < SHADOW_MIN_AREA:
                    continue
                new = [Sc]
                for P in pieces:
                    new = [r for A in new for r in subtract2d(A, P)]
                    if not new:
                        break
                pieces += [A for A in new if area2d(A) >= SHADOW_MIN_AREA]
            # less the tiles baked dark
            for x0_, z0_, x1_, z1_ in shadows.dark_tiles:
                if x1_ <= sx0 or x0_ >= sx0 + size or z1_ <= sz0 or z0_ >= sz0 + size:
                    continue
                R = [(sum(q[c] * t[c] for c in range(3)), sum(q[c] * b[c] for c in range(3)))
                     for q in ((x0_, 0, z0_), (x1_, 0, z0_), (x1_, 0, z1_), (x0_, 0, z1_))]
                if area2d(R) < 0:
                    R = R[::-1]
                pieces = [r for A in pieces for r in subtract2d(A, R)
                          if area2d(r) >= SHADOW_MIN_AREA]
            if not pieces:
                continue
            # back to the world: u = p.t, v = p.b (t, b in the xz plane)
            def world(u, v):
                return tuple(round(u * t[c] + v * b[c], 6) + 0.0 for c in range(3))
            polys = [([world(*q) for q in P], 0.0) for P in pieces]
            polys = merge_pieces(polys, key[0])
            out[j * cw + i] = [(q, 0.0, key[0]) for q, _ in polys]
    return out


def overlay_tris(mesh):
    """A mesh's shadow overlays as triangles for a prelit-2 mesh: the colour
    is the factor (per channel, RGB565 levels / their maximum) that turns
    the lit surface into the shadowed one."""
    to_sun = sun(root_dir())[0]
    out = []
    for pts, v, n in getattr(mesh, 'overlays', ()):
        l = sum(n[k] * to_sun[k] for k in range(3))
        lit, dark = light_factor(l, 1.0), light_factor(l, v)
        k = tuple(max(0, min(255, int(255 * dark[c] / lit[c] + 0.5))) for c in range(3))
        k = (k[0] & 0xF8, k[1] & 0xFC, k[2] & 0xF8)
        for i in range(1, len(pts) - 1):
            a, b, c = pts[0], pts[i], pts[i + 1]
            if any(abs(x) > 1e-12 for x in tri_area2(a, b, c)):
                out.append(((a, b, c), k, None, None))
    return out


# Chunk visibility (chunk_pvs): for each camera cell (the chunk grid), the
# chunks that can be seen from anywhere in it, up to its ceiling.
PVS_CELL = 8.0        # m: camera cells
PVS_STEP = 2.0        # m: eye and target sample spacing (horizontal)
PVS_EPS = 0.05        # m: extra erosion, so a blocked ray is through solid
PVS_CEIL_R = 2.0      # m: the ceiling is the highest ridable collider this
                      # near (not buildings) ...
PVS_AIR = 4.0         # m: ... plus this (airs, the camera above the rider).
                      # Only how much is culled depends on it: an eye
                      # above the ceiling uses the high tier ...
PVS_HI = 10.0         # m: ... solved again for eyes up to this much
                      # higher (a big air, the fly-through's camera); above
                      # that every chunk is drawn.
PVS_SLAB = 2.0        # m: slopes are cut into steps this long
PVS_FOV_K = 1.5       # view distance / fog end at the screen's corners (1.42)


def pvs_occluders(lv, m):
    """Occluders for chunk_pvs: drawn solid boxes and slopes standing on
    solid ground (not over a hole), as boxes (x0, z0, x1, z1, top) eroded
    by m horizontally; slopes as steps whose tops lie under the slope by
    its rise over m (so a point m away sideways is still under it)."""
    occ = []
    for c in lv.cols:
        if not c.get('occ') or c['kind'] not in (COL_BOX, COL_SLOPE):
            continue
        if any(h[0] < c['x1'] and c['x0'] < h[2] and h[1] < c['z1'] and c['z0'] < h[3]
               for h in lv.holes):
            continue
        bx0, bz0, bx1, bz1 = c['x0'] + m, c['z0'] + m, c['x1'] - m, c['z1'] - m
        if bx0 >= bx1 or bz0 >= bz1:
            continue
        if c['kind'] == COL_BOX:
            occ.append((bx0, bz0, bx1, bz1, c['y1'] - PVS_EPS))
            continue
        d = c['dir']
        along_x = d in (1, 3)
        a0, a1 = (c['x0'], c['x1']) if along_x else (c['z0'], c['z1'])
        length = a1 - a0
        grad = (c['y1'] - c['y0']) / length
        n = max(1, int(math.ceil(length / PVS_SLAB)))
        for k in range(n):
            s0, s1 = a0 + length * k / n, a0 + length * (k + 1) / n
            # height at the step's low end (rising toward +axis for e/s)
            lo = s0 if d in (1, 2) else s1
            t = (lo - a0) / length if d in (1, 2) else (a1 - lo) / length
            top = c['y0'] + (c['y1'] - c['y0']) * t - grad * m - PVS_EPS
            e0, e1 = max(s0, a0 + m), min(s1, a1 - m)
            if e0 >= e1 or top <= 0:
                continue
            if along_x:
                occ.append((e0, bz0, e1, bz1, top))
            else:
                occ.append((bx0, e0, bx1, e1, top))
    return occ



def ray_blocked(ex, ey, ez, tx, ty, tz, occ):
    """Index of an occluder the segment passes under the top of (inside
    its footprint), or -1. Occluders reach down into the ground, so a lower
    segment is blocked by anything that blocks a higher one."""
    dx, dz, dy = tx - ex, tz - ez, ty - ey
    for k, (bx0, bz0, bx1, bz1, top) in enumerate(occ):
        s0, s1 = 0.0, 1.0
        if dx == 0.0:
            if not bx0 < ex < bx1:
                continue
        else:
            a, b = (bx0 - ex) / dx, (bx1 - ex) / dx
            if a > b:
                a, b = b, a
            s0, s1 = max(s0, a), min(s1, b)
        if dz == 0.0:
            if not bz0 < ez < bz1:
                continue
        else:
            a, b = (bz0 - ez) / dz, (bz1 - ez) / dz
            if a > b:
                a, b = b, a
            s0, s1 = max(s0, a), min(s1, b)
        if s0 >= s1:
            continue
        if min(ey + dy * s0, ey + dy * s1) < top:
            return k
    return -1


def chunk_pvs(lv, chunk_keys):
    """Potentially visible chunks per camera cell (PVS_CELL m squares over
    the level from its x0, z0 corner), solved by tools/pvs.c (PVS_TOOL).

    A chunk is hidden from a cell if every segment from an eye anywhere in
    the cell (at most its ceiling high) to any point of the chunk's
    triangles (each in its bounding box; props in theirs) passes through
    solid: a drawn box or slope standing on the ground (not a hole).
    Occluders reach down into the ground, so a segment that's blocked
    stays blocked when either end is lowered: only eyes at the ceiling and
    points on each box's top need testing. Those are sampled every
    PVS_STEP m (cell and box edges included) and the occluders eroded by
    half that (+ PVS_EPS): then every segment between points within half a
    step sideways of two samples is blocked too, so the result holds (it
    isn't a guess) for any camera under the ceiling. Chunks too far to see
    (fog) are left in. Solved twice: up to the ceiling, and up to PVS_HI
    m above it (the high tier). Returns (rows of bits, the high tier's
    rows, ceilings in whole m, cells across, down)."""
    x0, z0 = lv.bounds[0], lv.bounds[1]
    size = PVS_CELL
    cw = int(math.ceil((lv.bounds[2] - x0) / size))
    chh = int(math.ceil((lv.bounds[3] - z0) / size))
    # (the ground round a channel too: from afar its floor is under it)
    occ = pvs_occluders(lv, PVS_STEP / 2 + PVS_EPS) + rim_ground(lv)
    fog_max = max([lv.fog[1]] + [z[5] for z in lv.zones])
    ceils = []
    for j in range(chh):
        for i in range(cw):
            cx0, cz0 = x0 + i * size, z0 + j * size
            cx1, cz1 = cx0 + size, cz0 + size
            top = 0.0
            for c in lv.cols:
                if c.get('bldg'):
                    continue  # not ridden on
                if (c['x0'] < cx1 + PVS_CEIL_R and cx0 - PVS_CEIL_R < c['x1'] and
                        c['z0'] < cz1 + PVS_CEIL_R and cz0 - PVS_CEIL_R < c['z1']):
                    top = max(top, c['y1'])
            for f in lv.fly:
                if cx0 <= f[0] <= cx1 and cz0 <= f[2] <= cz1:
                    top = max(top, f[1])
            ceils.append(min(255, int(math.ceil(top + PVS_AIR))))
    rows, rows_hi = pvs_solve(cw, chh, size, x0, z0, fog_max, occ,
                              [ceils, [c + PVS_HI for c in ceils]], chunk_keys)
    return rows, rows_hi, ceils, cw, chh


# Underground (tunnels: chunks of their own, after the grid's). From above
# the ground they're seen only through their mouths; from inside a tunnel,
# only what's in line through the tunnels, the pits and the mouths.
PVS_UNDER_STEP = 0.5   # m: rays underground are marched in steps this long
PVS_UNDER_PAD = 0.75   # m: mouths count this much wider (sampled eyes)
CHAN_REACH_PAD = 4.0   # m: further along a tunnel seen through a channel
                       # (its eyes sampled coarser than a pit's)


def under_open(lv, tubes, p):
    """Open space for an underground ray: above the ground, in a pit
    (above its floor), or in a tunnel."""
    if p[1] >= 0.0:
        return True
    for pit in lv.pits:
        x0, z0, x1, z1 = pit['rect']
        if x0 < p[0] < x1 and z0 < p[2] < z1 and p[1] > pit['floor']:
            return True
    return chan_air(lv, p) or in_tube(tubes.near(p), p)


class TubeGrid:
    """The tunnels' colliders by 4 m cell (as Solids: a collider's box
    holds all of it), for under_open's rays."""
    CELL = 4.0

    def __init__(self, tubes):
        self.grid = {}
        for c in tubes:
            for j in range(int(math.floor(c['z0'] / self.CELL)), int(math.floor(c['z1'] / self.CELL)) + 1):
                for i in range(int(math.floor(c['x0'] / self.CELL)), int(math.floor(c['x1'] / self.CELL)) + 1):
                    self.grid.setdefault((i, j), []).append(c)

    def near(self, p):
        return self.grid.get((int(math.floor(p[0] / self.CELL)), int(math.floor(p[2] / self.CELL))), ())


CHAN_AIR_CELL = 0.5  # m: chan_air's cells


def chan_air(lv, p):
    """p is in a channel's open air: inside its rim, above its surface
    (in CHAN_AIR_CELL cells, open over the lowest surface at any of the
    cell's corners within the rim: a little more open, never less)."""
    if not lv.channels:
        return False
    cache = lv.__dict__.get('_chan_air')
    if cache is None:
        cache = lv._chan_air = {}
    key = (math.floor(p[0] / CHAN_AIR_CELL), math.floor(p[2] / CHAN_AIR_CELL))
    low = cache.get(key, False)
    if low is False:
        low = None
        for S in lv.channels:
            bx0, bz0, bx1, bz1 = S.bbox
            for a in (0, 1):
                for b in (0, 1):
                    x, z = (key[0] + a) * CHAN_AIR_CELL, (key[1] + b) * CHAN_AIR_CELL
                    if not (bx0 <= x <= bx1 and bz0 <= z <= bz1):
                        continue
                    fr = S.frame(x, z)
                    if fr is None:
                        continue
                    pr = S.prof(fr[0])
                    k = 0 if fr[1] >= 0 else 1
                    if abs(fr[1]) >= S.chan_width(pr, k):
                        continue
                    g = S.chan_height(pr, k, abs(fr[1]))
                    if pr['h'][k] > pr['r'][k] and abs(fr[1]) > pr['w'][k] + pr['r'][k]:
                        g = max(g, pr['y'] + pr['h'][k])
                    low = g if low is None else min(low, g)
        cache[key] = low
    return low is not None and p[1] > low


def under_ray(lv, tubes, a, b, fog):
    d = math.dist(a, b)
    if d > fog:
        return True  # too far to see: left in (the fog culls it)
    n = max(1, int(math.ceil(d / PVS_UNDER_STEP)))
    a0, a1, a2 = a
    e0, e1, e2 = b[0] - a0, b[1] - a1, b[2] - a2
    for k in range(1, n):
        f = k / n
        y = a1 + e1 * f
        if y >= 0.0:
            continue  # (above the ground: open, under_open)
        if not under_open(lv, tubes, (a0 + e0 * f, y, a2 + e2 * f)):
            return False
    return True


def mouth_disc(E, D, r):
    """Points across a mouth (just out of the tunnel), for rays."""
    u = (0.0, 1.0, 0.0)
    v = unit((D[1] * u[2] - D[2] * u[1], D[2] * u[0] - D[0] * u[2], D[0] * u[1] - D[1] * u[0]))
    pts = [tuple(E[i] - D[i] * 0.05 for i in range(3))]
    for su, sv in ((0.7, 0), (-0.7, 0), (0, 0.7), (0, -0.7)):
        pts.append(tuple(E[i] - D[i] * 0.05 + (u[i] * su + v[i] * sv) * r for i in range(3)))
    return pts


def through_disc(e, E, r, D, c, rc):
    """Can a ray from e through the mouth disc (E, radius r, facing into
    the tunnel along D) reach the sphere (c, rc)? A cone test, the disc
    padded (PVS_UNDER_PAD); the sphere must be past the disc's plane."""
    ax = [E[i] - e[i] for i in range(3)]
    da = math.sqrt(sum(x * x for x in ax))
    to = [c[i] - e[i] for i in range(3)]
    dt = math.sqrt(sum(x * x for x in to))
    if dt <= rc or da <= r + PVS_UNDER_PAD:
        return True
    half = math.asin(min(1.0, (r + PVS_UNDER_PAD) / da))
    grow = math.asin(min(1.0, rc / dt))
    cosang = sum(ax[i] * to[i] for i in range(3)) / (da * dt)
    return math.acos(max(-1.0, min(1.0, cosang))) <= half + grow


def under_pvs(lv, by_chunk, chunks, chunk_keys, rows, rows_hi, ceils, pw, ph, first_under):
    """Fixes the tunnels' bits in the rows (eyes above the ground or in a
    pit) and solves rows for eyes underground. Returns (rows, rows_hi,
    under rows, per cell its under row or 255)."""
    under = [i for i, (key, _) in enumerate(chunk_keys) if first_under <= key < DEEP_KEY]
    if not under:
        return rows, rows_hi, [], [], []
    tubes = [c for c in lv.cols if c['kind'] in (COL_PIPE, COL_LOOP) or
             (c['kind'] == COL_SWEEP and c['sweep'].flags & SWEEP_UNDER)]
    fog = max([lv.fog[1]] + [z[5] for z in lv.zones]) * PVS_FOV_K
    x0, z0, size = lv.bounds[0], lv.bounds[1], PVS_CELL
    tube_list, tubes = tubes, TubeGrid(tubes)
    # each tunnel chunk: points just inside its wall (rings every 2 m)
    targets, pieces = {}, {}
    for ci in under:
        m = by_chunk[chunk_keys[ci][0]][0][0]
        t0, t1 = m.span
        n = max(1, int(math.ceil((t1 - t0) / 2.0)))
        pts = []
        for k in range(n + 1):
            t = t0 + 0.05 + (t1 - t0 - 0.1) * k / n
            for a in range(8):
                a = 2 * math.pi * (a + 0.5) / 8
                c = (0.95 * math.cos(a), 0.95 * math.sin(a))
                if hasattr(m, 'sweep'):
                    q = m.sweep.tube_point(t, c)
                    # (in its own piece's frame: where a winding tunnel
                    # passes near itself in plan, the first piece whose
                    # span takes q may be another stretch)
                    i = m.sweep.piece_at(t)
                    if m.sweep.tube_inside(q, i, i + 1):
                        pts.append(q)
                else:
                    pts.append(pipe_point(m.shape, t, c))
        targets[ci] = pts
        key = id(m.sweep) if hasattr(m, 'sweep') else id(m.shape)
        pieces.setdefault(key, []).append((ci, t0, t1))
    sphere = {ci: (chunks[ci][0], chunks[ci][1]) for ci in range(len(chunks))}
    mouths = [(E, D, r, pit, mouth_disc(E, D, r), pp, tm) for E, D, r, pit, pp, tm in lv.mouths]
    # The cache's key for all below (with each cell's eyes): what the rays
    # read. Tunnel chunks by their grid keys (their numbers move when a
    # chunk is added above ground).
    key_ci = {chunk_keys[ci][0]: ci for ci in under}

    def plain(d):  # (a pipe's, a pit's dict without its meshes, at any depth)
        return {k: plain(v) if type(v) is dict else v for k, v in d.items()
                if k not in ('mesh', 'meshes')}
    td = hashlib.sha256(canon(
        'under', x0, z0, size, pw, ph, fog, tube_list, lv.pits and [plain(pt) for pt in lv.pits],
        lv.channels, lv.holes, [plain(pp) for pp in lv.pipes], [plain(t) for t in lv.tunnels],
        [(E, D, r, plain(pit), plain(pp), tm) for E, D, r, pit, pp, tm in lv.mouths],
        sorted((chunk_keys[ci][0], targets[ci]) for ci in under),
        [(chunk_keys[ci][0], by_chunk[chunk_keys[ci][0]][0][0].span) for ci in under],
        [(i, end, next((k for k, q in enumerate(lv.pipes) if q is lv.joints[(id(pp), end)][0]), -1),
          lv.joints[(id(pp), end)][1])
         for i, pp in enumerate(lv.pipes) for end in (0, 1) if (id(pp), end) in lv.joints]
    ).encode()).hexdigest()

    # what each mouth sees of the tunnels
    def mouth_sees(mo):
        return sorted(chunk_keys[ci][0] for ci in under
                      if any(under_ray(lv, tubes, d, q, fog) for d in mo[4] for q in targets[ci]))
    with stage_timer('under pvs: mouths'):
        from_mouth = [{key_ci[k] for k in ks} for ks in cached_map(
            'under-mouth', mouth_sees, mouths, [f"{td}|{mi}" for mi in range(len(mouths))])]
    # Each mouth's tunnel: its pipes from the mouth on, joined end to end
    # (lined up: one axis), as (pipe, start along the tunnel, reversed);
    # its length; and the mouth at its other end (None: capped).
    chains = []
    for E, D, r, pit, _, pp, tm in mouths:
        if pp.get('tunnel'):
            # a tube sweep: one piece, from this end; the mouth at its other
            tun, end = pp['tunnel'], pp['end']
            far_mi = next((k for k, mo2 in enumerate(mouths) if mo2[5].get('tunnel') is tun and
                           mo2[5]['end'] != end), None)
            chains.append(([(tun, 0.0, end == 1)], tun['sweep'].length, far_mi, tun, end))
            continue
        segs, off, cur, t_in = [], 0.0, pp, tm
        while True:
            L = cur['shape']['len']
            flip = t_in != 0.0
            segs.append((cur, off, flip))
            off += L
            out_end = 0 if flip else 1
            nxt = lv.joints.get((id(cur), out_end))
            if not nxt:
                break
            cur, end = nxt
            t_in = 0.0 if end == 0 else cur['shape']['len']
        t_out = 0.0 if out_end == 0 else cur['shape']['len']
        far_mi = next((k for k, mo2 in enumerate(mouths) if mo2[5] is cur and mo2[6] == t_out), None)
        chains.append((segs, off, far_mi, cur, t_out))
    far = [c[2] for c in chains]
    # a grid of points across each mouth (rays from outside go through them)
    grids = []
    for E, D, r, *_ in mouths:
        u = (0.0, 1.0, 0.0)
        v = unit((D[1] * u[2] - D[2] * u[1], D[2] * u[0] - D[0] * u[2], D[0] * u[1] - D[1] * u[0]))
        g = []
        for a in range(-3, 4):
            for b in range(-3, 4):
                fa, fb = a / 3, b / 3
                if fa * fa + fb * fb <= 1.0001:
                    g.append(tuple(E[i] + (u[i] * fa + v[i] * fb) * r * 0.98 for i in range(3)))
        grids.append(g)

    def reach(e, mi, dp):
        """How far along mouth mi's tunnel (from the mouth) the ray from e
        through dp (on the mouth) gets before it meets the wall: through
        each of its pipes in turn (a cone as wide as its wide end)."""
        E, D = mouths[mi][0], mouths[mi][1]
        segs, total = chains[mi][0], chains[mi][1]
        if 'sweep' in segs[0][0]:
            # a tube sweep: march the ray in from the mouth while it's in
            # the tube; how far along it the last point inside is
            S, flip = segs[0][0]['sweep'], segs[0][2]
            B = [dp[i] - e[i] for i in range(3)]
            nb = math.sqrt(sum(x * x for x in B))
            if nb < 1e-9:
                return 0.0
            B = [x / nb for x in B]
            get, fl = S.tube_voxels().get, math.floor
            best, k, st = 0.0, 1, 0.2
            # (the hot loop: dp + B * st * k as written out before, step by step)
            d0, d1, d2 = dp
            b0, b1, b2 = B[0] * st, B[1] * st, B[2] * st
            while k * st < fog:
                sq = get((fl((d0 + b0 * k) * 4.0), fl((d1 + b1 * k) * 4.0), fl((d2 + b2 * k) * 4.0)))
                if sq is None:
                    break
                if flip:
                    sq = total - sq
                if sq > best:
                    best = sq
                k += 1
            return best
        A = [e[i] - E[i] for i in range(3)]
        B = [dp[i] - e[i] for i in range(3)]
        Ad = sum(A[i] * D[i] for i in range(3))
        Bd = sum(B[i] * D[i] for i in range(3))
        if Bd <= 1e-9:
            return 0.0
        qa = [A[i] - Ad * D[i] for i in range(3)]
        qb = [B[i] - Bd * D[i] for i in range(3)]
        a = sum(x * x for x in qb)
        b = 2 * sum(qa[i] * qb[i] for i in range(3))
        for pp, off, _ in segs:
            sh = pp['shape']
            R = max(sh['r0'], sh['r1'])
            x0s, x1s = off, off + sh['len']
            sa, sb = (x0s - Ad) / Bd, (x1s - Ad) / Bd
            c = sum(x * x for x in qa) - R * R
            if a < 1e-12:
                if c > 0:
                    return x0s
                continue  # along the axis, inside: on
            disc = b * b - 4 * a * c
            if disc < 0:
                return x0s
            s1 = (-b - math.sqrt(disc)) / (2 * a)
            s2 = (-b + math.sqrt(disc)) / (2 * a)
            if sa < s1 - 1e-6:
                return x0s  # comes in outside this one (narrower)
            if s2 < sb:
                return max(x0s, Ad + s2 * Bd)
        return total

    def set_bit(row, ci, on):
        row[ci >> 3] = (row[ci >> 3] | (1 << (ci & 7))) if on else (row[ci >> 3] & ~(1 << (ci & 7)))

    solids = Solids(lv)

    # mouths whose pit opens onto a channel: seen from down in the channel
    # too (or from above it, through its opening), along open air
    chan_mouth = [any(S.hole(x, z, m=1.5) for S in lv.channels
                      for x, z in ((mo[3]['rect'][0], mo[3]['rect'][1]), (mo[3]['rect'][2], mo[3]['rect'][3]),
                                   (mo[3]['rect'][0], mo[3]['rect'][3]), (mo[3]['rect'][2], mo[3]['rect'][1]),
                                   ((mo[3]['rect'][0] + mo[3]['rect'][2]) / 2, mo[3]['rect'][1]),
                                   ((mo[3]['rect'][0] + mo[3]['rect'][2]) / 2, mo[3]['rect'][3]),
                                   (mo[3]['rect'][0], (mo[3]['rect'][1] + mo[3]['rect'][3]) / 2),
                                   (mo[3]['rect'][2], (mo[3]['rect'][1] + mo[3]['rect'][3]) / 2)))
                  for mo in mouths]
    chan_ok = {}

    def through_channel(e, mi):
        """A ray from e reaches mouth mi through open air (a channel's)."""
        key = (e, mi)
        if key not in chan_ok:
            mo = mouths[mi]

            def ray(d):
                a = e
                if e[1] > 0.0:  # (above the ground it's all open: from where it goes under)
                    f = e[1] / (e[1] - d[1])
                    a = tuple(e[i] + (d[i] - e[i]) * f for i in range(3))
                return under_ray(lv, tubes, a, d, fog)
            chan_ok[key] = math.dist(e, mo[0]) <= fog and any(ray(d) for d in mo[4])
        return chan_ok[key]

    def mouth_reach(eyes, cx0, cz0, mi):
        """How far along mouth mi's tunnel eyes (above the ground, down in
        a pit or in a channel) see through it (with a margin), or None.
        (The dear part of seen_by: cached.)"""
        E, D, r, pit, _, pp, tm = mouths[mi]
        if not eyes:
            return None
        via = chan_mouth[mi]
        corners = [(cx0, cz0), (cx0 + size, cz0), (cx0, cz0 + size), (cx0 + size, cz0 + size)]
        if all((x - E[0]) * D[0] + (z - E[2]) * D[2] >= 0.0 for x, z in corners) and \
                not any(e[1] < 0 for e in eyes):
            return None  # behind the mouth: it faces away
        px0, pz0, px1, pz1 = pit['rect']
        pad = PVS_UNDER_PAD
        total = chains[mi][1]
        best = None  # the furthest reached along the tunnel
        chan_seen = False  # (any of it through a channel: sampled coarser)
        for e in eyes:
            if math.dist(e, E) > fog:
                best = total
                break
            if (e[0] - E[0]) * D[0] + (e[2] - E[2]) * D[2] + (e[1] - E[1]) * D[1] >= 0.0:
                continue
            for dp in grids[mi]:
                if e[1] >= 0.0:
                    f = e[1] / (e[1] - dp[1])
                    x, z = e[0] + (dp[0] - e[0]) * f, e[2] + (dp[2] - e[2]) * f
                    if not (px0 - pad < x < px1 + pad and pz0 - pad < z < pz1 + pad):
                        if not (via and chan_air(lv, (x, -0.01, z)) and through_channel(e, mi)):
                            continue
                        chan_seen = True
                elif not (px0 < e[0] < px1 and pz0 < e[2] < pz1):
                    if not (via and through_channel(e, mi)):
                        continue
                    chan_seen = True
                got = reach(e, mi, dp)
                if best is None or got > best:
                    best = got
                    if best >= total:
                        break
            if best is not None and best >= total:
                break  # (the whole tunnel: no ray sees further)
        if best is None:
            return None
        return min(total, best + (CHAN_REACH_PAD if chan_seen else 1.0))  # a margin

    def seen_by(reached):
        """The tunnel chunks seen as far along each mouth's tunnel as
        mouth_reach found, and beyond its far end."""
        seen = set()
        for mi, best in enumerate(reached):
            if best is None:
                continue
            total = chains[mi][1]
            for spp, off, flip in chains[mi][0]:
                if 'sweep' in spp:
                    L, key = spp['sweep'].length, id(spp['sweep'])
                else:
                    L, key = spp['shape']['len'], id(spp['shape'])
                for ci, t0, t1 in pieces.get(key, ()):
                    if off + ((L - t1) if flip else t0) < best:
                        seen.add(ci)
            if best >= total - 1e-3:
                if far[mi] is not None:
                    seen |= from_mouth[far[mi]]
                seen |= {ci for ci in range(len(chunks)) if beyond[mi][ci >> 3] >> (ci & 7) & 1}
        return seen

    pit_rows = {}  # cell -> the row for an eye down in a pit there

    def cell_eyes(cell, hi):
        """An above-ground cell's eyes, and those down in a pit there."""
        i, j = cell % pw, cell // pw
        cx0, cz0 = x0 + i * size, z0 + j * size
        lo, top = (ceils[cell], ceils[cell] + PVS_HI) if hi else (0.3, ceils[cell])
        nh = max(1, int(math.ceil((top - lo) / 1.5)))
        hs = [lo + (top - lo) * k / nh for k in range(nh + 1)]
        eyes = [(cx0 + size * a / 4, y, cz0 + size * b / 4)
                for a in range(5) for b in range(5) for y in hs]
        pit_eyes = []
        if not hi:
            for pit in lv.pits:  # eyes down in a pit (not in what lines it)
                px0, pz0, px1, pz1 = pit['rect']
                ax0, ax1 = max(px0, cx0), min(px1, cx0 + size)
                az0, az1 = max(pz0, cz0), min(pz1, cz0 + size)
                if ax0 < ax1 and az0 < az1:
                    fl = pit['floor']
                    pit_eyes += [q for q in
                                 ((ax0 + (ax1 - ax0) * a / 4, y, az0 + (az1 - az0) * b / 4)
                                  for a in range(5) for b in range(5)
                                  for y in (fl + 0.3, fl + 1.5, fl * 0.6, fl * 0.3, -0.3, -0.02))
                                 if not solids.solid(*q)]
        if lv.channels and not hi:
            # eyes down in a channel (its air, over its surface)
            for a in range(5):
                for b in range(5):
                    x, z = cx0 + size * a / 4, cz0 + size * b / 4
                    for S in lv.channels:
                        fr = S.frame(x, z) if S.hole(x, z) else None
                        if fr is None:
                            continue
                        pr = S.prof(fr[0])
                        k = 0 if fr[1] >= 0 else 1
                        g = S.chan_height(pr, k, abs(fr[1]))
                        for f in (0.0, 0.25, 0.5, 0.75, 1.0):
                            y = g + 0.3 + (-0.02 - g - 0.3) * f
                            if y < 0.0 and not S.solid((x, y, z)):
                                eyes.append((x, y, z))
        return cx0, cz0, eyes, pit_eyes

    def above_rows(src, hi):
        cells = [cell_eyes(cell, hi) for cell in range(len(src))]
        with stage_timer('under pvs: cells above' + (' (high)' if hi else '')):
            nm = len(mouths)
            reached = cached_split_map(
                'under-above',
                lambda c: [(2, mi) for mi in range(nm)] + ([(3, mi) for mi in range(nm)] if c[3] else []),
                lambda c, part: mouth_reach(c[part[0]], c[0], c[1], part[1]),
                lambda c, res: (res[:nm], res[nm:] if c[3] else None),
                cells, [f"{td}|{canon(c)}" for c in cells])
        out = []
        for cell, row in enumerate(src):
            row = bytearray(row)
            r_eyes, r_pit = reached[cell]
            seen = seen_by(r_eyes)
            # (beyond a tunnel's far end: what's seen from there, any chunk)
            extra = {ci for ci in seen if ci not in under}
            seen = {ci for ci in seen if ci in under}
            for ci in under:
                set_bit(row, ci, ci in seen)
            for ci in extra:
                set_bit(row, ci, True)
            if r_pit is not None:
                pseen = seen_by(r_pit) | seen | extra
                prow = bytearray(row)
                for ci in pseen:
                    set_bit(prow, ci, True)
                if prow != row:
                    pit_rows[cell] = bytes(prow)
            out.append(bytes(row))
        return out
    # eyes underground: samples along every tunnel, by cell
    eyes_at = {}
    under_tubes = [(pp['shape']['len'], lambda t, c, e=pp['shape']: pipe_point(e, t, c))
                   for pp in lv.pipes if pp['under']]
    under_tubes += [(tun['sweep'].length, tun['sweep'].tube_point)
                    for tun in lv.tunnels if tun['under']]
    for Lt, point in under_tubes:
        n = max(1, int(math.ceil(Lt / 1.0)))
        for k in range(n + 1):
            t = Lt * k / n
            for c in ((0.0, 0.0), (0.55, 0.0), (-0.55, 0.0), (0.0, 0.55), (0.0, -0.55)):
                q = point(t, c)
                i, j = int((q[0] - x0) // size), int((q[2] - z0) // size)
                if 0 <= i < pw and 0 <= j < ph:
                    eyes_at.setdefault(j * pw + i, []).append(q)
    index = [255] * (pw * ph)
    under_rows = []
    stride = (len(chunks) + 7) // 8
    def under_sees(eyes, part):
        """Underground eyes: whether they see tunnel chunk ci ('ci', ci),
        or those of them that see out of mouth mi ('mo', mi)."""
        kind, n = part
        if kind == 'ci':
            return any(under_ray(lv, tubes, e, q, fog) for e in eyes for q in targets[n])
        return [k for k, e in enumerate(eyes)
                if any(under_ray(lv, tubes, e, d, fog) for d in mouths[n][4])]

    def under_join(eyes, res):
        """(the tunnel chunks seen (grid keys), per mouth the eyes seeing out)"""
        return (sorted(chunk_keys[ci][0] for ci, r in zip(under, res) if r),
                res[len(under):])
    under_cells = sorted(eyes_at)
    with stage_timer('under pvs: cells below'):
        below = cached_split_map(
            'under-below', lambda eyes: [('ci', ci) for ci in under] +
            [('mo', mi) for mi in range(len(mouths))], under_sees, under_join,
            [eyes_at[c] for c in under_cells],
            [f"{td}|{c}|{canon(eyes_at[c])}" for c in under_cells])
    for cell, (sees, outs) in zip(under_cells, below):
        eyes = eyes_at[cell]
        row = bytearray(stride)
        for k in sees:
            set_bit(row, key_ci[k], True)
        for mi, (E, D, r, pit, disc, _, _) in enumerate(mouths):
            through = [eyes[k] for k in outs[mi]]
            if not through:
                continue
            # what's beyond: what the pit's cell sees, in the cone
            q = tuple(E[i] - D[i] * 1.0 for i in range(3))
            pc = int((q[2] - z0) // size) * pw + int((q[0] - x0) // size)
            for src in (rows[pc], rows_hi[pc]):
                for ci in range(len(chunks)):
                    if ci in under or not (src[ci >> 3] >> (ci & 7)) & 1:
                        continue
                    c, rc = sphere[ci]
                    if any(through_disc(e, tuple(E[i] - D[i] * 0.0 for i in range(3)), r,
                                        D, c, rc) for e in through):
                        set_bit(row, ci, True)
        if len(under_rows) >= 255:
            raise LevelError("too many underground PVS cells")
        index[cell] = len(under_rows)
        under_rows.append(bytes(row))
    # a ray that gets to a tunnel's far end goes on as from inside there
    # (the eye rows of the cells round its last 2 m)
    beyond = []
    for mi in range(len(mouths)):
        cur, t_out = chains[mi][3], chains[mi][4]
        if 'sweep' in cur:
            # (t_out: the end it entered: it leaves by the other)
            L = cur['sweep'].length
            point = cur['sweep'].tube_point
            t_out = L if t_out == 0 else 0.0
        else:
            e = cur['shape']
            L = e['len']
            point = lambda t, c, e=e: pipe_point(e, t, c)
        acc = bytearray(stride)
        for t in (L - 2.0, L - 1.0, L) if t_out != 0.0 else (2.0, 1.0, 0.0):
            q = point(t, (0.0, 0.0))
            c = int((q[2] - z0) // size) * pw + int((q[0] - x0) // size)
            if 0 <= c < pw * ph and index[c] != 255:
                acc = bytearray(a | b for a, b in zip(acc, under_rows[index[c]]))
        beyond.append(bytes(acc))
    rows = above_rows(rows, False)
    rows_hi = above_rows(rows_hi, True)
    # the pit rows after the tunnels' (one index base: 2 x the grid)
    pit_index = [255] * (pw * ph)
    for cell in sorted(pit_rows):
        if len(under_rows) >= 255:
            raise LevelError("too many underground and pit PVS cells")
        pit_index[cell] = len(under_rows)
        under_rows.append(pit_rows[cell])
    return rows, rows_hi, under_rows, index, pit_index


# Deep in a channel (the valley): the ground outside its rim hides all
# but what stands tall enough to be seen over it.
PVS_DEEP_AIR = 6.0    # m: an eye counts as deep up to this over the channel's
                      # highest surface in its cell ...
PVS_DEEP_MAX = -2.0   # ... and never above this (the rim: 0)
PVS_DEEP_GRID = 2.0   # m: the ground round a channel as occluder cells this big
PVS_DEEP_BAND = 12.0  # m: ... out to this far from its rim (a ray under the
                      # ground at the rim is under it there too)


def rim_ground(lv):
    """The solid ground round the channels (out to PVS_DEEP_BAND from a
    rim) as PVS occluders (x0, z0, x1, z1, top), already eroded: grid
    cells with no hole within the erosion margin, rows of them merged,
    at the ground's height less PVS_EPS."""
    if not lv.channels:
        return []
    if getattr(lv, '_rim_ground', None) is not None:
        return lv._rim_ground

    def hole(x, z):
        if any(h[0] < x < h[2] and h[1] < z < h[3] for h in lv.holes):
            return True
        return any(S.hole(x, z) for S in lv.channels)
    # the ground round the channels: grid cells, then rows of them merged
    m = PVS_STEP / 2 + PVS_EPS + 0.5  # (+ 0.5: holes found by sampling)
    G, R = PVS_DEEP_GRID, 0.5
    bx0 = min(S.bbox[0] for S in lv.channels) - PVS_DEEP_BAND - G
    bz0 = min(S.bbox[1] for S in lv.channels) - PVS_DEEP_BAND - G
    bx1 = max(S.bbox[2] for S in lv.channels) + PVS_DEEP_BAND + G
    bz1 = max(S.bbox[3] for S in lv.channels) + PVS_DEEP_BAND + G
    pad = PVS_DEEP_BAND + G + m + 1.0  # (the raster reaches past what's tested)
    rx0, rz0 = math.floor((bx0 - pad) / R) * R, math.floor((bz0 - pad) / R) * R
    nx = int(math.ceil((bx1 + pad - rx0) / R)) + 1
    nz = int(math.ceil((bz1 + pad - rz0) / R)) + 1
    acc = [[0] * (nx + 1) for _ in range(nz + 1)]  # prefix sums of holes
    for b in range(nz):
        row, prev, run = acc[b + 1], acc[b], 0
        z = rz0 + b * R
        for a in range(nx):
            run += hole(rx0 + a * R, z)
            row[a + 1] = prev[a + 1] + run

    def holes_in(xa, za, xb, zb):  # raster points with xa <= x <= xb ...
        a0 = max(0, int(math.floor((xa - rx0) / R)))
        a1 = min(nx - 1, int(math.ceil((xb - rx0) / R)))
        b0 = max(0, int(math.floor((za - rz0) / R)))
        b1 = min(nz - 1, int(math.ceil((zb - rz0) / R)))
        return acc[b1 + 1][a1 + 1] - acc[b0][a1 + 1] - acc[b1 + 1][a0] + acc[b0][a0]
    keep = set()
    for j in range(int(math.floor(bz0 / G)), int(math.ceil(bz1 / G))):
        for i in range(int(math.floor(bx0 / G)), int(math.ceil(bx1 / G))):
            gx, gz = i * G, j * G
            if holes_in(gx - m, gz - m, gx + G + m, gz + G + m):
                continue  # (not solid all round)
            if holes_in(gx - PVS_DEEP_BAND, gz - PVS_DEEP_BAND,
                        gx + G + PVS_DEEP_BAND, gz + G + PVS_DEEP_BAND):
                keep.add((i, j))  # (near a hole: within the band of one)
    ground = []
    by_row = {}
    for i, j in sorted(keep):
        by_row.setdefault(j, []).append(i)
    runs = {}  # (i0, i1) -> [j0, j1] open rectangles
    out_boxes = []
    for j in sorted(by_row):
        cur = []
        xs = by_row[j]
        k = 0
        while k < len(xs):
            e = k
            while e + 1 < len(xs) and xs[e + 1] == xs[e] + 1:
                e += 1
            cur.append((xs[k], xs[e]))
            k = e + 1
        nruns = {}
        for span in cur:
            if span in runs and runs[span][1] == j - 1:
                nruns[span] = [runs[span][0], j]
            else:
                nruns[span] = [j, j]
        for span, (ja, jb) in runs.items():
            if span not in nruns or nruns[span][0] != ja:
                out_boxes.append((span[0], ja, span[1], jb))
        runs = nruns
    for span, (ja, jb) in runs.items():
        out_boxes.append((span[0], ja, span[1], jb))
    for i0, j0, i1, j1 in out_boxes:
        ground.append((i0 * G, j0 * G, (i1 + 1) * G, (j1 + 1) * G, -PVS_EPS))
    lv._rim_ground = ground
    return ground


def deep_pvs(lv, chunk_keys, rows, under_rows, pit_index, pw, ph, first_under):
    """Rows for eyes down in a channel, below a cell's deep ceiling: the
    chunks pvs.c finds visible with the ground round the channels as
    occluders too (solid ground: no hole within the erosion margin of a
    PVS_DEEP_GRID cell, at the ground's height less PVS_EPS), for eyes at
    the ceiling (lower eyes see less: the ground reaches down); tunnel
    chunks as the cell's pit row (else its row) has them. Returns (rows,
    per cell its row or -1, per cell the ceiling in whole m; deduped)."""
    if not lv.channels:
        return [], [], []
    x0, z0, size = lv.bounds[0], lv.bounds[1], PVS_CELL

    def hole(x, z):
        if any(h[0] < x < h[2] and h[1] < z < h[3] for h in lv.holes):
            return True
        return any(S.hole(x, z) for S in lv.channels)

    def surface(x, z):  # a channel's surface here, or None
        for S in lv.channels:
            if not S.hole(x, z):
                continue
            fr = S.frame(x, z)
            if fr is None:
                continue
            pr = S.prof(fr[0])
            return S.chan_height(pr, 0 if fr[1] >= 0 else 1, abs(fr[1]))
        return None
    # deep ceilings: cells with any of the channel's air in them
    ceil = []
    for j in range(ph):
        for i in range(pw):
            cx0, cz0 = x0 + i * size, z0 + j * size
            top = None
            if not any(S.bbox[0] < cx0 + size and cx0 < S.bbox[2] and
                       S.bbox[1] < cz0 + size and cz0 < S.bbox[3] for S in lv.channels):
                ceil.append(None)
                continue
            for a in range(9):
                for b in range(9):
                    g = surface(cx0 + size * a / 8, cz0 + size * b / 8)
                    if g is not None and g < PVS_DEEP_MAX - 0.5:
                        top = g if top is None else max(top, g)
            if top is None:
                ceil.append(None)
            else:
                ceil.append(int(math.ceil(min(PVS_DEEP_MAX, top + PVS_DEEP_AIR))))
    if all(c is None for c in ceil):
        return [], [], []
    ground = rim_ground(lv)
    lv.stats['pvs_deep_ground'] = len(ground)
    occ = pvs_occluders(lv, PVS_STEP / 2 + PVS_EPS) + ground
    fog_max = max([lv.fog[1]] + [z[5] for z in lv.zones])
    solved = pvs_solve(pw, ph, size, x0, z0, fog_max, occ,
                       [[PVS_NO_CEIL if c is None else c for c in ceil]], chunk_keys)[0]
    under = [ci for ci, (key, _) in enumerate(chunk_keys) if first_under <= key < DEEP_KEY]
    out_rows, index, seen = [], [], {}
    for cell, c in enumerate(ceil):
        if c is None:
            index.append(-1)
            continue
        row = bytearray(solved[cell])
        src = under_rows[pit_index[cell]] if pit_index[cell] != 255 else rows[cell]
        for ci in under:
            bit = src[ci >> 3] >> (ci & 7) & 1
            row[ci >> 3] = (row[ci >> 3] & ~(1 << (ci & 7))) | (bit << (ci & 7))
        # (never more than the cell's own row: it's for any eye in the cell)
        base = rows[cell] if pit_index[cell] == 255 else under_rows[pit_index[cell]]
        row = bytes(a & b for a, b in zip(row, base))
        if row not in seen:
            seen[row] = len(out_rows)
            out_rows.append(row)
        index.append(seen[row])
    return out_rows, index, [-128 if c is None else c for c in ceil]


PVS_NO_CEIL = -10000.0  # pvs.c: a cell not solved (every chunk)


def pvs_solve(cw, chh, size, x0, z0, fog_max, occ, ceil_sets, chunk_keys):
    """tools/pvs.c on each set of ceilings: per set, a row of chunk bits
    per cell. Cached under its input; the grid cut in bands of rows,
    solved BAKE_JOBS at a time."""
    head = [f"{cw} {chh} {size!r} {x0!r} {z0!r} {PVS_STEP!r} {fog_max * PVS_FOV_K!r}",
            str(len(occ))]
    head += [" ".join(repr(float(v)) for v in o) for o in occ]
    tail = [str(len(chunk_keys))]
    for _, boxes in chunk_keys:
        tail.append(str(len(boxes)))
        tail += [" ".join(repr(float(v)) for v in b) for b in boxes]
    texts = ["\n".join(head + [" ".join(repr(float(c)) for c in ceils)] + tail) + "\n"
             for ceils in ceil_sets]
    keys = [cache_key('pvs', t) for t in texts]
    out = [cache_get('pvs', k) for k in keys]
    todo = [i for i, v in enumerate(out) if v is None]
    if not todo:
        return out
    tool = os.environ.get('PVS_TOOL') or os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'build', 'tools', 'pvs')
    if not os.path.exists(tool) and os.path.exists(tool + '.exe'):
        tool += '.exe'
    if not os.path.exists(tool):
        raise LevelError(f"no PVS solver at {tool}: build it with make (tools/pvs.c)")
    import concurrent.futures
    import tempfile
    jobs = bake_jobs()
    n = max(1, min(chh, 3 * jobs if jobs > 1 else 1))  # (bands: rows cost unevenly)
    bounds = [chh * k // n for k in range(n + 1)]
    paths = {}
    try:
        for i in todo:
            fd, paths[i] = tempfile.mkstemp(suffix='.pvs')
            with os.fdopen(fd, 'w') as f:
                f.write(texts[i])

        def solve(task):  # (pvs J0 J1: the rows of cells J0..J1-1)
            i, k = task
            with open(paths[i]) as fin:
                return subprocess.run([tool, str(bounds[k]), str(bounds[k + 1])], stdin=fin,
                                      capture_output=True, text=True, check=False)
        tasks = [(i, k) for i in todo for k in range(n)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
            res = list(ex.map(solve, tasks))
    finally:
        for path in paths.values():
            os.remove(path)
    for i in todo:
        out[i] = []
    for (i, _), r in zip(tasks, res):
        if r.returncode != 0:
            raise LevelError(f"PVS solver failed: {r.stderr.strip()}")
        out[i] += [bytes.fromhex(x) for x in r.stdout.split()]
    for i in todo:
        if len(out[i]) != cw * chh:
            raise LevelError("PVS solver: wrong output")
        cache_put('pvs', keys[i], out[i])
    return out



# ------------------------------------------------------------ LOD groups
#
# Each render chunk's objects (an item's mesh, a ground tile, a prop) are
# put in groups by size: LOD_CLASS bounds their bounding radius. A group
# is drawn at one of LOD levels 0 (full), 1 (simplified: the far version),
# 2 (a box or silhouette) or culled, chosen at run time from how big its
# objects are on screen (game.c draw_level), cross-fading between levels.
# Each instance says at which levels it's drawn (lvl_inst_t.lods): an
# object the same at two levels is one instance for both.
LOD_CLASS = (1.5, 4.0, 10.0)  # m: object radius bounds of the size classes
LOD_ALL = 7                   # lvl_inst_t.lods: drawn at levels 0, 1 and 2
LOD_NEVER = 10000.0           # a group's size that never leaves level 0
                              # (`level lod=0`: the lab)
BOX_TRIS = 10    # a level-1 mesh with more triangles than this gets a
                 # box (level 2) below it
THIN = 0.35      # m: a prop's parts thinner than this both ways (poles,
                 # trunks) are left out of its level 2


def tri_day(t):
    """An emitted triangle's day colour (its corners' mean if Gouraud)."""
    if t[2] is not None:
        return tuple(sum(v[i] for v in t[2]) // 3 for i in range(3))
    return tuple(t[1])


def tri_normal(t):
    a, b, c = t[0]
    return unit(tri_area2(a, b, c))


def tri_area(t):
    a, b, c = t[0]
    return 0.5 * math.sqrt(sum(v * v for v in tri_area2(a, b, c)))


def box_mesh_of(tris):
    """Level 2 of an object: the axis-aligned box round its triangles (no
    bottom unless it's off the ground), each face the area-weighted mean
    colour, day and night, of the triangles facing its way (else of all)."""
    pts = [q for t in tris for q in t[0]]
    lo = [min(q[i] for q in pts) for i in range(3)]
    hi = [max(q[i] for q in pts) for i in range(3)]
    night = all(len(t) > 4 for t in tris)
    acc = {}
    for t in tris:
        n = tri_normal(t)
        ax = max(range(3), key=lambda i: abs(n[i]))
        key = (ax, 1 if n[ax] > 0 else -1)
        w = tri_area(t)
        a = acc.setdefault(key, [0.0, [0.0] * 3, [0.0] * 3])
        a[0] += w
        d = tri_day(t)
        for i in range(3):
            a[1][i] += d[i] * w
            if night:
                a[2][i] += t[4][0][i] * w
    tot = [sum(a[0] for a in acc.values()), [0.0] * 3, [0.0] * 3]
    for a in acc.values():
        for i in range(3):
            tot[1][i] += a[1][i]
            tot[2][i] += a[2][i]

    def face_col(key):
        a = acc.get(key)
        if a is None or a[0] <= 1e-9:
            a = tot
        w = max(a[0], 1e-9)
        return (tuple(int(round(v / w)) for v in a[1]),
                tuple(int(round(v / w)) for v in a[2]))
    x0, y0, z0 = lo
    x1, y1, z1 = hi
    faces = [((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), (1, 0, 0), (0, 1)),
             ((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (-1, 0, 0), (0, -1)),
             ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (0, 1, 0), (1, 1)),
             ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, 1), (2, 1)),
             ((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (0, 0, -1), (2, -1))]
    if y0 > 0.5:
        faces.append(((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, -1, 0), (1, -1)))
    m = Mesh()
    nights = []
    for a, b, c, d, n, key in faces:
        if (x1 - x0 < 1e-6 and n[0]) or (y1 - y0 < 1e-6 and n[1]) or (z1 - z0 < 1e-6 and n[2]):
            continue
        day, nc = face_col(key)
        k = len(m.polys)
        m.quad(a, b, c, d, n, day)
        if len(m.polys) > k:
            nights.append((nc, None))
    if night:
        m.night = nights
    return m


def ground_quad(rect, tris):
    """A ground tile (rect) as one quad at y = 0, in its triangles'
    area-weighted colour, day and night; None unless they're flat at y = 0
    and cover all of it (no holes: bowls, pools, cut-outs)."""
    fx0, fz0, fx1, fz1 = rect
    if any(abs(v[1]) > 1e-4 for t in tris for v in t[0]):
        return None
    if abs(sum(tri_area(t) for t in tris) - (fx1 - fx0) * (fz1 - fz0)) > 1e-3:
        return None
    acc = [0.0, [0.0] * 3, [0.0] * 3]
    for t in tris:
        w = tri_area(t)
        acc[0] += w
        for i in range(3):
            acc[1][i] += tri_day(t)[i] * w
            acc[2][i] += (t[4][0] if len(t) > 4 else tri_day(t))[i] * w
    w = max(acc[0], 1e-9)
    day = tuple(int(round(v / w)) for v in acc[1])
    nig = tuple(int(round(v / w)) for v in acc[2])
    m = Mesh()
    m.quad((fx0, 0, fz0), (fx0, 0, fz1), (fx1, 0, fz1), (fx1, 0, fz0), (0, 1, 0), day)
    m.night = [(nig, None)]
    return m.tris


def prop_lo(mesh):
    """A shared prop's level 2: without its thin parts (poles, trunks);
    None if that leaves it as it is (or empty)."""
    keep = []
    for poly in mesh.polys:
        pts = poly[0]
        wx = max(q[0] for q in pts) - min(q[0] for q in pts)
        wz = max(q[2] for q in pts) - min(q[2] for q in pts)
        if max(wx, wz) >= THIN:
            keep.append(poly)
    if not keep or len(keep) == len(mesh.polys):
        return None
    m = Mesh()
    m.polys = [list(p) for p in keep]
    return m


def lod_class(r):
    for k, b in enumerate(LOD_CLASS):
        if r < b:
            return k
    return len(LOD_CLASS)


# ------------------------------------------------------------ skylines
#
# A skyline (k_skyline) is a panorama of the distant scene seen from one
# spot, drawn behind everything (game/skyline.c, raster.c r_set_skyline):
# per column round it, the near layer (the level's own geometry at least
# `near` m away: buildings, the mega ramp's tower, hills) as the height
# and distance of its top and its colour, and the far layer (the
# backdrop's hills beyond the bounds). Columns go by a pseudo-angle
# (sky_angle), not the true one: no trig at run time.
SKY_COLS = 512        # SKY_COLS in game/level.h
SKY_NEAR = 80.0       # m: a panorama shows what's at least this far away
SKY_NONE = -32768     # no near layer in a column
SKY_D = 2.0           # m: units of a near layer's distance (uint8)
SKY_D2 = 8.0          # m: ... and the far layer's
SKY_BAND = 0.04       # a column's colour: samples within this (tan) of its top
SKY_STEP = 0.005      # samples along an edge: this x their distance apart
RIDGE_PTS = 2048      # the backdrop's ridge: points round the world
SKY_SMOOTH = 4        # columns: a near column's colour, smoothed either way


def sky_angle(dx, dz):
    """Pseudo-angle of a direction (dx, dz) on the ground, 0 .. 4 (east
    0, south 1, west 2, north 3), monotonic in the true angle: as
    game/skyline.c sky_angle."""
    if dz >= 0:
        return dz / (dx + dz) if dx >= 0 else 1 - dx / (-dx + dz)
    return 2 - dz / (-dx - dz) if dx < 0 else 3 + dx / (dx - dz)


def sky_col(dx, dz):
    return int(sky_angle(dx, dz) * (SKY_COLS / 4)) % SKY_COLS


def backdrop_ridge(lv):
    """The backdrop's ridge: RIDGE_PTS (x, y, z) round the bounds, `dist`
    m beyond them (an ellipse-like ring), heights and distances wandering
    with a few seeded sines."""
    d0, d1, h0, h1, seed, _ = lv.backdrop
    rnd = random.Random(seed)
    waves = [(k, rnd.uniform(0, 2 * math.pi), rnd.uniform(0.4, 1.0))
             for k in (2, 3, 5, 7, 11, 17)]
    waves2 = [(k, rnd.uniform(0, 2 * math.pi), rnd.uniform(0.4, 1.0))
              for k in (3, 4, 9, 13)]

    def wave(ws, a):
        v = sum(w * math.sin(k * a + ph) for k, ph, w in ws)
        return 0.5 + 0.5 * v / sum(w for _, _, w in ws)
    x0, z0, x1, z1 = lv.bounds
    cx, cz, hx, hz = (x0 + x1) / 2, (z0 + z1) / 2, (x1 - x0) / 2, (z1 - z0) / 2
    pts = []
    for i in range(RIDGE_PTS):
        a = 2 * math.pi * i / RIDGE_PTS
        d = d0 + (d1 - d0) * wave(waves2, a)
        h = h0 + (h1 - h0) * wave(waves, a) ** 1.5
        pts.append((cx + (hx + d) * math.cos(a), h, cz + (hz + d) * math.sin(a)))
    return pts


def skyline_bake(lv, sky, objects, ground, ridge, shadows):
    """One panorama (k_skyline: x, y, z, near). objects: (triangles,
    lit) to look at: emitted triangles (prelit: day, night colours) or a
    prop's (unlit, lit here). ground: the mean ground colour (day,
    night). ridge: backdrop_ridge's or None. Returns per column (h, d,
    day, night) of the near layer and (h2, d2) of the far one, and the
    far layer's colours."""
    cx, cy, cz, near = sky
    tops = [None] * SKY_COLS   # (tan, y, horizontal distance)

    def put(q):
        dx, dz = q[0] - cx, q[2] - cz
        d = math.hypot(dx, dz)
        if d < near:
            return
        k = sky_col(dx, dz)
        t = (q[1] - cy) / d
        if tops[k] is None or t > tops[k][0]:
            tops[k] = (t, q[1], d)
    for tris, _ in objects:
        for t in tris:
            pts = t[0]
            if max(math.hypot(q[0] - cx, q[2] - cz) for q in pts) < near:
                continue
            for i in range(3):
                a, b = pts[i], pts[(i + 1) % 3]
                da = math.hypot(a[0] - cx, a[2] - cz)
                db = math.hypot(b[0] - cx, b[2] - cz)
                step = SKY_STEP * max(near, min(da, db))
                n = max(1, min(400, int(math.ceil(math.dist(a, b) / step))))
                for j in range(n):
                    f = j / n
                    put(tuple(a[k] + (b[k] - a[k]) * f for k in range(3)))
    # Colours: the samples on faces turned toward the centre within
    # SKY_BAND of a column's top, area-weighted.
    to_sun = sun(root_dir())[0]
    acc = [[0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0] for _ in range(SKY_COLS)]
    for tris, lit in objects:
        for t in tris:
            pts = t[0]
            n = tri_normal(t)
            c = [sum(q[i] for q in pts) / 3 for i in range(3)]
            if (cx - c[0]) * n[0] + (cy - c[1]) * n[1] + (cz - c[2]) * n[2] <= 0:
                continue
            dmin = min(math.hypot(q[0] - cx, q[2] - cz) for q in pts)
            if max(math.hypot(q[0] - cx, q[2] - cz) for q in pts) < near:
                continue
            day = tri_day(t)
            nig = t[4][0] if len(t) > 4 else day
            if lit is not None:  # a prop: lit here (sun share, lamps)
                f = light_factor(sum(n[i] * to_sun[i] for i in range(3)), lit[0])
                nt = night(root_dir())
                mk = max(0.0, sum(n[i] * nt['moon'][i] for i in range(3)))
                fn = [nt['amb'] * nt['amb_rgb'][i] + nt['moon_k'] * nt['moon_rgb'][i] * mk
                      for i in range(3)]
                nig = tuple(day[i] * fn[i] for i in range(3))
                day = tuple(day[i] * f[i] for i in range(3))
            size = math.sqrt(max(tri_area(t), 1e-6))
            m = max(1, min(24, int(size / (SKY_STEP * 2 * max(near, dmin)))))
            a, b, cc = pts
            for i in range(m + 1):
                for j in range(m + 1 - i):
                    u, v = (i + 1 / 3) / (m + 1), (j + 1 / 3) / (m + 1)
                    q = tuple(a[k] + (b[k] - a[k]) * u + (cc[k] - a[k]) * v for k in range(3))
                    dx, dz = q[0] - cx, q[2] - cz
                    d = math.hypot(dx, dz)
                    if d < near:
                        continue
                    k = sky_col(dx, dz)
                    if tops[k] is None or (q[1] - cy) / d < tops[k][0] - SKY_BAND:
                        continue
                    w = 1.0 / (d * d)
                    e = acc[k]
                    e[0] += w
                    for ch in range(3):
                        e[1 + ch] += day[ch] * w
                        e[4 + ch] += nig[ch] * w
    near_cols = []
    for k in range(SKY_COLS):
        if tops[k] is None:
            near_cols.append((SKY_NONE, 0, ground[0], ground[1]))
            continue
        _, y, d = tops[k]
        e = acc[k]
        if e[0] > 0:
            day = tuple(min(255, int(round(e[1 + i] / e[0]))) for i in range(3))
            nig = tuple(min(255, int(round(e[4 + i] / e[0]))) for i in range(3))
        else:  # only edges seen: its neighbours' or the ground's
            day, nig = None, None
        near_cols.append((int(round(y * 10)), min(255, int(round(d / SKY_D))), day, nig))
    # columns with a top but no colour take the nearest coloured one's
    for k in range(SKY_COLS):
        if near_cols[k][2] is None:
            for off in range(1, SKY_COLS):
                for kk in ((k - off) % SKY_COLS, (k + off) % SKY_COLS):
                    if near_cols[kk][0] != SKY_NONE and near_cols[kk][2] is not None:
                        near_cols[k] = near_cols[k][:2] + near_cols[kk][2:]
                        break
                else:
                    continue
                break
            else:
                near_cols[k] = near_cols[k][:2] + (ground[0], ground[1])
    # colours smoothed along the skyline (single columns see a roof or a
    # wall by chance): the mean of the near columns within SKY_SMOOTH
    sm = []
    for k in range(SKY_COLS):
        if near_cols[k][0] == SKY_NONE:
            sm.append(near_cols[k])
            continue
        acc2 = [0.0] * 7
        for off in range(-SKY_SMOOTH, SKY_SMOOTH + 1):
            c = near_cols[(k + off) % SKY_COLS]
            if c[0] == SKY_NONE:
                continue
            wgt = 1.0 / (1 + abs(off))
            acc2[0] += wgt
            for i in range(3):
                acc2[1 + i] += c[2][i] * wgt
                acc2[4 + i] += c[3][i] * wgt
        sm.append(near_cols[k][:2] +
                  (tuple(int(round(acc2[1 + i] / acc2[0])) for i in range(3)),
                   tuple(int(round(acc2[4 + i] / acc2[0])) for i in range(3))))
    near_cols = sm
    far_cols = [(SKY_NONE, 0)] * SKY_COLS
    if ridge is not None:
        best = [None] * SKY_COLS
        for i in range(len(ridge)):
            a, b = ridge[i], ridge[(i + 1) % len(ridge)]
            for j in range(4):
                f = j / 4
                q = tuple(a[k] + (b[k] - a[k]) * f for k in range(3))
                dx, dz = q[0] - cx, q[2] - cz
                d = math.hypot(dx, dz)
                k = sky_col(dx, dz)
                t = (q[1] - cy) / d
                if best[k] is None or t > best[k][0]:
                    best[k] = (t, q[1], d)
        for k in range(SKY_COLS):
            if best[k] is None:  # between two points: the neighbours'
                best[k] = best[(k - 1) % SKY_COLS]
        far_cols = [(int(round(y * 10)), min(255, int(round(d / SKY_D2))))
                    for _, y, d in best]
    return near_cols, far_cols


def backdrop_colours(lv):
    """The far layer's colour, day and night: the backdrop's material lit
    by the sun (a slope half toward it) and by the night's ambient and
    moon."""
    base = MATS[lv.backdrop[5] if lv.backdrop else 'grass'][0]
    to_sun = sun(root_dir())[0]
    f = light_factor(0.5 + 0.5 * to_sun[1], 1.0)
    day = tuple(min(255, int(round(base[i] * f[i]))) for i in range(3))
    nt = night(root_dir())
    fn = [nt['amb'] * nt['amb_rgb'][i] + nt['moon_k'] * nt['moon_rgb'][i] * 0.6
          for i in range(3)]
    nig = tuple(min(255, int(round(base[i] * fn[i]))) for i in range(3))
    return day, nig


def write_png(path, w, h, rows):
    """An 8-bit RGB PNG: rows of w (r, g, b)."""
    raw = b''.join(b'\0' + bytes(v for px in row for v in px) for row in rows)

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def topdown_png(tris, rect, mpp, path):
    """The level from straight above, orthographic: rect (x0, z0, x1, z1)
    at mpp m a pixel, north up, each pixel the highest upward-facing
    triangle's baked day colour there (its corners' mean)."""
    x0, z0, x1, z1 = rect
    w, h = max(1, int(round((x1 - x0) / mpp))), max(1, int(round((z1 - z0) / mpp)))
    top = [-1e30] * (w * h)
    img = [(40, 44, 52)] * (w * h)
    for t in tris:
        (a, b, c), col = t[0], t[1]
        if t[2] is not None:
            col = tuple(sum(v[i] for v in t[2]) // 3 for i in range(3))
        if len(t) > 3 and t[3] is not None:  # textured: the palette, shaded (tri_texture)
            base = TEXINFO[t[3]][3]
            k = lum(col) / max(1e-6, lum(base))
            col = tuple(v * k for v in base)
        # upward-facing only (x east, z south: seen from +y)
        nx = (b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1])
        ny = (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2])
        nz = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
        if ny <= 1e-9:
            continue
        # pixel coordinates
        P = [((q[0] - x0) / mpp, (q[2] - z0) / mpp, q[1]) for q in (a, b, c)]
        i0 = max(0, int(math.floor(min(p[0] for p in P))))
        i1 = min(w - 1, int(math.ceil(max(p[0] for p in P))))
        j0 = max(0, int(math.floor(min(p[1] for p in P))))
        j1 = min(h - 1, int(math.ceil(max(p[1] for p in P))))
        if i0 > i1 or j0 > j1:
            continue
        (ax, az, ay), (bx, bz, by), (cx, cz, cy) = P
        den = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz)
        if abs(den) < 1e-12:
            continue
        shade = 0.75 + 0.25 * ny / math.sqrt(nx * nx + ny * ny + nz * nz)
        rgb = tuple(min(255, int(v * shade)) for v in col)
        for j in range(j0, j1 + 1):
            pz = j + 0.5
            for i in range(i0, i1 + 1):
                px = i + 0.5
                l1 = ((bz - cz) * (px - cx) + (cx - bx) * (pz - cz)) / den
                l2 = ((cz - az) * (px - cx) + (ax - cx) * (pz - cz)) / den
                l3 = 1.0 - l1 - l2
                if l1 < -1e-6 or l2 < -1e-6 or l3 < -1e-6:
                    continue
                y = l1 * ay + l2 * by + l3 * cy
                k = j * w + i
                if y > top[k]:
                    top[k] = y
                    img[k] = rgb
    write_png(path, w, h, [img[j * w:(j + 1) * w] for j in range(h)])


MESH_BAKED = ('polys', 'overlays', 'soft_shadow', 'shadowed', 'baked', 'lit', 'night')


def bake_meshes(lv, by_chunk, shadows, ao_solids, nlight):
    """For every chunk's meshes (and far versions, and the ground): the
    sun's shadows (shadow_split; a tunnel's own light instead,
    under_bake), then bake (occlusion, tint, wear), then night_mesh and
    light_mesh, in that order over the chunks as one pass each would.
    Done in jobs, a chunk each (chunks sharing a mesh: one job), in
    parallel and cached: a job's key is its meshes as they are now and
    everything round them those stages read (casters whose shadows reach
    them, colliders, holes, channels, segments and lamps within a lamp's
    range and a solids cell, the tunnels' lights). Each mesh gets the
    attributes MESH_BAKED; the shadows their dark ground tiles (in the
    same order as one pass) and stats."""
    entries = [(key, k, m, far) for key in sorted(by_chunk)
               for k, (m, far) in enumerate(by_chunk[key])]

    def meshes_of(e):
        _, _, m, far = e
        out = [m]
        if far is not None:
            out.append(far)
        if getattr(m, 'far2', None) is not None:
            out.append(m.far2)
        return out
    # jobs: a chunk's entries, joined with any other sharing a mesh
    parent = list(range(len(entries)))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    owner, first_of_key = {}, {}
    for ei, e in enumerate(entries):
        if e[0] in first_of_key:
            parent[find(ei)] = find(first_of_key[e[0]])
        else:
            first_of_key[e[0]] = ei
        for mm in meshes_of(e):
            if id(mm) in owner:
                parent[find(ei)] = find(owner[id(mm)])
            else:
                owner[id(mm)] = ei
    jobs = {}
    for ei in range(len(entries)):
        jobs.setdefault(find(ei), []).append(ei)
    jobs = sorted(jobs.values())

    def distinct(job):
        seen, out = set(), []
        for ei in job:
            for mm in meshes_of(entries[ei]):
                if id(mm) not in seen:
                    seen.add(id(mm))
                    out.append(mm)
        return out

    def run(job):
        st0 = dict(shadows.stats)
        meshes = distinct(job)
        before = [set(vars(mm)) for mm in meshes]
        dark = []
        for ei in job:
            key, _, m, far = entries[ei]
            n0 = len(shadows.dark_tiles)
            if getattr(m, 'under', False):
                under_bake(lv, m, key)  # its light, not the sun's
                if far is not None and far is not m:
                    under_bake(lv, far, key)
                continue
            shadow_split(m, shadows)
            if far is not None:
                shadow_split(far, shadows, soft=far is not m)
            if getattr(m, 'far2', None) is not None:
                shadow_split(m.far2, shadows, soft=True)
            dark += [(ei, t) for t in shadows.dark_tiles[n0:]]
        for ei in job:
            key, k, m, far = entries[ei]
            if getattr(m, 'floor', False):
                continue  # ground tiles stay as they are
            if far is not None and far is not m:
                bake(lv, far, (key, k), ao_solids, detail=0.0, band=False)  # far: flat
            if getattr(m, 'far2', None) is not None:
                bake(lv, m.far2, (key, k), ao_solids, detail=0.0, band=False)
            bake(lv, m, (key, k), ao_solids)
        # Chunk meshes (and their far versions, and the ground) are drawn
        # prelit; shared props are turned per instance, so lit at run time.
        for ei in job:
            _, _, m, far = entries[ei]
            night_mesh(m, nlight)
            light_mesh(m, shadows)
            if far is not None:
                night_mesh(far, nlight)
                light_mesh(far, shadows)
            if getattr(m, 'far2', None) is not None:
                night_mesh(m.far2, nlight)
                light_mesh(m.far2, shadows)
        for mm, b in zip(meshes, before):
            new = set(vars(mm)) - b - set(MESH_BAKED)
            if new:
                raise RuntimeError(f"bake_meshes: a stage set {sorted(new)}: add it to MESH_BAKED")
        return ([{a: getattr(mm, a) for a in MESH_BAKED if hasattr(mm, a)} for mm in meshes],
                dark, {k: v - st0.get(k, 0) for k, v in shadows.stats.items()
                       if v != st0.get(k, 0)})  # (only what this job added)

    M = nlight.reach + 2 * Solids.CELL  # reach of what a stage reads
    if BAKE_PREVIEW:
        M = 2 * Solids.CELL

    def key_of(job):
        meshes = distinct(job)
        pts = [q for mm in meshes for poly in mm.polys for q in poly[0]] or [(0.0, 0.0, 0.0)]
        x0, x1 = min(q[0] for q in pts), max(q[0] for q in pts)
        z0, z1 = min(q[2] for q in pts), max(q[2] for q in pts)

        def near(bx0, bz0, bx1, bz1, m):
            return bx0 < x1 + m and x0 - m < bx1 and bz0 < z1 + m and z0 - m < bz1
        lay = [(entries[ei][0], entries[ei][1],
                [next(i for i, mm in enumerate(meshes) if mm is x) for x in meshes_of(entries[ei])],
                entries[ei][3] is None, entries[ei][3] is entries[ei][2]) for ei in job]
        cols = [c for c in lv.cols if near(c['x0'], c['z0'], c['x1'], c['z1'], M)]
        segs = [sg[:3] for sg in lv.segs if near(min(sg[0][0], sg[1][0]), min(sg[0][2], sg[1][2]),
                                                 max(sg[0][0], sg[1][0]), max(sg[0][2], sg[1][2]), M)]
        holes = [h for h in lv.holes if near(*h[:4], M)]
        chans = [S for S in lv.channels if near(*S.bbox, M)]
        lamps = [lp for lp in lv.lamps if near(lp[0], lp[2], lp[0], lp[2], M)]
        casters = [(shadows.casters[k][:2], k in shadows.ground_skip)
                   for k in shadows.near([(x0 - 0.1, 0, z0 - 0.1), (x1 + 0.1, 0, z1 + 0.1)])]
        under = any(getattr(mm, 'under', False) for mm in meshes)
        return canon(lay, meshes, cols, segs, holes, chans, lamps, casters,
                     lv.glows if under else None)
    with stage_timer('meshes: keys'):
        keys = [key_of(job) for job in jobs]
    with stage_timer('meshes: shadows, AO, light'):
        res = cached_map('meshes', run, jobs, keys)
    dark = []
    for job, (attrs, dk, stats) in zip(jobs, res):
        for mm, a in zip(distinct(job), attrs):
            for k, v in a.items():
                setattr(mm, k, v)
        dark += dk
        for k, v in stats.items():
            shadows.stats[k] = shadows.stats.get(k, 0) + v
    dark.sort(key=lambda d: d[0])  # (stable: in each entry's own order)
    shadows.dark_tiles += [t for _, t in dark]


def emit_level(lv, out, mesh_names):
    p = 'k_' + ident(lv.name)
    x0, z0, x1, z1 = lv.bounds
    cell = lv.cell
    gw = int(math.ceil((x1 - x0) / cell))
    gh = int(math.ceil((z1 - z0) / cell))

    # colliders (pipes, loops and lofts: their shapes first)
    shapes = [c['shape'] for c in lv.cols if c.get('shape')]
    if shapes:
        out.append(f"static const lvl_shape_t {p}_shapes[] = {{")
        for e in shapes:
            out.append("    {%s, %d}," % (", ".join(cfloat(v) for v in (
                *e['o'], *e['d'], *e['w'], e['len'], e['r0'], e['r1'], e['floor'],
                e['width'], e['offset'], e['dr'], e['dh'])), e['flags']))
        out.append("};")
    # sweeps: their paths and stations
    sweeps = []
    for c in lv.cols:
        if c.get('sweep') is not None and all(c['sweep'] is not S for S in sweeps):
            sweeps.append(c['sweep'])
    for k, S in enumerate(sweeps):
        out.append(f"static const lvl_piece_t {p}_sweep{k}_pieces[] = {{")
        for pc in S.pieces:
            out.append("    {%s}," % ", ".join(cfloat(v) for v in pc))
        out.append("};")
        out.append(f"static const lvl_station_t {p}_sweep{k}_st[] = {{")
        for st in S.st:
            out.append("    {%s, %s, %s, %s}," % (cfloat(st[0]), cfloat(st[1]), cfloat(st[2]), ", ".join(
                "{%s, %s}" % (cfloat(v[0]), cfloat(v[1])) for v in st[3:])))
        out.append("};")
    if sweeps:
        out.append(f"static const lvl_sweep_t {p}_sweeps[] = {{")
        for k, S in enumerate(sweeps):
            out.append(f"    {{{S.kind}, {S.flags}, {len(S.pieces)}, {len(S.st)}, "
                       f"{p}_sweep{k}_pieces, {p}_sweep{k}_st}},")
        out.append("};")
    out.append(f"static const lvl_col_t {p}_cols[] = {{")
    ns = 0
    for c in lv.cols:
        ref = "NULL"
        if c.get('shape'):
            ref = f"&{p}_shapes[{ns}]"
            ns += 1
        sref, i0, i1 = "NULL", 0, 0
        if c.get('sweep') is not None:
            sref = f"&{p}_sweeps[{next(k for k, S in enumerate(sweeps) if S is c['sweep'])}]"
            i0, i1 = c['i0'], c['i1']
        out.append("    {%d, %d, %d, %d, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %d, %d}," % (
            c['kind'], c['dir'], c['walls'], c['flags'], cfloat(c['x0']),
            cfloat(c['z0']), cfloat(c['x1']), cfloat(c['z1']), cfloat(c['y0']),
            cfloat(c['y1']), cfloat(c['r']), cfloat(c['h']), cfloat(c['a']),
            cfloat(c['b']), cfloat(c['c']), cfloat(c['k']), ref, sref, i0, i1))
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
    n_under = n_deep = 0
    for mesh, lod in lv.meshes:  # lod: the far version, or None
        if getattr(mesh, 'under', False):
            # a tunnel's piece: a chunk of its own, after the grid's
            by_chunk[cw * chh + n_under] = [(mesh, lod)]
            n_under += 1
            continue
        if getattr(mesh, 'deep', False):
            # a channel's floor piece: one of its own, after the tunnels'
            by_chunk[DEEP_KEY + n_deep] = [(mesh, lod)]
            n_deep += 1
            continue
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
            m.floor = True
            m.rect = (fx0, fz0, fx1, fz1)
            by_chunk.setdefault(chunk_of((fx0 + fx1) / 2, (fz0 + fz1) / 2),
                                []).insert(0, (m, m))
    cut_graffiti(lv)
    # The sun's shadows: cut every level mesh along them (near and far
    # versions, the ground).
    shadows = Shadows(lv)
    solids = Solids(lv)
    ao_solids = Solids(lv, strips=False)
    # small casters' ground shadows: decals (before the ground's split,
    # which then leaves them out)
    shadow_decals = ground_shadow_decals(lv, shadows, solids)
    lv.stats['shadow_decals'] = len(shadow_decals)
    prop_vis = {id(pr): v for pr, v in zip(lv.props, prop_sun(lv, shadows))}
    nlight = NightLight(lv, solids)
    prop_lamp = {}
    for pr in lv.props:
        name, x, y, z = pr[:4]
        top = max(q[1] for poly in lv.shared[name].polys for q in poly[0])
        prop_lamp[id(pr)] = nlight.lamp_share((x, y + top * 0.5, z))
    for line, top, bottom, _ in lv.shafts:
        # sunlight through a gap: lit at its top and down its middle
        for f in (0.0, 0.5):
            q = tuple(top[i] + (bottom[i] - top[i]) * f for i in range(3))
            if point_vis(shadows, q, shadows.to_sun) < 0.5:
                raise LevelError(f"line {line}: shaft: no sun at {tuple(round(v, 1) for v in q)}")
    # Each chunk's meshes, in jobs (parallel, cached: bake_meshes): their
    # shadows, then their colours (occlusion, tint, wear; a tunnel's
    # own), then the night and the sun.
    lv.near_index()
    bake_meshes(lv, by_chunk, shadows, ao_solids, nlight)
    lv.stats.update({'shadow_' + k: v for k, v in shadows.stats.items()})
    for name, m in sorted(lv.shared.items()):
        bake(lv, m, name, solids, prop=True)
    decal_rows = []
    for d in lv.decals:
        c, u, v, n = d['c'], d['u'], d['v'], d['n']
        # On a face: solid just behind it and open just in front, at the
        # middle and at each corner (2 cm in from the corner).
        pts = [c]
        for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            ku, kv = su * (1 - 0.02 / d['w'] * 2), sv * (1 - 0.02 / d['h'] * 2)
            pts.append([c[i] + u[i] * ku + v[i] * kv for i in range(3)])
        for q in pts:
            back = [q[i] - n[i] * (DECAL_LIFT + DECAL_CHECK) for i in range(3)]
            front = [q[i] + n[i] * (DECAL_CHECK - DECAL_LIFT) for i in range(3)]
            if not solids.solid(*back) or solids.solid(*front):
                raise LevelError(f"line {d['line']}: decal {d['tex']} isn't on a "
                                 f"surface facing that way at ({q[0]:.2f}, {q[1]:.2f}, {q[2]:.2f})")
        bright = 1.0 - AO_STRENGTH * occlusion(solids, c, n)
        decal_rows.append((d, max(1, min(255, int(round(bright * 255))))))
    lv.stats['decals'] = len(decal_rows)
    contacts = contact_runs(lv, solids)
    lv.stats['contact_runs'] = len(contacts)
    insts = []    # (mesh symbol, x, y, z, yaw, sun, lamp, lods)
    groups = []   # (center, radius, size, first, n)
    chunks = []   # (center, radius, group_first, n_groups, shade_first, shade_n, top)
    chunk_keys = []  # per keyed chunk: (grid key, aabb x0 y0 z0 x1 y1 z1)
    mesh_defs = []
    # shared meshes (trees, bushes, signs): defined once, placed by
    # instances; and their level 2 (prop_lo), if it's simpler
    shared_sym, shared_bounds, shared_lo = {}, {}, {}
    for name, m in sorted(lv.shared.items()):
        sym = f"{p}_s_{name}"
        shared_sym[name] = sym
        mesh_defs.append((sym, m.tris, 0, True))
        pts = [q for t in m.tris for q in t[0]]
        shared_bounds[name] = bounds_sphere(pts)
        lo = prop_lo(m)
        if lo is not None:
            shared_lo[name] = f"{sym}_lo"
            mesh_defs.append((f"{sym}_lo", lo.tris, 0, False))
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
                                  f32(-half + j * size), 0, 255, 0, LOD_ALL))
            pts += [(-half, 0, -half), (half, 3, half)]
        for name, x, y, z, yaw in lv.insts_fixed:
            if name not in mesh_names:
                raise LevelError(f"prop: no mesh named {name!r} in game/meshes.h")
            insts.append((f"&mesh_{name}", x, y, z, yaw, 255, 0, LOD_ALL))
            pts += [(x - 8, y - 1, z - 8), (x + 8, y + 4, z + 8)]
        c, r = bounds_sphere(pts)
        groups.append((c, r, LOD_NEVER, first, len(insts) - first))
        chunks.append((c, r, len(groups) - 1, 1, 0, 0, 0.0))
    n_over = 0
    ground_over = {}
    if lv.ground != 'none':
        ground_over = ground_overlays(lv, shadows, x0, z0, chunk, cw, chh)
        for key in ground_over:
            by_chunk.setdefault(key, [])

    class _Over:
        pass
    top_tris = []     # every level-0 triangle and placed prop (BAKE_TOPDOWN)
    sky_objects = []  # what the skylines look at: (triangles, lit)
    ground_acc = [0.0, [0.0] * 3, [0.0] * 3]  # the ground's mean colour
    lod_tris = [0, 0, 0]  # triangles at each level, over the level
    for key in sorted(by_chunk):
        entries = by_chunk[key]
        props = props_by_chunk.get(key, [])
        # The chunk's objects: (radius, parts), each part (lods, tris,
        # textured) or a prop instance (lods, shared symbol, prop).
        objs = []
        for m, far in entries:
            tris = m.tris
            if not tris:
                continue
            _, r = bounds_sphere([q for t in tris for q in t[0]])
            floor = getattr(m, 'floor', False)
            if floor:
                lv.stats['ground_tris'] = lv.stats.get('ground_tris', 0) + len(tris)
                for t in tris:
                    w = tri_area(t)
                    ground_acc[0] += w
                    for i in range(3):
                        ground_acc[1][i] += tri_day(t)[i] * w
                        ground_acc[2][i] += (t[4][0] if len(t) > 4 else tri_day(t))[i] * w
            l1 = tris if far is None or far is m else far.tris
            l2 = None
            if floor:
                # a ground tile's simplified level: one quad (T-junctions
                # with finer neighbours: far off, a stray pixel), its
                # area-weighted colour (sun and shadow baked in)
                r = max(r, 0.7 * chunk)
                q = ground_quad(m.rect, tris)
                if q is not None and len(q) < len(tris):
                    l1 = q
            under = getattr(m, 'under', False)
            if getattr(m, 'far2', None) is not None:
                l2 = m.far2.tris  # its own furthest version (not a box)
            elif not floor and not under and len(l1) > BOX_TRIS and not getattr(m, 'no_box', False):
                bm = box_mesh_of(l1)
                l2 = bm.tris
            if not floor and not under:
                sky_objects.append((l1, None))
            if l1 is tris:
                parts = [(3 if l2 else LOD_ALL, tris, True)]
            else:
                parts = [(1, tris, True), (2 if l2 else 6, l1, False)]
            if l2:
                parts.append((4, l2, False))
            # (lod_r: the radius its LOD levels go by, if not its own)
            objs.append((getattr(m, 'lod_r', r), parts))
        for pr in props:
            name, x, y, z, yaw, _ = pr
            (cx_, cy_, cz_), r = shared_bounds[name]
            sun_b = max(0, min(255, int(round(prop_vis.get(id(pr), 1.0) * 255))))
            lamp_b = max(0, min(255, int(round(prop_lamp.get(id(pr), 0.0) * 255))))
            lo = shared_lo.get(name)
            inst = (x, y, z, yaw, sun_b, lamp_b)
            if lo:
                parts = [(3, ('prop', shared_sym[name], inst)),
                         (4, ('prop', lo, inst))]
            else:
                parts = [(LOD_ALL, ('prop', shared_sym[name], inst))]
            objs.append((r, parts))
            # the skylines see it placed (turned by its quarter turns)
            ca, sa = [(1, 0), (0, 1), (-1, 0), (0, -1)][yaw]
            placed = []
            for t in lv.shared[name].tris:
                q3 = tuple((x + ca * q[0] + sa * q[2], y + q[1], z - sa * q[0] + ca * q[2])
                           for q in t[0])
                placed.append((q3,) + tuple(t[1:]))
            sky_objects.append((placed, (prop_vis.get(id(pr), 1.0), prop_lamp.get(id(pr), 0.0))))
            top_tris += placed
        allpts = []
        drawn = []  # every level's triangles (chunk_pvs boxes)
        group_first = len(groups)
        by_class = {}
        for r, parts in objs:
            by_class.setdefault(lod_class(r), []).append((r, parts))
        for cls in sorted(by_class):
            members = by_class[cls]
            first = len(insts)
            gpts = []
            # level pieces: each mask's triangles merged, then the props
            by_mask = {}
            for _, parts in members:
                for part in parts:
                    if isinstance(part[1], tuple):
                        continue
                    lods, tris, textured = part
                    by_mask.setdefault((lods, textured), []).extend(tris)
            for (lods, textured), tris in sorted(by_mask.items()):
                for piece in split_pieces(tris):
                    sym = f"{p}_m{len(mesh_defs)}"
                    mesh_defs.append((sym, piece, 1, textured))
                    insts.append((f"&{sym}", 0.0, 0.0, 0.0, 0, 255, 0, lods))
                    gpts += [q for t in piece for q in t[0]]
                    drawn += piece
                    for lvl in range(3):
                        if lods >> lvl & 1:
                            lod_tris[lvl] += len(piece)
                    if lods & 1:
                        n_tris += len(piece)
                        top_tris += piece
            for _, parts in members:
                for part in parts:
                    if not isinstance(part[1], tuple):
                        continue
                    lods, (_, sym, (x, y, z, yaw, sun_b, lamp_b)) = part
                    insts.append((f"&{sym}", x, y, z, yaw, sun_b, lamp_b, lods))
                    name = sym[len(p) + 3:].removesuffix('_lo')
                    (cx_, cy_, cz_), r = shared_bounds[name]
                    gpts += [(x + cx_ + dx, y + cy_ + dy, z + cz_ + dz)
                             for dx, dy, dz in ((-r, -r, -r), (r, r, r))]
                    if lods & 1:
                        n_tris += len(lv.shared[name].tris)
            radii = [r for r, _ in members]
            size = math.sqrt(min(radii) * max(radii)) if lv.lod else LOD_NEVER
            c, r = bounds_sphere(gpts)
            groups.append((c, r, size, first, len(insts) - first))
            allpts += gpts
        # shadow overlays: drawn after all the level (game.c draw_level)
        tris_all = [t for m, _ in entries for t in m.tris]
        g = _Over()
        g.overlays = ground_over.get(key, [])
        over = [t for m, _ in entries for t in overlay_tris(m)] + overlay_tris(g)
        shade_first = len(insts)
        for piece in split_pieces(over):
            sym = f"{p}_m{len(mesh_defs)}"
            mesh_defs.append((sym, piece, 2, False))
            insts.append((f"&{sym}", 0.0, 0.0, 0.0, 0, 255, 0, LOD_ALL))
            allpts += [q for t in piece for q in t[0]]
            n_over += len(piece)
        shade_n = len(insts) - shade_first
        if not allpts:
            allpts = [(x0, 0.0, z0)]
        c, r = bounds_sphere(allpts)
        # (top: a tunnel's highest point; 0 for the rest, open to the sky:
        # game.c culls a tunnel where the fog's end dithers out)
        chunks.append((c, r, group_first, len(groups) - group_first, shade_first, shade_n,
                       max(q[1] for q in allpts) if cw * chh <= key < DEEP_KEY else 0.0))
        # boxes round what it draws (every level, props), for chunk_pvs
        def aabb(pts):
            return tuple(min(q[i] for q in pts) for i in range(3)) + \
                   tuple(max(q[i] for q in pts) for i in range(3))
        boxes = [aabb(t[0]) for t in drawn + over]
        for name, x, y, z, yaw, _ in props:  # (their level 2: inside)
            (cx, cy, cz), r = shared_bounds[name]
            boxes.append((x + cx - r, y + cy - r, z + cz - r,
                          x + cx + r, y + cy + r, z + cz + r))
        boxes = sorted(set(boxes))
        if not boxes:
            boxes = [(c[0], c[1], c[2], c[0], c[1], c[2])]
        whole = tuple(min(b[i] for b in boxes) for i in range(3)) + \
            tuple(max(b[i] for b in boxes) for i in range(3, 6))
        chunk_keys.append((key, [whole] + boxes))
    lv.stats.update(lod_tris='/'.join(str(v) for v in lod_tris), groups=len(groups))
    for spec in os.environ.get('BAKE_TOPDOWN', '').split(';'):
        # LEVEL:x0,z0,x1,z1:m per pixel:OUT.png (make area)
        parts = spec.split(':', 3)
        if len(parts) == 4 and parts[0] == lv.name:
            with stage_timer('top-down picture'):
                topdown_png(top_tris, [float(v) for v in parts[1].split(',')],
                            float(parts[2]), parts[3])
    # Skylines: the distant scene round each one.
    sky_rows = []
    ground = ((0, 0, 0), (0, 0, 0))
    if lv.skylines and not BAKE_PREVIEW:
        w = max(ground_acc[0], 1e-9)
        ground = (tuple(int(round(v / w)) for v in ground_acc[1]),
                  tuple(int(round(v / w)) for v in ground_acc[2]))
        if ground_acc[0] <= 0:
            g = MATS['grass'][0]
            ground = (tuple(g), tuple(int(v * 0.2) for v in g))
        ridge = backdrop_ridge(lv) if lv.backdrop else None
        # (in parallel, cached: each reads only these; the objects' repr is
        # exact, and their texture isn't looked at)
        seen = hashlib.sha256(repr(sky_objects).encode()).hexdigest()
        with stage_timer('skylines'):
            sky_rows = cached_map('skyline', lambda sky: skyline_bake(
                lv, sky, sky_objects, ground, ridge, shadows), lv.skylines,
                [f"{seen}|{canon(sky, ground, ridge)}" for sky in lv.skylines])
        lv.stats['skylines'] = len(sky_rows)
    if len(chunks) > MAX_CHUNKS:
        raise LevelError(f"{len(chunks)} render chunks, more than game.c's "
                         f"DRAWN_CHUNKS_MAX ({MAX_CHUNKS})")
    if len(groups) > MAX_GROUPS:
        raise LevelError(f"{len(groups)} LOD groups, more than game.c's "
                         f"LOD_MAX_GROUPS ({MAX_GROUPS})")
    lv.stats.update(chunks=len(chunks), pieces=len(mesh_defs), tris=n_tris,
                    shadow_tris=n_over)
    pvs_rows, pvs_hi, pvs_ceil, pvs_under, pvs_index, pit_index = [], [], [], [], [], []
    deep_rows, deep_index, deep_y = [], [], []
    if chunk_keys and len(chunk_keys) == len(chunks) and not BAKE_PREVIEW:
        with stage_timer('chunk pvs'):
            pvs_rows, pvs_hi, pvs_ceil, pw, ph = chunk_pvs(lv, chunk_keys)
        pvs_rows, pvs_hi, pvs_under, pvs_index, pit_index = under_pvs(
            lv, by_chunk, chunks, chunk_keys, pvs_rows, pvs_hi, pvs_ceil, pw, ph, cw * chh)
        lv.stats['pvs_under_rows'] = len(pvs_under)
        with stage_timer('deep pvs'):
            deep_rows, deep_index, deep_y = deep_pvs(
                lv, chunk_keys, pvs_rows, pvs_under, pit_index, pw, ph, cw * chh)
        lv.stats['pvs_deep_rows'] = len(deep_rows)

    night_syms = set()
    for sym, piece, prelit, textured in mesh_defs:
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
        vsym = "NULL"
        for t in piece:
            (a, b, c), col = t[0], t[1]
            if t[2] is not None:
                vc = t[2]
                col = tuple(sum(v[i] for v in vc) // 3 for i in range(3))
            out.append(f"    {{{{{verts[a]}, {verts[b]}, {verts[c]}}}, {rgb565(col)}}},")
        out.append("};")
        if any(t[2] is not None and len(set(t[2])) > 1 for t in piece):
            vsym = f"{sym}_c"
            out.append(f"static const color_t {vsym}[] = {{")
            for t in piece:
                vc = t[2] if t[2] is not None else (t[1],) * 3
                out.append("    " + ", ".join(rgb565(v) for v in vc) + ",")
            out.append("};")
            lv.stats['gouraud_tris'] = lv.stats.get('gouraud_tris', 0) + sum(
                1 for t in piece if t[2] is not None and len(set(t[2])) > 1)
        tsym, usym = "NULL", "NULL"
        if textured and any(t[3] is not None for t in piece):
            tsym, usym = f"{sym}_tm", f"{sym}_uv"
            tm, uv = [], []
            for t in piece:
                tm_t, uv_t = tri_texture(t)
                tm.append(tm_t)
                uv.append(uv_t)
            out.append(f"static const uint8_t {tsym}[] = {{")
            for i in range(0, len(tm), 8):
                out.append("    " + ", ".join(f"{a}, {b}" for a, b in tm[i:i + 8]) + ",")
            out.append("};")
            out.append(f"static const int16_t {usym}[] = {{")
            for q in uv:
                out.append("    " + ", ".join(str(v) for v in q) + ",")
            out.append("};")
            lv.stats['tex_tris'] = lv.stats.get('tex_tris', 0) + sum(
                1 for t in piece if t[3] is not None)
        if prelit == 1 and all(len(t) > 4 for t in piece):
            # the night's colours (night_mesh), as the day's
            night_syms.add(sym)
            out.append(f"static const color_t {sym}_nc[] = {{")
            for i in range(0, len(piece), 8):
                out.append("    " + ", ".join(rgb565(t[4][0]) for t in piece[i:i + 8]) + ",")
            out.append("};")
            nv = "NULL"
            if any(t[4][1] is not None and len(set(t[4][1])) > 1 for t in piece):
                nv = f"{sym}_nv"
                out.append(f"static const color_t {nv}[] = {{")
                for t in piece:
                    vc = t[4][1] if t[4][1] is not None else (t[4][0],) * 3
                    out.append("    " + ", ".join(rgb565(v) for v in vc) + ",")
                out.append("};")
            ns = "NULL"
            if tsym != "NULL":
                ns = f"{sym}_ns"
                shades = []
                for t in piece:
                    if t[3] is None:
                        shades.append(0)
                        continue
                    base = TEXINFO[t[3]][3]
                    col = t[4][0]
                    if t[4][1] is not None:
                        col = tuple(sum(c[i] for c in t[4][1]) / 3 for i in range(3))
                    shades.append(gen_textures.shade_level(lum(col) / lum(base)))
                arr(ns, 'uint8_t', shades)
            out.append(f"static const mesh_night_t {sym}_n = {{{sym}_nc, {nv}, {ns}}};")
            lv.stats['night_tris'] = lv.stats.get('night_tris', 0) + len(piece)
        c, r = bounds_sphere(vl)
        out.append(f"static const mesh_t {sym} = {{{sym}_v, {sym}_t, {len(vl)}, "
                   f"{len(piece)}, {{{cfloat(c[0])}, {cfloat(c[1])}, {cfloat(c[2])}}}, {cfloat(r)}, {vsym}, {prelit}, "
                   f"{tsym}, {usym}}};")

    out.append(f"static const lvl_inst_t {p}_insts[] = {{")
    for sym, x, y, z, yaw, sun_b, lamp_b, lods in insts:
        nsym = f"&{sym[1:]}_n" if sym[1:] in night_syms else "NULL"
        out.append(f"    {{{sym}, {cfloat(x)}, {cfloat(y)}, {cfloat(z)}, {yaw}, {sun_b}, "
                   f"{lamp_b}, {lods}, {nsym}}},")
    if not insts:
        out.append("    {0}")
    out.append("};")
    out.append(f"static const lvl_group_t {p}_groups[] = {{")
    for c, r, size, first, n in groups:
        out.append(f"    {{{cfloat(c[0])}, {cfloat(c[1])}, {cfloat(c[2])}, {cfloat(r)}, "
                   f"{cfloat(size)}, {first}, {n}}},")
    if not groups:
        out.append("    {0}")
    out.append("};")
    out.append(f"static const lvl_chunk_t {p}_chunks[] = {{")
    for c, r, gf, gn, sf, sn, top in chunks:
        out.append(f"    {{{cfloat(c[0])}, {cfloat(c[1])}, {cfloat(c[2])}, {cfloat(r)}, "
                   f"{cfloat(top)}, {gf}, {gn}, {sf}, {sn}}},")
    out.append("};")

    stride = (len(chunks) + 7) // 8
    if pvs_rows:
        out.append(f"static const uint8_t {p}_pvs[] = {{")
        # the high tier, underground, then deep in a channel
        for row in pvs_rows + pvs_hi + pvs_under + deep_rows:
            out.append("    " + ", ".join(f"0x{b:02X}" for b in row) + ",")
        out.append("};")
        arr(f"{p}_pvs_ceil", 'uint8_t', pvs_ceil)
        under_c = pit_c = "NULL"
        if any(v != 255 for v in pvs_index):
            arr(f"{p}_pvs_under", 'uint8_t', pvs_index)
            under_c = f"{p}_pvs_under"
        if any(v != 255 for v in pit_index):
            arr(f"{p}_pvs_pit", 'uint8_t', pit_index)
            pit_c = f"{p}_pvs_pit"
        deep_c = "NULL, NULL"
        if deep_rows:
            base = 2 * pw * ph + len(pvs_under)
            arr(f"{p}_pvs_deep", 'uint16_t', [base + v if v >= 0 else 0xFFFF for v in deep_index])
            arr(f"{p}_pvs_deep_y", 'int8_t', deep_y)
            deep_c = f"{p}_pvs_deep, {p}_pvs_deep_y"
        pvs_c = (f"{p}_pvs, {p}_pvs_ceil, {pw}, {ph}, {cfloat(PVS_CELL)}, {stride}, "
                 f"{cfloat(PVS_HI)}, {under_c}, {pit_c}, {deep_c}")
    else:
        pvs_c = "NULL, NULL, 0, 0, 0.0f, 0, 0.0f, NULL, NULL, NULL, NULL"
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
    # skylines (skyline_bake): per column, the near layer's top (dm), its
    # distance (SKY_D m), its colour day and night; the far layer's top and
    # distance (SKY_D2 m)
    back_day, back_night = backdrop_colours(lv)
    sky_c = []
    for k, (near_cols, far_cols) in enumerate(sky_rows):
        sp = f"{p}_sky{k}"
        arr(f"{sp}_h", 'int16_t', [h for h, _, _, _ in near_cols])
        arr(f"{sp}_d", 'uint8_t', [d for _, d, _, _ in near_cols])
        arr(f"{sp}_day", 'color_t', [rgb565(c) for _, _, c, _ in near_cols])
        arr(f"{sp}_night", 'color_t', [rgb565(c) for _, _, _, c in near_cols])
        arr(f"{sp}_h2", 'int16_t', [h for h, _ in far_cols])
        arr(f"{sp}_d2", 'uint8_t', [d for _, d in far_cols])
        x, y, z, _ = lv.skylines[k]
        sky_c.append(f"{{{cfloat(x)}, {cfloat(y)}, {cfloat(z)}, {sp}_h, {sp}_d, "
                     f"{sp}_day, {sp}_night, {sp}_h2, {sp}_d2}}")
    table(f"{p}_skylines", 'lvl_skyline_t', sky_c)
    table(f"{p}_areas", 'lvl_area_t',
          [f"{{{cstr(n)}, {s}}}" for n, s in lv.area_rows])
    table(f"{p}_gaps", 'lvl_gap_t',
          ["{%s, %s, %d}" % (cstr(n), ", ".join(cfloat(v) for v in a + b), hid)
           for n, a, b, hid in lv.gaps])
    table(f"{p}_challenges", 'lvl_challenge_t',
          ["{%s, %s, %d, %d, %d, %s, %d, %d, %du, %d, %d, %s, %s, %s}" % (
              cstr(c['name']), cstr(c['intro']), c['kind'], c['area'],
              c['spawn'], c['trick'], c['gap'], c['seg'], c['target'],
              c['time'], c['clean'], *(cfloat(v) for v in c['at'])) for c in lv.ch_rows])
    table(f"{p}_zones", 'lvl_zone_t',
          ["{%s}" % ", ".join(cfloat(v) for v in z) for z in lv.zones])
    table(f"{p}_lifts", 'lvl_lift_t',
          ["{%s, %d, %d}" % (", ".join(cfloat(v) for v in l[:4]), l[4], l[5])
           for l in lv.lift_rows])
    table(f"{p}_fly", 'lvl_fly_t',
          ["{%s}" % ", ".join(cfloat(v) for v in f) for f in lv.fly])

    table(f"{p}_signs", 'lvl_sign_t',
          ["{%s, %s, %s, %s}" % (cstr(t), cfloat(x), cfloat(y), cfloat(z))
           for t, x, y, z in lv.signs])
    table(f"{p}_decals", 'lvl_decal_t',
          ["{%s, %s, %d, %d, {%d, %d, %d}, {%d, %d, %d}, DTEX_%s, DPAL_%s, %d}" % (
              ", ".join(cfloat(x) for x in d['c']),
              cfloat(math.hypot(d['hw'], d['hh']) / 1000), d['hw'], d['hh'],
              *d['q_n'], *d['q_u'], d['tex'].upper(),
              d['pal'].upper(), b) for d, b in decal_rows])
    table(f"{p}_contacts", 'lvl_contact_t',
          ["{%d, %d, %d, %d, %d}" % (round(x * 100), round(z * 100), round(y * 100),
                                     round(ln * 10), d | (soft << 2))
           for x, z, y, ln, d, soft in contacts])
    table(f"{p}_shafts", 'lvl_shaft_t',
          ["{%s}" % ", ".join(cfloat(v) for v in top + bottom + (hw,))
           for _, top, bottom, hw in lv.shafts])
    table(f"{p}_holes", 'lvl_hole_t',
          ["{%s}" % ", ".join(cfloat(v) for v in h) for h in lv.holes])
    # shadow decals: their textures (identical ones shared), then them
    tex_sym = {}
    for _, _, _, _, wl, hl, texels in shadow_decals:
        k = (wl, hl, texels)
        if k not in tex_sym:
            tex_sym[k] = f"{p}_shtex{len(tex_sym)}"
            out.append(f"static const uint8_t {tex_sym[k]}[] = {{")
            for i in range(0, len(texels), 16):
                out.append("    " + ", ".join(f"0x{v:02X}" for v in texels[i:i + 16]) + ",")
            out.append("};")
    lv.stats['shadow_decal_textures'] = len(tex_sym)
    table(f"{p}_lamps", 'lvl_lamp_t',
          ["{%s}" % ", ".join(cfloat(v) for v in lp[:4]) for lp in lv.lamps])
    table(f"{p}_glows", 'lvl_glow_t',
          ["{%s}" % ", ".join(cfloat(v) for v in g) for g in lv.glows])
    table(f"{p}_shadows", 'lvl_shadow_t',
          ["{%s, %s, %d, %d, %d, %d, %s, %d, %d}" % (
              ", ".join(cfloat(v) for v in c), cfloat(math.hypot(hw, hh)),
              round(hw * 1000), round(hh * 1000),
              round(rc * 16384), round(rs * 16384), tex_sym[(wl, hl, texels)], wl, hl)
           for c, hw, hh, (rc, rs), wl, hl, texels in shadow_decals])
    out.append(f"const level_t {p.replace('k_', 'k_level_', 1)} = {{")
    out.append(f"    {cstr(lv.name)}, {cfloat(x0)}, {cfloat(z0)}, {cfloat(x1)}, {cfloat(z1)},")
    out.append(f"    {cfloat(lv.fog[0])}, {cfloat(lv.fog[1])},")
    out.append(f"    {p}_cols, {len(lv.cols)}, {p}_segs, {len(lv.segs)},")
    out.append(f"    {cfloat(cell)}, {gw}, {gh}, {p}_col_start, {p}_seg_start, {p}_items,")
    out.append(f"    {p}_chunks, {len(chunks)}, {p}_groups, {len(groups)}, {p}_insts,")
    out.append(f"    {pvs_c},")
    out.append(f"    {p}_spawns, {len(lv.spawns)}, {p}_areas, {len(lv.area_rows)},")
    out.append(f"    {p}_gaps, {len(lv.gaps)}, {p}_challenges, {len(lv.ch_rows)},")
    out.append(f"    {p}_zones, {len(lv.zones)}, {p}_lifts, {len(lv.lift_rows)},")
    out.append(f"    {p}_holes, {len(lv.holes)},")
    out.append(f"    {p}_fly, {len(lv.fly)},")
    out.append(f"    {p}_signs, {len(lv.signs)},")
    out.append(f"    {p}_decals, {len(decal_rows)},")
    out.append(f"    {p}_contacts, {len(contacts)},")
    out.append(f"    {p}_shafts, {len(lv.shafts)},")
    out.append(f"    {p}_shadows, {len(shadow_decals)},")
    out.append(f"    {p}_lamps, {len(lv.lamps)},")
    out.append(f"    {p}_glows, {len(lv.glows)},")
    out.append(f"    {p}_skylines, {len(sky_rows)}, {rgb565(back_day)}, {rgb565(back_night)},")
    out.append(f"    {rgb565(ground[0])}, {rgb565(ground[1])}}};")


def lum(c):
    return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]


UV_ONE = 8  # raster.h R_MESH_UV_ONE: stored texture coordinates per texel


def wall_uv(p, n, k):
    """A point's planar texture coordinates (texels, before wrapping) on a
    surface of normal n: the plane of the normal's largest axis (tops: x,
    z; walls: u to the right as seen from in front, v down, so courses
    run level and lettering reads the right way round), anchored at the
    world's origin so coplanar neighbours line up."""
    ax = max(range(3), key=lambda i: abs(n[i]))
    if ax == 1:
        return p[0] * k, p[2] * k
    if ax == 0:
        return (-p[2] if n[0] > 0 else p[2]) * k, -p[1] * k
    return (p[0] if n[2] > 0 else -p[0]) * k, -p[1] * k


def cut_graffiti(lv):
    """Graffiti (`graffiti` items): each is a wall texture's variant with
    paint on it (tools/gen-textures.py GRAFFITI), w x h texels, so it
    covers one cell of a w x h grid over the wall's own texture
    coordinates (wall_uv): the cell holding `at`. That cell is cut out of
    the wall's polygons (on that face's plane, with that texture) and
    takes the variant, which lines up with the plain wall round it. The
    far (LOD) versions stay plain. Once per level."""
    if getattr(lv, 'graffiti_cut', False):
        return
    lv.graffiti_cut = True
    normals = Level.DECAL_NORMALS
    for line, tex, at, face in lv.graffiti:
        _, (gw, gh), k, _, _, wall = TEXINFO[tex]
        n = normals[face]
        ax = 0 if n[0] else 2
        u0, v0 = wall_uv(at, n, k)
        cu, cv = math.floor(u0 / gw), math.floor(v0 / gh)
        # the cell in world terms: along the wall (coordinate `along`) and up
        sgn = (-1 if n[0] > 0 else 1) if ax == 0 else (1 if n[2] > 0 else -1)
        along = 2 if ax == 0 else 0
        a0, a1 = sorted((cu * gw / (sgn * k), (cu + 1) * gw / (sgn * k)))
        y0, y1 = -(cv + 1) * gh / k, -cv * gh / k

        def on_face(pts, t):
            if t != wall:
                return False
            m = unit(poly_normal(pts))
            return (sum(m[i] * n[i] for i in range(3)) > 0.999 and
                    all(abs(q[ax] - at[ax]) < 0.02 for q in pts))
        hit = False
        for mesh, _ in lv.meshes:
            if not any(on_face(p[0], p[3]) for p in mesh.polys):
                continue
            for c, d in ((a0, 1), (a1, 1)):
                p0 = [0.0, 0.0, 0.0]
                p0[along] = c
                nn = [0.0, 0.0, 0.0]
                nn[along] = d
                mesh.split(tuple(p0), tuple(nn), pick=on_face)
            for c in (y0, y1):
                mesh.split((0.0, c, 0.0), (0.0, 1.0, 0.0), pick=on_face)
            for poly in mesh.polys:
                pts = poly[0]
                if not on_face(pts, poly[3]):
                    continue
                cx = sum(q[along] for q in pts) / len(pts)
                cy = sum(q[1] for q in pts) / len(pts)
                if a0 < cx < a1 and y0 < cy < y1:
                    poly[3] = tex
                    hit = True
        if not hit:
            raise LevelError(f"line {line}: graffiti {tex} isn't on a {wall} wall "
                             f"facing {face} at {at}")


def tri_uv(pts, n, tex):
    """Planar texture coordinates (texels) of a triangle's corners
    (wall_uv) at the texture's texels per metre, moved by whole textures
    so the smallest are in 0 .. its width / height."""
    _, (sw, sh), k = TEXINFO[tex][:3]
    uv = [wall_uv(p, n, k) for p in pts]
    su = math.floor(min(u for u, _ in uv) / sw) * sw
    sv = math.floor(min(v for _, v in uv) / sh) * sh
    return [(u - su, v - sv) for u, v in uv]


def tri_texture(t):
    """A triangle's (texture index, shade level) and its 6 stored texture
    coordinates (raster.h mesh_t.tmat, uv). The shade level is its colour
    (lit, for prelit meshes) against the palette's base (the texture's
    average when the shade is 1)."""
    pts, col, cc, tex = t[:4]
    if tex is None:
        return (255, 0), (0,) * 6
    idx, _, _, base = TEXINFO[tex][:4]
    if cc is not None:
        col = tuple(sum(c[i] for c in cc) / 3 for i in range(3))
    shade = gen_textures.shade_level(lum(col) / lum(base))
    n = poly_normal(pts)
    out = []
    for u, v in tri_uv(pts, n, tex):
        qu, qv = int(round(u * UV_ONE)), int(round(v * UV_ONE))
        if qu > 32767 or qv > 32767:
            raise LevelError(f"a {tex} triangle is too big to texture "
                             f"({u:.0f} x {v:.0f} texels)")
        out += [qu, qv]
    return (idx, shade), tuple(out)


def mesh_names_from_header(root):
    src = read(os.path.join(root, 'game', 'meshes.h'))
    return set(re.findall(r'extern const mesh_t mesh_([a-z0-9_]+);', src))


def convert(paths, root):
    tricks = trick_names(root)
    mesh_names = mesh_names_from_header(root)
    out = ["/* Generated by tools/gen-level.py from " +
           " ".join(os.path.relpath(p, root) for p in paths) +
           ". Do not edit by hand. */",
           '#include "decals.h"', '#include "level.h"', '#include "meshes.h"', '#include "tricks.h"', ""]
    levels = []
    for path in paths:
        n0 = len(BAKE_TIMES)
        try:
            with stage_timer('build'):
                lv = Level(parse(read(path)), tricks)
            with stage_timer('emit (all of it)'):
                emit_level(lv, out, mesh_names)
        except LevelError as e:
            raise LevelError(f"{path}: {e}")
        name = os.path.splitext(os.path.basename(path))[0]
        BAKE_TIMES[n0:] = [(f"{name}: {k}", v) for k, v in BAKE_TIMES[n0:]]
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
    if BAKE_STATS:
        sys.stderr.write("gen-level: cache (hits/all): %s%s\n" % (", ".join(
            f"{k} {h}/{h + m}" for k, (h, m) in sorted(BAKE_STATS.items())),
            "" if cache_dir() else " (off)"))
    where = os.environ.get('BAKE_TIMES', '')
    if where:  # 1: printed; else a file they're added to (make profile)
        lines = [f"gen-level: time {v:8.2f} s  {k}\n" for k, v in BAKE_TIMES]
        if where == '1':
            sys.stderr.write(''.join(lines))
        else:
            with open(where, 'a') as f:
                f.write(''.join(lines))


# The cache's pickles name this module's classes gen_level.X, whether it
# runs as a script or is imported (the converter's tests): either reads
# what the other wrote.
sys.modules.setdefault('gen_level', sys.modules[__name__])
for _v in list(globals().values()):
    if isinstance(_v, type) and _v.__module__ == __name__:
        _v.__module__ = 'gen_level'

if __name__ == '__main__':
    main()
