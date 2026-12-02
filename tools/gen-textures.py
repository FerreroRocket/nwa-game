#!/usr/bin/env python3
"""Surface textures: draws every level texture from code and writes them as
game/textures.c + game/textures.h (static const: flash; game/texcache.c
copies them to RAM at start).

    python3 tools/gen-textures.py                  # writes game/textures.[ch]
    python3 tools/gen-textures.py --preview OUT.png  # also a sheet (4x, tiled 2x2)

All original, made here from noise and simple patterns: asphalt, slabs,
pavers, granite, slate, concrete, brick, ramp panels, planks, plate and
painted metal, grass, earth, gravel, plaster, wall panels, stucco, leaves,
bark, glass, lane paint, and grimy variants of the common ones.

Every texture tiles (its noise is periodic, its patterns wrap). 16x16 or
32x32 texels, 4 bits a texel, indexing a 16-colour palette. Palettes are
shared: a grime variant uses its clean texture's. A palette is built round
a base colour (the material's colour in tools/gen-level.py) and scaled so
the clean texture's average is that colour: what the rasteriser draws
flat far away matches what it textures near. tools/gen-level.py reads
TEXTURES and PALETTES from here (texels per metre, palette base) for the
UVs and each triangle's shade level.

Deterministic: one seeded RNG per texture."""
import functools
import importlib.util
import math
import os
import random
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Shade levels the game pre-darkens each palette to (game/texcache.c): level
# k is SHADE0 + SHADE_STEP * k times the palette's colours.
SHADES = 16
SHADE0 = 0.2
SHADE_STEP = 0.06


def shade_level(f):
    """The shade level nearest a brightness factor f (lit / base)."""
    k = int(round((f - SHADE0) / SHADE_STEP))
    return max(0, min(SHADES - 1, k))


# --------------------------------------------------------------- noise ----

def value_noise(w, h, cells, rng):
    """Smooth value noise in [0, 1] on a w x h torus, `cells` lattice cells
    across (a power of two dividing w and h)."""
    cx, cy = cells, max(1, cells * h // w)
    lat = [[rng.random() for _ in range(cx)] for _ in range(cy)]
    out = [[0.0] * w for _ in range(h)]
    for y in range(h):
        fy = y * cy / h
        j0 = int(fy)
        ty = fy - j0
        ty = ty * ty * (3 - 2 * ty)
        for x in range(w):
            fx = x * cx / w
            i0 = int(fx)
            tx = fx - i0
            tx = tx * tx * (3 - 2 * tx)
            a = lat[j0 % cy][i0 % cx]
            b = lat[j0 % cy][(i0 + 1) % cx]
            c = lat[(j0 + 1) % cy][i0 % cx]
            d = lat[(j0 + 1) % cy][(i0 + 1) % cx]
            out[y][x] = (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty
    return out


def fbm(w, h, rng, octaves=((4, 1.0), (8, 0.5), (16, 0.25))):
    """Sum of value-noise octaves (cells, weight), normalised to [0, 1]."""
    acc = [[0.0] * w for _ in range(h)]
    tot = 0.0
    for cells, wt in octaves:
        if cells > w:
            continue
        n = value_noise(w, h, cells, rng)
        tot += wt
        for y in range(h):
            for x in range(w):
                acc[y][x] += n[y][x] * wt
    lo = min(min(r) for r in acc)
    hi = max(max(r) for r in acc)
    return [[(v - lo) / (hi - lo + 1e-9) for v in r] for r in acc]


def white(w, h, rng):
    return [[rng.random() for _ in range(w)] for _ in range(h)]


class Tex:
    """A grid of palette indices. Indices 0..RAMP-1 are the palette's ramp
    (dark to light round the base), RAMP.. its accents."""
    RAMP = 12

    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [[0] * w for _ in range(h)]

    def ramp(self, field, lo=0, hi=RAMP - 1):
        """Indices lo..hi from a [0, 1] field."""
        for y in range(self.h):
            for x in range(self.w):
                v = min(0.999, max(0.0, field[y][x]))
                self.px[y][x] = lo + int(v * (hi - lo + 1))

    def set(self, x, y, i):
        self.px[y % self.h][x % self.w] = i

    def get(self, x, y):
        return self.px[y % self.h][x % self.w]

    def shift(self, x, y, d):
        """Moves a ramp texel d steps lighter (+) or darker (-)."""
        v = self.get(x, y)
        if v < self.RAMP:
            self.set(x, y, max(0, min(self.RAMP - 1, v + d)))

    def line(self, x0, y0, x1, y1, i):
        n = int(max(abs(x1 - x0), abs(y1 - y0))) + 1
        for k in range(n + 1):
            t = k / n
            self.set(int(round(x0 + (x1 - x0) * t)), int(round(y0 + (y1 - y0) * t)), i)


def contrast(field, k, mid=0.5):
    return [[min(1.0, max(0.0, mid + (v - mid) * k)) for v in r] for r in field]


def add(a, b, wb):
    return [[a[y][x] + b[y][x] * wb for x in range(len(a[0]))] for y in range(len(a))]


def norm(f):
    lo = min(min(r) for r in f)
    hi = max(max(r) for r in f)
    return [[(v - lo) / (hi - lo + 1e-9) for v in r] for r in f]


# ------------------------------------------------------------ patterns ----

def p_asphalt(rng, w=32):
    t = Tex(w, w)
    f = norm(add(fbm(w, w, rng, ((4, 1.0), (8, 0.6), (16, 0.5), (32, 0.4))), white(w, w, rng), 0.35))
    t.ramp(contrast(f, 0.8), 2, 9)
    for _ in range(w * w // 16):  # aggregate: light and dark stones
        x, y = rng.randrange(w), rng.randrange(w)
        t.set(x, y, 10 if rng.random() < 0.45 else 1)
    return t


def p_road_worn(rng, w=32):
    t = p_asphalt(rng, w)
    # a patch: a darker, smoother rectangle with a seam
    x0, y0, pw, ph = rng.randrange(w), rng.randrange(w), 12, 9
    for y in range(ph):
        for x in range(pw):
            if (x in (0, pw - 1)) and (y in (0, ph - 1)):
                continue  # rounded corners
            t.set(x0 + x, y0 + y, 4 + (t.get(x0 + x, y0 + y) > 6))
    # cracks: random walks
    for _ in range(3):
        x, y = rng.randrange(w), rng.randrange(w)
        for _ in range(14):
            t.set(x, y, 12)
            x += rng.choice((-1, 0, 1, 1))
            y += rng.choice((-1, 1, 1, 0))
    # an oil drip
    cx, cy = rng.randrange(w), rng.randrange(w)
    for y in range(-3, 4):
        for x in range(-4, 5):
            if x * x / 16 + y * y / 9 < 1 and rng.random() < 0.5:
                t.shift(cx + x, cy + y, -3)
    return t


def p_slabs(rng, w=32, n=2):
    """Square slabs, n per side, with dark joints and a tone each."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((8, 1.0), (16, 0.6), (32, 0.5)))
    s = w // n
    tones = [[rng.uniform(-0.12, 0.12) for _ in range(n)] for _ in range(n)]
    g = [[f[y][x] * 0.5 + 0.25 + tones[y // s][x // s] for x in range(w)] for y in range(w)]
    t.ramp(g, 1, 10)
    for k in range(n):
        for i in range(w):
            t.set(k * s, i, 12)
            t.set(i, k * s, 12)
    for _ in range(w // 3):  # chips and stains
        t.shift(rng.randrange(w), rng.randrange(w), -3)
    return t


def p_pavers(rng, w=32):
    """Running bond pavers 8 x 4 (gaps included)."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((8, 1.0), (32, 0.6)))
    for row in range(w // 4):
        off = 4 if row % 2 else 0
        for b in range(w // 8):
            tone = rng.uniform(-0.25, 0.25)
            for y in range(row * 4, row * 4 + 4):
                for x in range(b * 8 + off, b * 8 + off + 8):
                    if y == row * 4 or x == b * 8 + off:
                        t.set(x, y, 12)
                    else:
                        v = 0.5 + tone + (f[y][x % w] - 0.5) * 0.5
                        t.set(x, y, 1 + int(min(0.999, max(0, v)) * 10))
    return t


def p_granite(rng, w=32):
    """Speckled stone, one slab joint per tile."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (16, 0.3)))
    for y in range(w):
        for x in range(w):
            r = rng.random()
            if r < 0.08:
                t.set(x, y, 3)
            elif r > 0.93:
                t.set(x, y, 8)
            else:
                t.set(x, y, 4 + int(f[y][x] * 3.99))
    for i in range(w):
        t.set(0, i, 12)
        t.set(i, 0, 12)
    return t


def p_slate(rng, w=32):
    """Slate flags: big slabs with soft cleft layers and a joint."""
    t = Tex(w, w)
    n = fbm(w, w, rng, ((4, 1.0), (8, 0.5), (16, 0.2)))
    band = 0.0
    for y in range(w):
        if y % 6 == 0:
            band = rng.uniform(-0.12, 0.12)
        for x in range(w):
            v = 0.5 + band + (n[y][x] - 0.5) * 0.5
            t.set(x, y, 3 + int(min(0.999, max(0, v)) * 6))
    for i in range(w):
        t.set(i, 0, 2)
        t.set(0, i, 2)
    return t


def p_concrete(rng, w=32, grime=False):
    """Cast concrete: soft mottling, panel seams, tie holes."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.7), (16, 0.4), (32, 0.35)))
    t.ramp(contrast(f, 0.7), 2, 9)
    for i in range(w):
        t.set(i, 0, 12)
        t.set(0, i, 12)
    for (x, y) in ((w // 4, w // 4), (3 * w // 4, w // 4), (w // 4, 3 * w // 4),
                   (3 * w // 4, 3 * w // 4)):
        t.set(x, y, 13)
    for _ in range(w // 2):
        t.shift(rng.randrange(w), rng.randrange(w), rng.choice((-2, 2)))
    if grime:
        g = fbm(w, w, rng, ((4, 1.0), (8, 0.5)))
        for x in range(w):  # rain streaks down from the top
            if rng.random() < 0.3:
                ln = rng.randrange(w // 3, w)
                for y in range(ln):
                    t.shift(x, y, -2 if y < ln * 0.6 else -1)
        for y in range(w):
            for x in range(w):
                if g[y][x] > 0.72:
                    t.shift(x, y, -2)
                if g[y][x] > 0.93:
                    t.set(x, y, 14)
    return t


def p_smooth(rng, w=32, grime=False):
    """Skatepark concrete: smooth, trowel sweeps, a hairline crack; grime:
    wheel marks and dark patches."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.4)))
    t.ramp(contrast(f, 0.5), 3, 8)
    for _ in range(4):  # trowel arcs
        cx, cy, r = rng.randrange(w), rng.randrange(w), rng.uniform(6, 14)
        a0 = rng.uniform(0, 6.28)
        for k in range(20):
            a = a0 + k * 0.06
            t.shift(int(cx + r * math.cos(a)), int(cy + r * math.sin(a)), 1)
    x, y = rng.randrange(w), rng.randrange(w)
    for _ in range(8):  # a faint hairline crack
        t.shift(x, y, -2)
        x += rng.choice((1, 1, 0))
        y += rng.choice((-1, 0, 1))
    if grime:
        for _ in range(2):  # wheel marks: soft dark curves
            y0, amp, ph = rng.randrange(w), rng.uniform(1, 3), rng.uniform(0, 6.28)
            for x in range(w):
                if rng.random() < 0.7:
                    t.shift(x, int(y0 + amp * math.sin(ph + x * 2 * math.pi / w)), -2)
        g = fbm(w, w, rng, ((4, 1.0), (8, 0.5)))
        for y in range(w):
            for x in range(w):
                if g[y][x] > 0.7:
                    t.shift(x, y, -2)
    return t


def p_brick(rng, w=32, grime=False):
    """Running bond, bricks 8 x 4 with mortar (index 13)."""
    t = Tex(w, w)
    f = white(w, w, rng)
    for row in range(w // 4):
        off = 4 if row % 2 else 0
        for b in range(w // 8):
            tone = rng.uniform(0.15, 0.85)
            for y in range(row * 4, row * 4 + 4):
                for x in range(b * 8 + off, b * 8 + off + 8):
                    if y == row * 4 + 3 or x == b * 8 + off + 7:
                        t.set(x, y, 13)
                    else:
                        v = tone + (f[y][x % w] - 0.5) * 0.35
                        t.set(x, y, 1 + int(min(0.999, max(0, v)) * 10))
    if grime:
        g = fbm(w, w, rng, ((4, 1.0), (8, 0.5)))
        for y in range(w):
            for x in range(w):
                if t.get(x, y) == 13:
                    if g[y][x] > 0.6:
                        t.set(x, y, 12)  # dark mortar
                elif g[y][x] > 0.55:
                    t.shift(x, y, -3)
                if rng.random() < 0.03:
                    t.set(x, y, 14)  # salt bloom
    return t


def p_ramp(rng, w=32):
    """Ramp surface panels: a seam across, screw rows, wheel scuffs."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (16, 0.3)))
    t.ramp(contrast(f, 0.6), 4, 9)
    for x in range(2, w, 6):
        t.set(x, 2, 13)
        t.set(x + 3, w // 2, 13)
    for _ in range(5):  # scuffs along the fall line
        x, y, ln = rng.randrange(w), rng.randrange(w), rng.randrange(4, 12)
        for k in range(ln):
            t.shift(x, y + k, -2)
    return t


def p_planks(rng, w=16):
    """Planks 4 wide running along v, grain, nail heads."""
    t = Tex(w, w)
    n = white(w, w, rng)
    for p in range(w // 4):
        tone = rng.uniform(0.2, 0.8)
        for y in range(w):
            for x in range(p * 4, p * 4 + 4):
                if x == p * 4:
                    t.set(x, y, 12)
                else:
                    g = 0.15 * math.sin(y * 0.9 + x * 2.1 + p) + (n[y][x] - 0.5) * 0.2
                    t.set(x, y, 1 + int(min(0.999, max(0, tone + g)) * 10))
        t.set(p * 4 + 2, rng.randrange(w), 13)
    return t


def p_plate(rng, w=16):
    """Diamond tread plate."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.5)))
    t.ramp(contrast(f, 0.5), 3, 7)
    for cy in range(0, w, 4):
        for cx in range(0, w, 4):
            ox = 2 if (cy // 4) % 2 else 0
            x, y = cx + ox, cy + 1
            if (cx // 4 + cy // 4) % 2:
                t.set(x, y, 11)
                t.set(x + 1, y + 1, 10)
                t.set(x + 2, y + 2, 1)
            else:
                t.set(x + 2, y, 11)
                t.set(x + 1, y + 1, 10)
                t.set(x, y + 2, 1)
    return t


def p_paint(rng, w=16):
    """Painted metal, chipped (bare metal shows: index 14) and scratched."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.5), (16, 0.3)))
    t.ramp(contrast(f, 0.5), 4, 9)
    g = fbm(w, w, rng, ((4, 1.0), (16, 0.6)))
    for y in range(w):
        for x in range(w):
            if g[y][x] > 0.82:
                t.set(x, y, 14)
            elif g[y][x] > 0.74:
                t.set(x, y, 2)
    x, y = rng.randrange(w), rng.randrange(w)
    for k in range(4):
        t.set(x + k, y + (k // 2), 14)
    return t


def p_grass(rng, w=16):
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.6), (16, 0.6)))
    t.ramp(f, 1, 9)
    for _ in range(w * w // 6):  # blades: light tips, dark roots
        x, y = rng.randrange(w), rng.randrange(w)
        t.set(x, y, 11)
        t.set(x, y + 1, 1)
    for _ in range(3):
        t.set(rng.randrange(w), rng.randrange(w), 13)  # a dry tuft
    return t


def p_earth(rng, w=16):
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.7), (16, 0.5)))
    t.ramp(f, 1, 9)
    for _ in range(w):
        x, y = rng.randrange(w), rng.randrange(w)
        t.set(x, y, 11)
        t.set(x + 1, y + 1, 0)
    return t


def p_gravel(rng, w=16):
    t = Tex(w, w)
    for y in range(w):
        for x in range(w):
            t.set(x, y, rng.choice((1, 3, 5, 6, 7, 8, 10, 11)))
    return t


def p_plaster(rng, w=16):
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.6), (16, 0.5)))
    t.ramp(contrast(f, 0.45), 3, 8)
    for _ in range(w // 2):
        t.shift(rng.randrange(w), rng.randrange(w), -2)
    return t


def p_panels(rng, w=32):
    """Precast wall panels, 16 x 16, a tone each, joints."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((8, 1.0), (32, 0.6)))
    tones = [[rng.uniform(-0.15, 0.15) for _ in range(2)] for _ in range(2)]
    t.ramp([[0.5 + tones[y // 16][x // 16] + (f[y][x] - 0.5) * 0.4 for x in range(w)]
            for y in range(w)], 2, 9)
    for i in range(w):
        for k in (0, 16):
            t.set(i, k, 12)
            t.set(k, i, 12)
    for x in range(w):  # a drip stain under each joint
        if x % 16 in (3, 4, 11):
            for y in range(1, 6):
                t.shift(x, y, -1)
    return t


def p_stucco(rng, w=16):
    t = Tex(w, w)
    f = norm(add(fbm(w, w, rng, ((4, 1.0), (8, 0.5))), white(w, w, rng), 0.8))
    t.ramp(contrast(f, 0.6), 3, 8)
    return t


def p_leaves(rng, w=16):
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.8), (16, 0.6)))
    t.ramp(contrast(f, 1.2), 0, 10)
    for _ in range(w * w // 8):
        t.set(rng.randrange(w), rng.randrange(w), 11)
    return t


def p_bark(rng, w=16):
    t = Tex(w, w)
    for x in range(w):
        tone = 0.5 + 0.3 * math.sin(x * 1.7) + rng.uniform(-0.15, 0.15)
        for y in range(w):
            v = tone + 0.15 * math.sin(y * 0.8 + x) + rng.uniform(-0.1, 0.1)
            t.set(x, y, 1 + int(min(0.999, max(0, v)) * 10))
    for x in range(0, w, 5):
        for y in range(w):
            if rng.random() < 0.8:
                t.set(x + (y // 6) % 2, y, 0)
    return t


def p_glass(rng, w=16):
    """Window glass: diagonal sky reflections over a dark interior."""
    t = Tex(w, w)
    for y in range(w):
        for x in range(w):
            d = (x + y) % w
            v = 0.3 + 0.5 * max(0.0, math.cos(d * 2 * math.pi / w)) ** 3
            t.set(x, y, 1 + int(min(0.999, v + rng.uniform(-0.05, 0.05)) * 10))
    return t


def p_lane(rng, w=16):
    """Road paint, worn through to the asphalt (index 12) here and there."""
    t = Tex(w, w)
    f = fbm(w, w, rng, ((4, 1.0), (8, 0.6), (16, 0.6)))
    t.ramp(contrast(f, 0.5), 5, 9)
    for y in range(w):
        for x in range(w):
            if f[y][x] < 0.1 or rng.random() < 0.02:
                t.set(x, y, 12)
    return t


# ------------------------------------------------------------ palettes ----

def mix(a, b, t):
    return tuple(a[i] * (1 - t) + b[i] * t for i in range(3))


def ramp_pal(base, lo=0.62, hi=1.32, warm=0.0, accents=(), soft=1.0):
    """A 12-step ramp from lo to hi times the base (dark end warmer/cooler
    by `warm`), then up to 4 accent colours (indices 12..15); `soft` < 1
    pulls every colour toward the base (less contrast: the dense textures,
    whose fine pattern would otherwise shimmer)."""
    out = []
    for i in range(Tex.RAMP):
        f = lo + (hi - lo) * i / (Tex.RAMP - 1)
        c = tuple(base[k] * f for k in range(3))
        if warm:
            d = (1 - i / (Tex.RAMP - 1)) * warm
            c = (c[0] * (1 + d), c[1], c[2] * (1 - d))
        out.append(c)
    out += list(accents)
    while len(out) < 16:
        out.append(base)
    if soft != 1.0:
        out = [mix(base, c, soft) for c in out]
    return out


# name: (base colour, ramp args): the base is the material's colour (gen-level
# MATS: tops, or the walls for buildings), which the clean texture averages.
PALETTES = {
    'asphalt': ((88, 90, 96), dict(lo=0.55, hi=1.6, accents=((40, 40, 44), (20, 20, 24)))),
    'lane': ((220, 214, 160), dict(lo=0.8, hi=1.12, accents=((80, 82, 88),))),
    'sidewalk': ((150, 148, 142), dict(accents=((92, 90, 86),), soft=0.8)),
    'pavers': ((176, 160, 136), dict(lo=0.7, hi=1.22, warm=0.06, accents=((110, 100, 86),), soft=0.6)),
    'granite': ((172, 170, 166), dict(lo=0.5, hi=1.3, accents=((120, 118, 116),), soft=0.7)),
    'slate': ((138, 142, 150), dict(lo=0.7, hi=1.25, accents=((80, 82, 90),), soft=0.75)),
    'concrete': ((182, 180, 172), dict(lo=0.72, hi=1.18, accents=((120, 118, 112), (70, 70, 70),
                                                                  (96, 100, 80)))),
    'parkconcrete': ((146, 146, 142), dict(lo=0.78, hi=1.18, accents=((90, 90, 88), (70, 68, 66)))),
    'brick': ((176, 96, 72), dict(lo=0.66, hi=1.3, warm=0.05, accents=((110, 100, 92), (190, 186, 176),
                                                                     (236, 232, 222)), soft=0.65)),
    'ramp': ((96, 136, 176), dict(lo=0.75, hi=1.2, accents=((60, 80, 100), (190, 194, 200)))),
    'wood': ((166, 120, 72), dict(lo=0.65, hi=1.25, warm=0.05, accents=((80, 56, 34), (60, 60, 64)))),
    'metal': ((150, 156, 166), dict(lo=0.6, hi=1.35, soft=0.7)),
    'yellow': ((236, 190, 48), dict(lo=0.75, hi=1.12, accents=((0, 0, 0), (0, 0, 0), (150, 150, 156)))),
    'red': ((200, 70, 60), dict(lo=0.75, hi=1.15, accents=((0, 0, 0), (0, 0, 0), (150, 150, 156)))),
    'blue': ((70, 120, 190), dict(lo=0.75, hi=1.15, accents=((0, 0, 0), (0, 0, 0), (150, 150, 156)))),
    'grass': ((96, 150, 80), dict(lo=0.6, hi=1.35, accents=((0, 0, 0), (170, 160, 90)))),
    'earth': ((132, 112, 84), dict(lo=0.65, hi=1.3, warm=0.05)),
    'roof': ((140, 136, 130), dict(lo=0.6, hi=1.3)),
    'plaster': ((176, 150, 120), dict(lo=0.8, hi=1.15)),
    'panels': ((128, 136, 156), dict(lo=0.75, hi=1.2, accents=((80, 84, 96),))),
    'stucco': ((196, 184, 156), dict(lo=0.85, hi=1.12)),
    'leaves': ((70, 130, 70), dict(lo=0.55, hi=1.35, accents=((130, 170, 80),))),
    'bark': ((110, 80, 56), dict(lo=0.55, hi=1.3)),
    'glass': ((60, 84, 112), dict(lo=0.8, hi=2.2)),
    'bldgbrick': ((168, 104, 80), dict(lo=0.66, hi=1.3, warm=0.05, accents=((110, 100, 92), (180, 176, 166),
                                                                          (226, 222, 212)), soft=0.65)),
}

# name: (size, metres per tile, palette, pattern, seed)
TEXTURES = [
    ('asphalt', 32, 2.5, 'asphalt', p_asphalt, 1),
    ('road_worn', 32, 2.5, 'asphalt', p_road_worn, 2),
    ('lane', 16, 1.0, 'lane', p_lane, 3),
    ('sidewalk', 32, 2.0, 'sidewalk', p_slabs, 4),
    ('pavers', 32, 1.2, 'pavers', p_pavers, 5),
    ('granite', 32, 2.0, 'granite', p_granite, 6),
    ('slate', 32, 2.0, 'slate', p_slate, 7),
    ('concrete', 32, 2.0, 'concrete', p_concrete, 8),
    ('concrete_grime', 32, 2.0, 'concrete', lambda r: p_concrete(r, grime=True), 9),
    ('parkconcrete', 32, 2.5, 'parkconcrete', p_smooth, 10),
    ('parkconcrete_grime', 32, 2.5, 'parkconcrete', lambda r: p_smooth(r, grime=True), 11),
    ('brick', 32, 1.2, 'brick', p_brick, 12),
    ('brick_grime', 32, 1.2, 'brick', lambda r: p_brick(r, grime=True), 13),
    ('bldgbrick', 32, 1.2, 'bldgbrick', p_brick, 14),
    ('ramp', 32, 2.4, 'ramp', p_ramp, 15),
    ('wood', 16, 0.8, 'wood', p_planks, 16),
    ('metal', 16, 0.5, 'metal', p_plate, 17),
    ('paint_yellow', 16, 0.6, 'yellow', p_paint, 18),
    ('paint_red', 16, 0.6, 'red', p_paint, 19),
    ('paint_blue', 16, 0.6, 'blue', p_paint, 20),
    ('grass', 16, 1.0, 'grass', p_grass, 21),
    ('earth', 16, 1.0, 'earth', p_earth, 22),
    ('roof', 16, 1.0, 'roof', p_gravel, 23),
    ('plaster', 16, 1.5, 'plaster', p_plaster, 24),
    ('panels', 32, 3.0, 'panels', p_panels, 25),
    ('stucco', 16, 1.0, 'stucco', p_stucco, 26),
    ('leaves', 16, 0.8, 'leaves', p_leaves, 27),
    ('bark', 16, 0.8, 'bark', p_bark, 28),
    ('glass', 16, 2.0, 'glass', p_glass, 29),
]
PAL_NAMES = list(PALETTES)
TEX_NAMES = [t[0] for t in TEXTURES]


def draw(name):
    if name in GRAFFITI_NAMES:
        return draw_graffiti(name)
    for n, size, _, _, f, seed in TEXTURES:
        if n == name:
            t = f(random.Random(seed * 7919 + 13))
            assert (t.w, t.h) == (size, size), name
            return t
    raise KeyError(name)


@functools.lru_cache(maxsize=None)
def draw_cached(name):
    return draw(name)


@functools.lru_cache(maxsize=None)
def used_indices(pal):
    """Palette indices the plain textures using `pal` draw with."""
    used = set()
    for n, _, _, p, _, _ in TEXTURES:
        if p == pal:
            for row in draw_cached(n).px:
                used.update(row)
    return frozenset(used)


# Graffiti colours per wall palette: (role, colour, fade toward the wall's
# base colour). Roles: fill, dark (outlines, shadows), light (highlights),
# buff (grey paint rolled over old tags), old (a faded older tag). They go
# in palette slots the plain textures leave free (slots()); a role with no
# slot falls back (FALLBACK). Weathered: faded toward the wall.
GRAFFITI_COLOURS = {
    'panels': [('fill', (214, 52, 44), 0.35), ('dark', (24, 22, 30), 0.3),
               ('light', (250, 170, 120), 0.3), ('buff', (150, 152, 150), 0.15),
               ('old', (60, 190, 70), 0.6)],
    'stucco': [('fill', (40, 110, 220), 0.35), ('dark', (26, 28, 56), 0.3),
               ('light', (150, 205, 250), 0.3), ('buff', (168, 170, 168), 0.15),
               ('old', (240, 90, 180), 0.6)],
    'plaster': [('fill', (236, 236, 230), 0.3), ('dark', (20, 18, 24), 0.3),
                ('buff', (150, 146, 140), 0.15), ('old', (130, 60, 200), 0.6)],
    'bldgbrick': [('fill', (250, 205, 40), 0.3), ('dark', (22, 20, 26), 0.3),
                  ('buff', (128, 126, 122), 0.15), ('light', (255, 248, 190), 0.3)],
    'parkconcrete': [('fill', (60, 190, 70), 0.35), ('dark', (20, 22, 26), 0.3),
                     ('light', (190, 245, 140), 0.3), ('buff', (176, 172, 160), 0.15),
                     ('old', (250, 130, 30), 0.6)],
    'slate': [('fill', (40, 110, 220), 0.35), ('dark', (20, 18, 24), 0.3),
              ('light', (150, 205, 250), 0.3), ('buff', (120, 122, 126), 0.15),
              ('old', (214, 40, 40), 0.6)],
    'granite': [('fill', (250, 130, 30), 0.35), ('dark', (24, 22, 28), 0.3),
                ('buff', (150, 150, 146), 0.15), ('old', (40, 110, 220), 0.6)],
    'brick': [('fill', (236, 236, 228), 0.3)],
}
# A role without a slot: another role, or 'ramp:K' (the wall's own ramp
# colour K, dark to light), or None (not drawn).
FALLBACK = {'light': 'fill', 'old': None, 'buff': None, 'dark': 'ramp:1'}
# Slots by preference: the accents, then the ramp from its light end (the
# dark end stays free for grime to darken into).
SLOT_ORDER = [15, 14, 13, 12, 11, 10, 9, 0]


@functools.lru_cache(maxsize=None)
def slots(pal):
    """role -> palette index: 'avg' (the exact average colour: the mip
    chain's last level), then the graffiti roles of GRAFFITI_COLOURS."""
    free = [i for i in SLOT_ORDER if i not in used_indices(pal)]
    if not free:
        raise ValueError(f"palette {pal}: no free slot for its average")
    out = {'avg': free.pop(0)}
    for role, _, _ in GRAFFITI_COLOURS.get(pal, ()):
        if free:
            out[role] = free.pop(0)
    return out


def role_index(pal, role):
    """The palette index paint of `role` uses on a `pal` wall, or None."""
    sl = slots(pal)
    while role is not None and role not in sl:
        if role.startswith('ramp:'):
            return int(role[5:])
        role = FALLBACK.get(role)
    return None if role is None else sl[role]


@functools.lru_cache(maxsize=None)
def palette(name):
    """16 RGB888 colours, the ramp scaled per channel so the first texture
    using it (the clean one) averages the base colour; the base colour
    itself in its 'avg' slot; graffiti colours (faded) in theirs."""
    base, args = PALETTES[name]
    pal = ramp_pal(base, **args)
    ref = next(n for n, _, _, p, _, _ in TEXTURES if p == name)
    t = draw_cached(ref)
    cnt = [0] * 16
    for row in t.px:
        for i in row:
            cnt[i] += 1
    tot = sum(cnt)
    mean = [sum(pal[i][k] * cnt[i] for i in range(16)) / tot for k in range(3)]
    scale = [base[k] / mean[k] if mean[k] else 1.0 for k in range(3)]
    out = [tuple(max(0, min(255, int(round(c[k] * scale[k])))) for k in range(3)) for c in pal]
    sl = slots(name)
    out[sl['avg']] = tuple(base)
    for role, col, fade in GRAFFITI_COLOURS.get(name, ()):
        if role in sl:
            out[sl[role]] = tuple(int(round(v)) for v in mix(col, base, fade))
    return tuple(out)


# ------------------------------------------------------------ graffiti ----
# Graffiti baked into wall textures: a variant is its wall's texture tiled
# (tiles x, y) with paint on it, so it lines up with the plain wall round
# it (tools/gen-level.py `graffiti` puts it on a whole number of tiles).
# Paint shares the wall's palette (slots()), so it takes the wall's
# lighting, grime shade and distance like the wall. Weathering: colours
# faded toward the wall's, eroded by noise (the wall shows through),
# drips, grey buff patches over old tags, newer pieces over faded ones,
# dirt and splash at the bottom. The letters are made-up words in the
# home-made stroke font of tools/gen-decals.py.

_spec = importlib.util.spec_from_file_location(
    'gen_decals', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gen-decals.py'))
gen_decals = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen_decals)


class Wall:
    """A graffiti variant being drawn: palette indices over the tiled
    wall, which texels are still bare wall, and the wall's own texel
    under each (for erosion and dirt)."""

    def __init__(self, base, tx, ty, pal):
        b = draw_cached(base)
        self.w, self.h, self.pal = b.w * tx, b.h * ty, pal
        self.bare = [[b.px[y % b.h][x % b.w] for x in range(self.w)] for y in range(self.h)]
        self.px = [r[:] for r in self.bare]
        self.wall = [[True] * self.w for _ in range(self.h)]
        sl = slots(pal)
        self.reserved = set(sl.values())
        used = used_indices(pal)
        ramp = [i for i in range(Tex.RAMP) if i not in self.reserved]
        self.ramp_lo = min(i for i in ramp if i <= min(u for u in used if u < Tex.RAMP))
        self.ramp_hi = max(ramp)

    def inside(self, x, y):
        return 0 <= x < self.w and 0 <= y < self.h

    def paint(self, x, y, idx):
        if idx is not None and self.inside(x, y):
            self.px[y][x] = idx
            self.wall[y][x] = False

    def unpaint(self, x, y):
        self.px[y][x] = self.bare[y][x]
        self.wall[y][x] = True

    def shift(self, x, y, d):
        """A bare-wall ramp texel d steps lighter or darker (staying on
        ramp entries no graffiti colour took)."""
        if not self.inside(x, y) or not self.wall[y][x]:
            return
        v = self.px[y][x]
        if v >= Tex.RAMP:
            return
        v = max(self.ramp_lo, min(self.ramp_hi, v + d))
        while v in self.reserved and v > self.ramp_lo:
            v -= 1
        if v not in self.reserved:
            self.px[y][x] = v


def erosion(w, h, rng, scale=8):
    """A field in [0, 1]: clumpy noise plus grain."""
    f = fbm(w, h, rng, ((max(1, w // scale), 1.0), (max(1, w // 4), 0.6)))
    g = white(w, h, rng)
    return [[f[y][x] * 0.75 + g[y][x] * 0.25 for x in range(w)] for y in range(h)]


# Paint roles of tools/gen-decals.py's art: 1 outline, 2 fill, 3 highlight,
# 4 shade, 5 3-D block, 6 shine, 7 drip.
DECAL_ROLES = {1: 'dark', 2: 'fill', 3: 'light', 4: 'fill', 5: 'dark', 6: 'light', 7: 'fill'}


def blit(wl, cv, ox, oy, rng, roles=None, erode=0.2, drips=0):
    """Paints canvas cv at (ox, oy): its roles through `roles` (role ->
    graffiti role) to palette slots, eroded: where the noise passes
    1 - erode the wall shows through. Then `drips` runs down from the
    piece's lowest fill texels."""
    roles = {**DECAL_ROLES, **(roles or {})}
    er = erosion(cv.w, cv.h, rng)
    for y in range(cv.h):
        for x in range(cv.w):
            k = cv.px[y][x]
            if not k or er[y][x] > 1.0 - erode:
                continue
            wl.paint(ox + x, oy + y, role_index(wl.pal, roles[k]))
    fill = role_index(wl.pal, roles[2])
    bottoms = {}
    for y in range(cv.h):
        for x in range(cv.w):
            if cv.px[y][x] in (2, 4):
                bottoms[x] = y
    xs = sorted(bottoms)
    for _ in range(drips if xs else 0):
        x = rng.choice(xs)
        y = bottoms[x] + 1
        ln = rng.randint(2, max(3, cv.h // 5))
        for k in range(ln):
            if rng.random() < 0.85 or k == 0:
                wl.paint(ox + x, oy + y + k, fill)


def ghost(wl, cv, ox, oy, rng, d=-1, keep=0.6):
    """The shadow of a scrubbed-off old tag: the wall a step darker (or
    lighter) under its strokes, patchy."""
    for y in range(cv.h):
        for x in range(cv.w):
            if cv.px[y][x] and rng.random() < keep:
                wl.shift(ox + x, oy + y, d)


def buff(wl, x0, y0, w, h, rng):
    """A rollered patch of grey over old paint: ragged edges, a few thin
    spots, and a darker roller line here and there."""
    idx = role_index(wl.pal, 'buff')
    if idx is None:
        return
    for y in range(y0, y0 + h):
        jl, jr = rng.randint(0, 1), rng.randint(0, 1)
        for x in range(x0 + jl, x0 + w - jr):
            if rng.random() < 0.94:
                wl.paint(x, y, idx)


def dirt(wl, rng, rows):
    """Grime and splash at the bottom (where the wall meets the ground):
    the wall darker toward the base, paint worn off it there, and mud
    spots splashed a little higher."""
    h, w = wl.h, wl.w
    n = fbm(w, max(4, rows * 2), rng, ((max(1, w // 8), 1.0), (max(1, w // 4), 0.5)))
    for y in range(h - rows, h):
        a = (y - (h - rows) + 1) / rows  # 0 .. 1 toward the base
        for x in range(w):
            v = n[(y - (h - rows)) % len(n)][x]
            if not wl.wall[y][x] and rng.random() < a * 0.9:
                wl.unpaint(x, y)
            wl.shift(x, y, -int(round(a * 2.2 * (0.4 + v))))
    for _ in range(w // 2):  # splash
        x = rng.randrange(w)
        y = h - rows - rng.randrange(1, rows + 2)
        wl.shift(x, y, -2)
        if rng.random() < 0.4:
            wl.shift(x + 1, y + rng.choice((0, 1)), -1)


def tag_cv(word, w, h, seed, **kw):
    return gen_decals.tag(word, w, h, seed, **kw)


def throw_cv(word, w, h, seed, **kw):
    return gen_decals.throwup(word, w, h, seed, **kw)


def art_panels_tag(wl, rng):
    ghost(wl, tag_cv('KAJ', 20, 14, 31, slant=0.6), 2, 4, rng)
    blit(wl, tag_cv('OSBE', 26, 12, 32, slant=0.4), 4, 2, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.45)
    buff(wl, 1, 9, 22, 10, rng)
    blit(wl, tag_cv('ZEKO', 30, 14, 33, slant=0.6, gap=0.6), 1, 11, rng, erode=0.18, drips=3)
    dirt(wl, rng, 4)


def art_panels_throw(wl, rng):
    blit(wl, tag_cv('VRUM', 26, 12, 34, slant=0.8), 5, 6, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.5)
    blit(wl, throw_cv('KRU', 32, 16, 35, brush=1.2, gap=-0.5, slant=0.4), 0, 12, rng,
         erode=0.15, drips=3)
    dirt(wl, rng, 4)


def art_panels_mo(wl, rng):
    buff(wl, 4, 3, 16, 8, rng)
    blit(wl, throw_cv('MO', 30, 24, 36, brush=2.0, slant=1.0, gap=-1.5, y_pad=2), 1, 5, rng,
         erode=0.15, drips=2)
    dirt(wl, rng, 4)


def art_stucco_tag(wl, rng):
    ghost(wl, tag_cv('ZO', 24, 14, 41, slant=0.8), 34, 3, rng)
    blit(wl, tag_cv('KRU', 30, 12, 42, slant=0.5), 4, 2, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.5)
    buff(wl, 2, 1, 34, 13, rng)
    blit(wl, tag_cv('VRUM', 58, 20, 43, slant=0.8, gap=0.4, sy=2.4), 3, 8, rng,
         erode=0.18, drips=5)
    dirt(wl, rng, 4)


def art_stucco_throw(wl, rng):
    blit(wl, tag_cv('OSBE', 30, 12, 44, slant=0.3), 30, 1, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.5)
    blit(wl, throw_cv('ZO', 58, 26, 45, brush=2.6, gap=-1.0), 3, 4, rng, erode=0.15, drips=5)
    dirt(wl, rng, 4)


def art_plaster_tag(wl, rng):
    blit(wl, tag_cv('MO', 16, 10, 51, slant=0.6), 14, 4, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.5)
    buff(wl, 1, 9, 24, 9, rng)
    blit(wl, tag_cv('OSBE', 30, 14, 52, slant=0.3, sy=1.7, gap=0.6), 1, 9, rng,
         {2: 'dark', 1: 'fill', 7: 'dark'}, erode=0.18, drips=3)
    dirt(wl, rng, 3)


def art_bldgbrick_throw(wl, rng):
    ghost(wl, tag_cv('ZEKO', 40, 18, 61, slant=0.6), 18, 6, rng, d=-2)
    buff(wl, 4, 14, 30, 16, rng)
    blit(wl, throw_cv('ZO', 60, 30, 62, brush=3.0, gap=-1.5), 2, 22, rng, erode=0.15, drips=6)
    dirt(wl, rng, 8)


def art_bldgbrick_tags(wl, rng):
    ghost(wl, tag_cv('KRU', 40, 16, 63, slant=0.5), 4, 10, rng, d=-2)
    buff(wl, 30, 20, 26, 14, rng)
    blit(wl, tag_cv('KAJ', 28, 22, 64, sy=2.6, slant=0.4, gap=0.6), 30, 16, rng,
         {2: 'dark', 1: 'fill', 7: 'dark'}, erode=0.15, drips=3)
    blit(wl, tag_cv('MO', 30, 20, 65, sy=2.4, slant=0.8), 2, 30, rng, erode=0.2, drips=3)
    dirt(wl, rng, 8)


def art_park_throw(wl, rng):
    blit(wl, tag_cv('ZEKO', 30, 12, 71, slant=0.6), 32, 1, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.5)
    blit(wl, throw_cv('KRU', 60, 26, 72, brush=2.2, gap=-0.5, slant=0.5), 2, 4, rng,
         erode=0.18, drips=5)
    dirt(wl, rng, 4)


def art_park_tag(wl, rng):
    ghost(wl, tag_cv('VRUM', 30, 12, 73, slant=0.8), 30, 4, rng)
    buff(wl, 6, 12, 26, 12, rng)
    blit(wl, throw_cv('ZO', 30, 16, 74, gap=-1.0), 4, 14, rng, erode=0.18, drips=3)
    blit(wl, tag_cv('KAJ', 22, 14, 75, sy=1.6, slant=0.3), 38, 14, rng,
         {2: 'dark', 1: 'old', 7: 'dark'}, erode=0.2, drips=2)
    dirt(wl, rng, 4)


def art_slate_tags(wl, rng):
    # the plaza ledge is 1 m: the lower half shows
    blit(wl, tag_cv('KRU', 22, 10, 81, slant=0.5), 36, 16, rng, {2: 'old', 1: 'old', 7: 'old'}, erode=0.5)
    blit(wl, tag_cv('ZEKO', 30, 13, 82, slant=0.5, gap=0.6), 1, 16, rng,
         {2: 'dark', 1: 'buff', 7: 'dark'}, erode=0.18, drips=3)
    blit(wl, tag_cv('VRUM', 30, 13, 83, slant=0.8, gap=0.4), 33, 17, rng, erode=0.18, drips=3)
    dirt(wl, rng, 3)


def art_granite_tag(wl, rng):
    buff(wl, 4, 13, 22, 10, rng)
    blit(wl, tag_cv('KAJ', 20, 16, 91, sy=1.6, gap=0.5, slant=0.3), 6, 12, rng,
         erode=0.18, drips=3)
    dirt(wl, rng, 3)


def art_brick_mo(wl, rng):
    # the box is 2 m: the top 11 rows of the 2.4 m tile are above it
    blit(wl, throw_cv('MO', 52, 38, 101, brush=3.4, slant=1.0, gap=-2.0, y_pad=2), 6, 16, rng,
         erode=0.2, drips=4)
    blit(wl, gen_decals.stencil_bot(102), 44, 40, rng, {2: 'dark', 7: 'dark'}, erode=0.1)
    dirt(wl, rng, 7)


# name: (wall texture, tiles across, tiles down, art, seed)
GRAFFITI = [
    ('panels_tag', 'panels', 1, 1, art_panels_tag, 1),
    ('panels_throw', 'panels', 1, 1, art_panels_throw, 2),
    ('panels_mo', 'panels', 1, 1, art_panels_mo, 3),
    ('stucco_tag', 'stucco', 4, 2, art_stucco_tag, 4),
    ('stucco_throw', 'stucco', 4, 2, art_stucco_throw, 5),
    ('plaster_tag', 'plaster', 2, 2, art_plaster_tag, 6),
    ('bldgbrick_throw', 'bldgbrick', 2, 2, art_bldgbrick_throw, 7),
    ('bldgbrick_tags', 'bldgbrick', 2, 2, art_bldgbrick_tags, 8),
    ('park_throw', 'parkconcrete', 2, 1, art_park_throw, 9),
    ('park_tag', 'parkconcrete', 2, 1, art_park_tag, 10),
    ('slate_tags', 'slate', 2, 1, art_slate_tags, 11),
    ('granite_tag', 'granite', 1, 1, art_granite_tag, 12),
    ('brick_mo', 'brick', 2, 2, art_brick_mo, 13),
]
GRAFFITI_NAMES = [g[0] for g in GRAFFITI]
ALL_NAMES = TEX_NAMES + GRAFFITI_NAMES


def tex_pal(name):
    """A texture's palette name (graffiti: its wall's)."""
    for n, _, _, pal, _, _ in TEXTURES:
        if n == name:
            return pal
    for n, base, _, _, _, _ in GRAFFITI:
        if n == name:
            return tex_pal(base)
    raise KeyError(name)


def draw_graffiti(name):
    n, base, tx, ty, art, seed = next(g for g in GRAFFITI if g[0] == name)
    wl = Wall(base, tx, ty, tex_pal(base))
    art(wl, random.Random(seed * 104729 + 7))
    t = Tex(wl.w, wl.h)
    t.px = wl.px
    return t


# ---------------------------------------------------------------- mips ----
# Every texture carries a mip chain: box-filtered halves down to a smaller
# side of 4, then a 2x2 level of its average colour (raster.c picks the
# level per row from the texel density). Filtered in RGB from the level
# above (unquantised), then each texel the nearest palette colour among
# those the texture's family draws with (its average included).

def nearest(c, cols):
    best, bi = None, 0
    for i, q in cols:
        d = 2 * (c[0] - q[0]) ** 2 + 4 * (c[1] - q[1]) ** 2 + 3 * (c[2] - q[2]) ** 2
        if best is None or d < best:
            best, bi = d, i
    return bi


@functools.lru_cache(maxsize=None)
def mip_chain(name):
    """[level 0 (the texture), level 1, ..., 2x2 average]: index grids."""
    t = draw_cached(name)
    pal = tex_pal(name)
    p = palette(pal)
    if name in GRAFFITI_NAMES:
        allowed = list(range(16))
    else:
        allowed = sorted(used_indices(pal) | {slots(pal)['avg']})
    cols = [(i, p[i]) for i in allowed]
    levels = [t.px]
    cur = [[p[i] for i in row] for row in t.px]
    w, h = t.w, t.h
    while min(w, h) > 4:
        w, h = w // 2, h // 2
        cur = [[tuple((cur[2 * y][2 * x][k] + cur[2 * y][2 * x + 1][k] + cur[2 * y + 1][2 * x][k]
                       + cur[2 * y + 1][2 * x + 1][k]) / 4 for k in range(3))
                for x in range(w)] for y in range(h)]
        levels.append([[nearest(c, cols) for c in row] for row in cur])
    avg = tuple(sum(c[k] for row in cur for c in row) / (w * h) for k in range(3))
    a = nearest(avg, cols)
    levels.append([[a, a], [a, a]])
    return levels


def tex_info():
    """name -> (index, (width, height), texels per metre, palette base
    colour, grime variant name or None, wall texture (graffiti) or None):
    what tools/gen-level.py needs."""
    out = {}
    for i, (n, size, metres, pal, _, _) in enumerate(TEXTURES):
        g = n + '_grime'
        out[n] = (i, (size, size), size / metres, PALETTES[pal][0],
                  g if g in TEX_NAMES else None, None)
    for j, (n, base, tx, ty, _, _) in enumerate(GRAFFITI):
        _, (bw, bh), k, col, _, _ = out[base]
        out[n] = (len(TEXTURES) + j, (bw * tx, bh * ty), k, col, None, base)
    return out


# -------------------------------------------------------------- output ----

def pack(px):
    data = []
    for row in px:
        for x in range(0, len(row), 2):
            data.append(row[x] | (row[x + 1] << 4))
    return data


def emit():
    recs = []  # (name, data, wlog2, hlog2, nlev, pal index, in RAM)
    for n in ALL_NAMES:
        levels = mip_chain(n)
        data = [b for lv in levels for b in pack(lv)]
        t = draw_cached(n)
        recs.append((n, data, t.w.bit_length() - 1, t.h.bit_length() - 1, len(levels),
                     PAL_NAMES.index(tex_pal(n)), n not in GRAFFITI_NAMES))
    ram = sum(len(d) for _, d, *_r, inram in recs if inram)
    h = ["/* Generated by tools/gen-textures.py. Do not edit by hand. */",
         "#ifndef GAME_TEXTURES_H", "#define GAME_TEXTURES_H", "",
         "#include <stdint.h>", "",
         "/* Surface textures: 2^wlog2 x 2^hlog2 texels, 4 bits a texel (two to",
         " * a byte, the left one in the low nibble), rows of w/2 bytes; texels",
         " * pick from palette `pal` (RGB888, 16 colours). Each is followed by",
         " * its mip levels, halving down to a smaller side of 4, then a 2x2",
         " * level of its average colour: nlev levels in all, level k at byte",
         " * ((2 << n) - (2 << (n - 2k))) / 3, n = wlog2 + hlog2. `ram`:",
         " * game/texcache.c copies it to RAM (graffiti variants, drawn on few",
         " * pixels, are read from flash). Level meshes name them by index",
         " * (mesh_t.tmat). */",
         "typedef struct {",
         "  const uint8_t *texels;",
         "  uint8_t wlog2, hlog2, nlev, pal, ram;",
         "} tex_def_t;", "",
         "enum {"]
    for i, (n, data, wl, hl, nl, _, _) in enumerate(recs):
        h.append(f"  TEX_{n.upper()} = {i}, /* {1 << wl}x{1 << hl}, {nl} levels */")
    h += [f"  TEX_COUNT = {len(recs)}", "};",
          f"#define TEX_PLAIN_COUNT {len(TEXTURES)} /* then the graffiti variants */",
          f"#define TPAL_COUNT {len(PAL_NAMES)}",
          f"#define TEX_RAM_BYTES {ram} /* texels (all levels) copied to RAM */",
          f"#define TEX_SHADES {SHADES} /* pre-darkened palettes per texture */",
          f"#define TEX_SHADE0 {SHADE0}f /* level k: TEX_SHADE0 + k TEX_SHADE_STEP */",
          f"#define TEX_SHADE_STEP {SHADE_STEP}f", "",
          "extern const tex_def_t k_tex_def[TEX_COUNT];",
          "extern const uint8_t k_tex_pal[TPAL_COUNT][16][3];", "", "#endif", ""]
    c = ["/* Generated by tools/gen-textures.py. Do not edit by hand. */",
         '#include "textures.h"', ""]
    for n, data, *_ in recs:
        c.append(f"static const uint8_t tx_{n}[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            c.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
        c.append("};")
    c.append("")
    c.append("const tex_def_t k_tex_def[TEX_COUNT] = {")
    for n, data, wl, hl, nl, pal, inram in recs:
        c.append(f"    {{tx_{n}, {wl}, {hl}, {nl}, {pal}, {1 if inram else 0}}}, /* {n} */")
    c.append("};")
    c.append("")
    c.append("const uint8_t k_tex_pal[TPAL_COUNT][16][3] = {")
    for n in PAL_NAMES:
        p = palette(n)
        c.append(f"    /* {n} */ {{" + ", ".join("{%d, %d, %d}" % q for q in p) + "},")
    c.append("};")
    return "\n".join(h), "\n".join(c) + "\n"


def write_png(path, w, h, rows):
    raw = b''.join(b'\x00' + bytes(r) for r in rows)

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def preview(path, scale=2):
    """One row per texture: tiled 2x2 (seams show if it doesn't tile),
    then each mip level blown up to the same size (as it's drawn far
    away), and the average colour."""
    names = ALL_NAMES
    rows_px = []
    for name in names:
        levels = mip_chain(name)
        p = palette(tex_pal(name))
        t = draw_cached(name)
        w0, h0 = t.w, t.h
        tiles = []
        for li, lv in enumerate(levels):
            lw, lh = len(lv[0]), len(lv)
            img = [[p[lv[(y * lh // h0) % lh][(x * lw // w0) % lw]] for x in range(2 * w0)]
                   for y in range(2 * h0)] if li == 0 else \
                  [[p[lv[(y * lh // h0) % lh][(x * lw // w0) % lw]] for x in range(w0)]
                   for y in range(h0)]
            tiles.append(img)
        H = 2 * h0 + 4
        row = [[(30, 30, 34)] * 1 for _ in range(H)]
        for img in tiles:
            for y in range(H):
                row[y] = row[y] + (img[y] if y < len(img) else [(30, 30, 34)] * len(img[0])) \
                    + [(30, 30, 34)] * 4
        rows_px.append(row)
    W = max(len(r[0]) for r in rows_px)
    img = []
    for r in rows_px:
        for line in r:
            img.append(line + [(30, 30, 34)] * (W - len(line)))
    big = []
    for line in img:
        bl = bytearray(v for c in line for v in c for _ in range(1))
        bl = bytearray(b for i in range(0, len(bl), 3) for _ in range(scale) for b in bl[i:i + 3])
        for _ in range(scale):
            big.append(bl)
    write_png(path, W * scale, len(img) * scale, big)


def main():
    args = sys.argv[1:]
    if args[:1] == ['--preview']:
        preview(args[1])
        return
    hdr, src = emit()
    with open(os.path.join(ROOT, 'game', 'textures.h'), 'w') as f:
        f.write(hdr)
    with open(os.path.join(ROOT, 'game', 'textures.c'), 'w') as f:
        f.write(src)


if __name__ == '__main__':
    main()
