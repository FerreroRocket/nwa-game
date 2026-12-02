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


def ramp_pal(base, lo=0.62, hi=1.32, warm=0.0, accents=()):
    """A 12-step ramp from lo to hi times the base (dark end warmer/cooler
    by `warm`), then up to 4 accent colours (indices 12..15)."""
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
    return out


# name: (base colour, ramp args): the base is the material's colour (gen-level
# MATS: tops, or the walls for buildings), which the clean texture averages.
PALETTES = {
    'asphalt': ((88, 90, 96), dict(lo=0.55, hi=1.6, accents=((40, 40, 44), (20, 20, 24)))),
    'lane': ((220, 214, 160), dict(lo=0.8, hi=1.12, accents=((80, 82, 88),))),
    'sidewalk': ((150, 148, 142), dict(accents=((92, 90, 86),))),
    'pavers': ((176, 160, 136), dict(lo=0.7, hi=1.22, warm=0.06, accents=((110, 100, 86),))),
    'granite': ((172, 170, 166), dict(lo=0.5, hi=1.3, accents=((120, 118, 116),))),
    'slate': ((138, 142, 150), dict(lo=0.7, hi=1.25, accents=((80, 82, 90),))),
    'concrete': ((182, 180, 172), dict(lo=0.72, hi=1.18, accents=((120, 118, 112), (70, 70, 70),
                                                                  (96, 100, 80)))),
    'parkconcrete': ((146, 146, 142), dict(lo=0.78, hi=1.18, accents=((90, 90, 88), (70, 68, 66)))),
    'brick': ((176, 96, 72), dict(lo=0.66, hi=1.3, warm=0.05, accents=((110, 100, 92), (190, 186, 176),
                                                                     (236, 232, 222)))),
    'ramp': ((96, 136, 176), dict(lo=0.75, hi=1.2, accents=((60, 80, 100), (190, 194, 200)))),
    'wood': ((166, 120, 72), dict(lo=0.65, hi=1.25, warm=0.05, accents=((80, 56, 34), (60, 60, 64)))),
    'metal': ((150, 156, 166), dict(lo=0.6, hi=1.35)),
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
                                                                          (226, 222, 212)))),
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
    for n, size, _, _, f, seed in TEXTURES:
        if n == name:
            t = f(random.Random(seed * 7919 + 13))
            assert (t.w, t.h) == (size, size), name
            return t
    raise KeyError(name)


def palette(name):
    """16 RGB888 colours, scaled per channel so the first texture using it
    (the clean one) averages the base colour."""
    base, args = PALETTES[name]
    pal = ramp_pal(base, **args)
    ref = next(n for n, _, _, p, _, _ in TEXTURES if p == name)
    t = draw(ref)
    cnt = [0] * 16
    for row in t.px:
        for i in row:
            cnt[i] += 1
    tot = sum(cnt)
    mean = [sum(pal[i][k] * cnt[i] for i in range(16)) / tot for k in range(3)]
    scale = [base[k] / mean[k] if mean[k] else 1.0 for k in range(3)]
    return [tuple(max(0, min(255, int(round(c[k] * scale[k])))) for k in range(3)) for c in pal]


def tex_info():
    """name -> (index, size, texels per metre, palette base colour, grime
    variant name or None): what tools/gen-level.py needs."""
    out = {}
    for i, (n, size, metres, pal, _, _) in enumerate(TEXTURES):
        g = n + '_grime'
        out[n] = (i, size, size / metres, PALETTES[pal][0], g if g in TEX_NAMES else None)
    return out


# -------------------------------------------------------------- output ----

def emit():
    pats = []  # unique texel arrays
    rows = []
    for n, size, _, pal, _, _ in TEXTURES:
        t = draw(n)
        data = []
        for row in t.px:
            for x in range(0, t.w, 2):
                data.append(row[x] | (row[x + 1] << 4))
        pats.append((n, data))
        rows.append((n, size, PAL_NAMES.index(pal)))
    total = sum(len(d) for _, d in pats)
    h = ["/* Generated by tools/gen-textures.py. Do not edit by hand. */",
         "#ifndef GAME_TEXTURES_H", "#define GAME_TEXTURES_H", "",
         "#include <stdint.h>", "",
         "/* Surface textures (game/texcache.c copies them to RAM): 2^log2",
         " * texels a side, 4 bits a texel (two to a byte, the left one in the",
         " * low nibble), rows of w/2 bytes; texels pick from palette `pal`",
         " * (RGB888, 16 colours). Level meshes name them by index (mesh_t.tmat). */",
         "typedef struct {",
         "  const uint8_t *texels;",
         "  uint8_t log2, pal;",
         "} tex_def_t;", "",
         "enum {"]
    for i, (n, size, _, _, _, _) in enumerate(TEXTURES):
        h.append(f"  TEX_{n.upper()} = {i}, /* {size}x{size} */")
    h += [f"  TEX_COUNT = {len(TEXTURES)}", "};",
          f"#define TPAL_COUNT {len(PAL_NAMES)}",
          f"#define TEX_TEXEL_BYTES {total} /* all textures' texels */",
          f"#define TEX_SHADES {SHADES} /* pre-darkened palettes per texture */",
          f"#define TEX_SHADE0 {SHADE0}f /* level k: TEX_SHADE0 + k TEX_SHADE_STEP */",
          f"#define TEX_SHADE_STEP {SHADE_STEP}f", "",
          "extern const tex_def_t k_tex_def[TEX_COUNT];",
          "extern const uint8_t k_tex_pal[TPAL_COUNT][16][3];", "", "#endif", ""]
    c = ["/* Generated by tools/gen-textures.py. Do not edit by hand. */",
         '#include "textures.h"', ""]
    for n, data in pats:
        c.append(f"static const uint8_t tx_{n}[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            c.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
        c.append("};")
    c.append("")
    c.append("const tex_def_t k_tex_def[TEX_COUNT] = {")
    for n, size, pal in rows:
        c.append(f"    {{tx_{n}, {size.bit_length() - 1}, {pal}}}, /* {n} */")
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


def preview(path, scale=3):
    """Each texture tiled 2x2 (seams show if it doesn't tile), on a grid,
    with its average colour as a bar underneath."""
    cell = 70
    cols = 6
    n = len(TEXTURES)
    W, H = cols * cell * scale, ((n + cols - 1) // cols) * cell * scale
    img = [[(30, 30, 34)] * W for _ in range(H)]
    for i, (name, size, _, pal, _, _) in enumerate(TEXTURES):
        t = draw(name)
        p = palette(pal)
        ox, oy = (i % cols) * cell + 2, (i // cols) * cell + 2
        acc = [0, 0, 0]
        for y in range(64):
            for x in range(64):
                c = p[t.get(x, y)]
                for k in range(3):
                    acc[k] += c[k]
                for sy in range(scale):
                    for sx in range(scale):
                        img[(oy + y) * scale + sy][(ox + x) * scale + sx] = c
        avg = tuple(int(a / 4096) for a in acc)
        for y in range(65, 68):
            for x in range(64):
                for sy in range(scale):
                    for sx in range(scale):
                        img[(oy + y) * scale + sy][(ox + x) * scale + sx] = avg
    write_png(path, W, H, [bytearray(v for c in r for v in c) for r in img])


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
