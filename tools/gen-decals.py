#!/usr/bin/env python3
"""Decal art: draws every decal texture from code and writes them as
game/decals.c + game/decals.h (static const: flash).

    python3 tools/gen-decals.py            # writes game/decals.[ch]
    python3 tools/gen-decals.py --preview OUT.png   # also a 4x sheet

All art is original and made up here: the posters advertise nothing
(blocks of fake text, shapes), no brands, artists or logos. Graffiti is
not a decal any more (it's baked into wall textures by
tools/gen-textures.py), but its art is drawn here: invented letter
strings in a home-made stroke font (tag, throwup, stencil_bot).

A texture is at most 32x32 texels, each side a power of two, 4 bits a
texel (index 0 = transparent). Two kinds (raster.h r_texture_t):
  paint   indices pick colours from a 16-entry palette (an instance may
          swap palettes: one tag in several colours), lit like a surface;
  darken  indices pick factors k/32 that multiply what's already drawn
          (stains, cracks, wax, skid marks): they suit any surface;
  reflect puddles: indices 1..3 darken (a wet rim), 4..15 show the sky
          mirrored (and the sun's glint, raster.c) times factor k/32.

Deterministic: one seeded RNG per texture."""
import math
import os
import random
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


# ------------------------------------------------------------- canvas ----

class Canvas:
    """Any size here (tools/gen-textures.py draws graffiti for walls on
    big ones); decal textures must be 8, 16 or 32 a side (textures())."""
    def __init__(self, w, h):
        assert 0 < w <= 128 and 0 < h <= 128
        self.w, self.h = w, h
        self.px = [[0] * w for _ in range(h)]

    def get(self, x, y):
        if 0 <= x < self.w and 0 <= y < self.h:
            return self.px[y][x]
        return 0

    def set(self, x, y, c):
        x, y = int(round(x)), int(round(y))
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y][x] = c

    def line(self, x0, y0, x1, y1, c, brush=0.0):
        n = int(max(abs(x1 - x0), abs(y1 - y0)) * 2) + 1
        for i in range(n + 1):
            t = i / n
            x, y = x0 + (x1 - x0) * t, y0 + (y1 - y0) * t
            if brush <= 0:
                self.set(x, y, c)
            else:
                self.disc(x, y, brush, c)

    def disc(self, cx, cy, r, c):
        for y in range(int(cy - r) - 1, int(cy + r) + 2):
            for x in range(int(cx - r) - 1, int(cx + r) + 2):
                if (x - cx) ** 2 + (y - cy) ** 2 <= r * r:
                    self.set(x, y, c)

    def mask(self, pred):
        return {(x, y) for y in range(self.h) for x in range(self.w)
                if pred(self.px[y][x])}

    def ring(self, inside, c, dx=0, dy=0, diag=False):
        """Paints c on empty texels next to (or offset from) `inside`."""
        nb = [(1, 0), (-1, 0), (0, 1), (0, -1)]
        if diag:
            nb += [(1, 1), (-1, 1), (1, -1), (-1, -1)]
        out = set()
        for (x, y) in inside:
            for ox, oy in nb:
                q = (x + ox + dx, y + oy + dy)
                if q not in inside and 0 <= q[0] < self.w and 0 <= q[1] < self.h \
                        and self.px[q[1]][q[0]] == 0:
                    out.add(q)
        for (x, y) in out:
            self.px[y][x] = c
        return out


# --------------------------------------------------------- stroke font ----
# Made-up handstyle letters: polylines on a 4 x 6 grid (y down).
FONT = {
    'A': [[(0, 6), (2, 0), (4, 6)], [(1, 4), (3, 4)]],
    'B': [[(0, 6), (0, 0), (3, 0), (4, 1), (3, 3), (0, 3)], [(3, 3), (4, 4.5), (3, 6), (0, 6)]],
    'E': [[(4, 0), (0, 0), (0, 6), (4, 6)], [(0, 3), (3, 3)]],
    'I': [[(2, 0), (2, 6)]],
    'J': [[(4, 0), (4, 5), (3, 6), (1, 6), (0, 5)]],
    'K': [[(0, 0), (0, 6)], [(4, 0), (0, 3.5), (4, 6)]],
    'L': [[(0, 0), (0, 6), (4, 6)]],
    'M': [[(0, 6), (0, 0), (2, 3), (4, 0), (4, 6)]],
    'O': [[(1, 0), (3, 0), (4, 1), (4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0)]],
    'R': [[(0, 6), (0, 0), (3, 0), (4, 1), (4, 2), (3, 3), (0, 3)], [(2, 3), (4, 6)]],
    'S': [[(4, 1), (3, 0), (1, 0), (0, 1), (0, 2), (4, 4), (4, 5), (3, 6), (1, 6), (0, 5)]],
    'U': [[(0, 0), (0, 5), (1, 6), (3, 6), (4, 5), (4, 0)]],
    'V': [[(0, 0), (2, 6), (4, 0)]],
    'X': [[(0, 0), (4, 6)], [(4, 0), (0, 6)]],
    'Z': [[(0, 0), (4, 0), (0, 6), (4, 6)]],
}


def word_strokes(word, sx, sy, x0, y0, slant, rng, jitter, gap):
    """Strokes of `word`, each letter sx x sy per grid unit, slanted (x
    shifts by slant per unit up), with some wobble and a baseline bounce."""
    out, x = [], x0
    for i, ch in enumerate(word):
        bounce = rng.uniform(-jitter, jitter) * 2
        for poly in FONT[ch]:
            pts = []
            for (gx, gy) in poly:
                px = x + gx * sx + slant * (6 - gy) + rng.uniform(-jitter, jitter)
                py = y0 + gy * sy + bounce + rng.uniform(-jitter, jitter)
                pts.append((px, py))
            out.append(pts)
        x += 4 * sx + gap
    return out


def draw_strokes(cv, strokes, c, brush=0.0):
    for pts in strokes:
        for a, b in zip(pts, pts[1:]):
            cv.line(a[0], a[1], b[0], b[1], c, brush)


# ------------------------------------------------------------ the art ----
# Paint palette roles (graffiti): 1 outline, 2 fill, 3 highlight, 4 shade,
# 5 3-D block, 6 shine (white), 7 drip.

def fit_sx(word, room, gap, slant):
    """Letter scale (texels per grid unit) that fits `word` in `room`."""
    n = len(word)
    return (room - (n - 1) * gap - slant * 6) / (4 * n)


def tag(word, w, h, seed, slant=1.2, sy=1.9, gap=1.0):
    """Handstyle tag: thin strokes (2) with a drop shadow (1), an
    underline swoosh, a drip or two."""
    rng = random.Random(seed)
    cv = Canvas(w, h)
    sx = fit_sx(word, w - 3, gap, slant)
    total = len(word) * 4 * sx + (len(word) - 1) * gap + slant * 6
    x0 = (w - total) / 2
    y0 = (h - 6 * sy) / 2 - 1
    st = word_strokes(word, sx, sy, x0, y0, slant, rng, 0.35, gap)
    draw_strokes(cv, st, 2)
    # swoosh: from under the first letter, curving up past the last
    yb = y0 + 6 * sy + 1.5
    pts = [(x0 + t * total, yb + 1.2 * math.sin(t * math.pi) - 2.5 * t * t)
           for t in [i / 10 for i in range(11)]]
    for a, b in zip(pts, pts[1:]):
        cv.line(a[0], a[1], b[0], b[1], 2)
    # drips from the lowest stroke points
    for _ in range(2):
        x = int(rng.uniform(x0 + 2, x0 + total - 2))
        ys = [y for y in range(h) if cv.get(x, y) == 2]
        if ys:
            for y in range(max(ys) + 1, min(h, max(ys) + rng.randint(2, 4))):
                cv.set(x, y, 7)
    paint = cv.mask(lambda c: c != 0)
    cv.ring(paint, 1, 1, 1)
    return cv


def throwup(word, w, h, seed, brush=1.6, slant=0.6, gap=0.0, y_pad=0):
    """Bubble letters, each drawn whole over the one after it: fat strokes
    (2) with shine on top (3, 6) and shade below (4), its own dark outline
    (1), then a 3-D block (5) down-right of the lot and a drip."""
    rng = random.Random(seed)
    cv = Canvas(w, h)
    m = brush + 2  # room for the outline and block round the strokes
    sy = (h - 2 * m - 2 * y_pad) / 6
    sx = fit_sx(word, w - 2 * m, gap, slant)
    letters = []
    x = m
    for ch in word:
        letters.append(word_strokes(ch, sx, sy, x, m - 0.5 + y_pad, slant, rng, 0.2, 0))
        x += 4 * sx + gap
    for st in reversed(letters):
        tmp = Canvas(w, h)
        draw_strokes(tmp, st, 2, brush)
        fill = tmp.mask(lambda c: c == 2)
        ys = [y for (_, y) in fill]
        top, bot = min(ys), max(ys)
        for (x, y) in fill:
            f = (y - top) / max(1, bot - top)
            c = 2
            if f < 0.3 and (x, y - 1) in fill:
                c = 3
            elif f > 0.72 and (x, y + 1) in fill:
                c = 4
            cv.px[y][x] = c
        for (x, y) in sorted(fill):
            if (x, y - 1) not in fill and (x - 1, y) not in fill and \
                    (x + 1, y + 1) in fill and rng.random() < 0.35:
                cv.px[y + 1][x + 1] = 6
        ring = set()
        for (x, y) in fill:
            for ox, oy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                q = (x + ox, y + oy)
                if q not in fill and 0 <= q[0] < w and 0 <= q[1] < h:
                    ring.add(q)
        for (x, y) in ring:
            cv.px[y][x] = 1
    body = cv.mask(lambda c: c != 0)
    cv.ring(body, 5, 1, 1)
    outline = cv.mask(lambda c: c == 1)
    yy = max(y for (_, y) in outline)
    xs = sorted(x for (x, y) in outline if y == yy)
    x = xs[len(xs) // 3]
    for y in range(yy + 1, min(h, yy + 3)):
        cv.set(x, y, 1)
    return cv


def tear(cv, rng, corner, size):
    """Tears a jagged piece off a corner of the paper (to transparent),
    leaving a white torn edge (7) on the paper side."""
    w, h = cv.w, cv.h
    cx = 0 if corner in ('tl', 'bl') else w - 1
    cy = 0 if corner in ('tl', 'tr') else h - 1
    for y in range(h):
        for x in range(w):
            d = abs(x - cx) + abs(y - cy) + rng.uniform(-1.6, 1.6)
            if d < size:
                cv.px[y][x] = 0
    paper = cv.mask(lambda c: c != 0)
    for (x, y) in paper:
        if any((x + ox, y + oy) not in paper and 0 <= x + ox < w and 0 <= y + oy < h
               for ox, oy in ((1, 0), (-1, 0), (0, 1), (0, -1))):
            if rng.random() < 0.8:
                cv.px[y][x] = 7


def text_lines(cv, rng, x0, x1, y, rows, c, hgt=1, spacing=2):
    """Fake small print: rows of word-like ink blocks."""
    for r in range(rows):
        x = x0
        while x < x1:
            n = rng.randint(1, 4)
            for k in range(min(n, x1 - x)):
                for t in range(hgt):
                    if rng.random() < 0.85:
                        cv.set(x + k, y + r * spacing + t, c)
            x += n + 1


# Poster roles: 1 paper, 2 paper shade, 3 ink, 4 ink 2, 5 ink 3,
# 6 old poster beneath, 7 torn edge (white), 8 tape, 9 grime.
def poster_gig(seed):
    """16 x 32 gig-style poster: a sun over hills, a headline in big
    block glyphs, small print; torn at a corner, its bottom ripped off
    showing an older poster's stub."""
    rng = random.Random(seed)
    cv = Canvas(16, 32)
    for y in range(1, 29):
        for x in range(1, 15):
            cv.px[y][x] = 1
    for y in range(1, 13):  # image panel
        for x in range(2, 14):
            cv.px[y][x] = 4
    for y in range(1, 13):
        for x in range(2, 14):
            if (x - 8) ** 2 + (y - 7) ** 2 <= 12:
                cv.px[y][x] = 5
    for x in range(2, 14):  # hills
        top = int(9 + 1.5 * math.sin(x * 0.9 + 1))
        for y in range(top, 13):
            cv.px[y][x] = 3
    for x in range(2, 14):  # headline: blocky made-up glyphs
        if x % 4 != 1:
            for y in range(15, 19):
                if not (x % 4 == 3 and y == 17 and rng.random() < 0.6):
                    cv.px[y][x] = 3
    text_lines(cv, rng, 2, 14, 21, 3, 3)
    for y in range(26, 28):
        for x in range(4, 12):
            cv.px[y][x] = 4
    for y in range(29, 32):  # the older poster's stub below
        for x in range(0, 16):
            if rng.random() < 0.9 - 0.25 * (y - 29):
                cv.px[y][x] = 6
    for (x, y) in ((1, 1), (14, 1)):
        cv.px[y][x] = 8
    tear(cv, rng, 'br', 8)
    for _ in range(10):
        x, y = rng.randrange(16), rng.randrange(32)
        if cv.px[y][x] in (1, 4):
            cv.px[y][x] = 9
    return cv


def poster_pair(seed):
    """32 x 32: two posters pasted over each other, the top one half torn
    away (its paper fibre edge white), an older one showing beneath."""
    rng = random.Random(seed)
    cv = Canvas(32, 32)
    for y in range(4, 31):  # the old poster (left), stripes
        for x in range(1, 17):
            cv.px[y][x] = 6 if (y // 3) % 2 else 2
    text_lines(cv, rng, 3, 15, 24, 3, 9, spacing=2)
    for y in range(1, 27):  # the new one (right, on top)
        for x in range(11, 31):
            cv.px[y][x] = 1
    for y in range(3, 15):  # a big made-up symbol: a ring and a bolt
        for x in range(13, 29):
            d = math.hypot(x - 21, y - 9)
            if 4.0 <= d <= 6.2:
                cv.px[y][x] = 3
    for (a, b) in (((23, 4), (19, 9)), ((19, 9), (23, 9)), ((23, 9), (19, 14))):
        cv.line(a[0], a[1], b[0], b[1], 5)
    for y in range(17, 20):
        for x in range(13, 29):
            if x % 5 != 2:
                cv.px[y][x] = 4
    text_lines(cv, rng, 13, 29, 21, 2, 3)
    cv.px[1][11] = cv.px[1][30] = 8
    # rip a long tongue out of the new poster's lower left
    for y in range(12, 27):
        for x in range(11, 31):
            edge = 11 + (y - 12) * 0.9 + rng.uniform(-1.2, 1.2)
            if x < edge and cv.px[y][x] == 1 or (x < edge and cv.px[y][x] in (3, 4)):
                cv.px[y][x] = 6 if x < 17 and y > 3 else 0
    new = {(x, y) for y in range(32) for x in range(11, 32) if cv.px[y][x] in (1, 3, 4, 5)}
    for (x, y) in new:
        if (x - 1, y) not in new and x > 11 and y > 12 and rng.random() < 0.85:
            cv.px[y][x] = 7
    tear(cv, rng, 'tl', 5)
    for _ in range(14):
        x, y = rng.randrange(32), rng.randrange(32)
        if cv.px[y][x] in (1, 2, 6):
            cv.px[y][x] = 9
    return cv


def flyer(seed):
    """16 x 16 small flyer, stapled, one corner gone: a star and print."""
    rng = random.Random(seed)
    cv = Canvas(16, 16)
    for y in range(1, 15):
        for x in range(2, 14):
            cv.px[y][x] = 1
    pts = []
    for k in range(10):
        a = -math.pi / 2 + k * math.pi / 5
        r = 4.5 if k % 2 == 0 else 2.0
        pts.append((8 + r * math.cos(a), 6 + r * math.sin(a)))
    for y in range(1, 12):
        for x in range(2, 14):
            inside = False
            for i in range(10):
                (x1, y1), (x2, y2) = pts[i], pts[(i + 1) % 10]
                if (y1 > y) != (y2 > y) and x < x1 + (y - y1) * (x2 - x1) / (y2 - y1):
                    inside = not inside
            if inside:
                cv.px[y][x] = 5
    text_lines(cv, rng, 3, 13, 12, 1, 3)
    cv.px[1][3] = 8
    tear(cv, rng, 'tr', 5)
    return cv


# Darken: index k means "multiply by DARK[k] / 32".
def stain_oil(seed, n):
    """An oil stain: a few overlapping blots, darkest in the middle, with
    drops round it."""
    rng = random.Random(seed)
    cv = Canvas(n, n)
    c = n / 2
    blots = [(c + rng.uniform(-n / 8, n / 8), c + rng.uniform(-n / 8, n / 8),
              rng.uniform(n / 6, n / 3.3)) for _ in range(4)]
    for y in range(n):
        for x in range(n):
            v = 0.0
            for (bx, by, r) in blots:
                d = math.hypot(x + 0.5 - bx, y + 0.5 - by) / r
                v += max(0.0, 1.0 - d * d)
            v += rng.uniform(-0.12, 0.12)
            if v > 0.12:
                cv.px[y][x] = min(9, 1 + int(v * 6))
    for _ in range(n // 3):
        a, r = rng.uniform(0, 2 * math.pi), rng.uniform(n * 0.35, n * 0.47)
        cv.set(c + r * math.cos(a), c + r * math.sin(a), rng.randint(3, 6))
    return cv


def crack(seed, w, h):
    """A crack: a jagged line across with branches, chipped either side."""
    rng = random.Random(seed)
    cv = Canvas(w, h)

    def walk(x, y, ang, steps, depth):
        for _ in range(steps):
            ang += rng.uniform(-0.5, 0.5)
            x += math.cos(ang)
            y += math.sin(ang)
            if not (0 <= x < w and 0 <= y < h):
                return
            cv.set(x, y, 12)
            if depth < 2 and rng.random() < 0.08:
                walk(x, y, ang + rng.choice((-1, 1)) * rng.uniform(0.6, 1.1),
                     rng.randint(4, 9), depth + 1)
    walk(0.5, h * rng.uniform(0.3, 0.7), rng.uniform(-0.3, 0.3), w + 8, 0)
    line = cv.mask(lambda c: c == 12)
    for (x, y) in line:
        for ox, oy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if cv.get(x + ox, y + oy) == 0 and rng.random() < 0.35:
                cv.set(x + ox, y + oy, 13)
    return cv


def wax(seed):
    """Wax on a ledge's edge: dark glossy smears along its length, densest
    near the edge (the bottom rows), thinning out at the ends."""
    rng = random.Random(seed)
    cv = Canvas(32, 8)
    for y in range(8):
        dens = 0.25 + 0.7 * (y / 7) ** 1.5
        x = 0
        while x < 32:
            run = rng.randint(2, 9)
            if rng.random() < dens:
                lvl = rng.choice((10, 11, 11, 14))
                for k in range(run):
                    end = min(x + k, 31 - (x + k))
                    if end > rng.randint(0, 4):
                        cv.set(x + k, y, lvl)
            x += run + rng.randint(0, 2)
    return cv


def skid(seed):
    """Urethane skid marks: two curved streaks (a powerslide)."""
    rng = random.Random(seed)
    cv = Canvas(32, 16)
    for off in (4.0, 10.5):
        for i in range(60):
            t = i / 59
            x = 2 + t * 28
            y = off + 3.5 * math.sin(t * 2.2) - 1.0
            if rng.random() < 0.85 - 0.6 * t:
                cv.set(x, y, 11 if t < 0.5 else 10)
                if t < 0.4 and rng.random() < 0.6:
                    cv.set(x, y + 1, 10)
    return cv


def streaks(seed):
    """Water stains down a wall from its top edge: uneven dark runs, darkest
    near the top, fading and thinning out downward."""
    rng = random.Random(seed)
    cv = Canvas(16, 32)
    for x in range(16):
        if rng.random() < 0.3:
            continue
        top = rng.uniform(3.5, 6.0)  # how dark it starts (stain ramp 1..9)
        ln = rng.uniform(8, 31)
        for y in range(int(ln)):
            v = top * (1 - y / ln) + rng.uniform(-0.6, 0.6)
            if v > 0.8:
                cv.set(x, y, min(9, max(1, int(round(v)))))
    return cv


def dark_tag(word, seed):
    """A handstyle tag (tag()) as a darken decal: black spray, so it reads
    on any wall by day and by night: strokes dark (12), shadow and drips
    lighter (10, 11)."""
    cv = tag(word, 32, 16, seed)
    remap = {1: 10, 2: 12, 7: 11}
    for y in range(cv.h):
        for x in range(cv.w):
            cv.px[y][x] = remap.get(cv.px[y][x], 0)
    return cv


def stencil_bot(seed):
    """A spray stencil of a made-up robot head (2): eyes and mouth cut
    out, an antenna, overspray dots (7) round it."""
    rng = random.Random(seed)
    cv = Canvas(16, 16)
    for y in range(5, 15):
        for x in range(2, 14):
            if not ((x in (2, 13)) and (y in (5, 14))):  # round the corners
                cv.px[y][x] = 2
    for (x0, y0) in ((4, 7), (9, 7)):  # eyes
        for y in range(y0, y0 + 3):
            for x in range(x0, x0 + 3):
                cv.px[y][x] = 0
    cv.px[8][5] = cv.px[8][10] = 2  # pupils (stencil islands, bridged)
    cv.px[7][5] = cv.px[7][10] = 2
    for x in range(4, 12):  # mouth with teeth bridges
        if x % 2 == 0:
            cv.px[12][x] = 0
    for y in range(1, 5):  # antenna
        cv.px[y][8] = 2
    cv.px[1][7] = cv.px[1][9] = 2
    for (x, y) in ((1, 9), (14, 9), (1, 10), (14, 10)):  # ears
        cv.px[y][x] = 2
    for _ in range(14):
        x, y = rng.randrange(16), rng.randrange(16)
        if cv.px[y][x] == 0 and any(cv.get(x + a, y + b) == 2 for a in (-1, 0, 1) for b in (-1, 0, 1)):
            cv.px[y][x] = 7
    return cv


def contact():
    """Contact darkening (ambient occlusion on the ground at a wall's
    base): rows from dark at the top (the wall) to none at the bottom;
    the strength is in the palettes (contact, contact_soft)."""
    cv = Canvas(8, 8)
    for y in range(8):
        for x in range(8):
            cv.px[y][x] = y + 1
    return cv


def blob():
    """A soft round shadow (the ALI STRIKE skydiver's, growing as he
    falls): index 1 at the centre to 8 at the rim; the strength is in the
    palette (blob), which the game scales (strike.c)."""
    cv = Canvas(16, 16)
    for y in range(16):
        for x in range(16):
            r = math.hypot(x + 0.5 - 8, y + 0.5 - 8) / 8
            if r < 1:
                cv.px[y][x] = 1 + int(r * 8)
    return cv


def puddle(seed, w, h):
    """A puddle on flat ground: a lumpy blob (a few overlapping ellipses),
    reflecting inside (index 4 at the edge up to 15 well in), a wet rim
    1-2 texels round it (1..3: darker nearer the water)."""
    rng = random.Random(seed)
    blobs = []
    for _ in range(4):
        cx = w / 2 + rng.uniform(-w * 0.18, w * 0.18)
        cy = h / 2 + rng.uniform(-h * 0.18, h * 0.18)
        blobs.append((cx, cy, rng.uniform(0.2, 0.32) * w, rng.uniform(0.2, 0.32) * h))

    def field(x, y):  # > 1 inside
        return max(1.0 / max(1e-6, ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2)
                   for cx, cy, rx, ry in blobs)
    cv = Canvas(w, h)
    for y in range(h):
        for x in range(w):
            f = field(x + 0.5, y + 0.5)
            if f >= 1.0:
                cv.px[y][x] = min(15, 4 + int((f - 1.0) * 14))
            elif f >= 0.62:
                cv.px[y][x] = 3 if f >= 0.85 else 2 if f >= 0.72 else 1
    return cv


# The skydiver's star pose (game/strike.c k_star, on the skydiver's
# skeleton, tools/gen-characters.py), seen from the front, in its own
# units: y up from the soles, z across (m). The outline's quad is
# OUTLINE_SIZE m square, centred OUTLINE_MID up the body (strike.c
# STRIKE_OUTLINE_SIZE, STRIKE_OUTLINE_MID).
OUTLINE_SIZE, OUTLINE_MID = 2.2, 1.02


def outline():
    """A cartoon outline of a body face down in a star (ALI STRIKE): the
    silhouette of the pose (head, torso, arms and legs spread), and a
    line two texels wide round it; inside and outside are clear."""
    n = 32
    caps = [  # (y0, z0, y1, z1, half thickness): limbs, both sides
        (1.43, 0.25, 1.83, 0.66, 0.065), (0.90, 0.105, 0.26, 0.40, 0.075),
        (0.26, 0.40, 0.16, 0.44, 0.07)]
    def inside(y, z):
        if 0.85 <= y <= 1.47 and abs(z) <= 0.20:
            return True  # torso
        if math.hypot((y - 1.59) / 0.13, z / 0.12) <= 1:
            return True  # head
        if math.hypot(y - 1.86, abs(z) - 0.68) <= 0.075:
            return True  # hands
        for y0, z0, y1, z1, r in caps:
            az = abs(z)
            dy, dz = y1 - y0, z1 - z0
            t = max(0, min(1, ((y - y0) * dy + (az - z0) * dz) / (dy * dy + dz * dz)))
            if math.hypot(y - (y0 + t * dy), az - (z0 + t * dz)) <= r:
                return True
        return False
    sil = set()
    for ty in range(n):
        for tx in range(n):
            y = OUTLINE_MID + OUTLINE_SIZE / 2 - (ty + 0.5) * OUTLINE_SIZE / n
            z = (tx + 0.5) * OUTLINE_SIZE / n - OUTLINE_SIZE / 2
            if inside(y, z):
                sil.add((tx, ty))
    cv = Canvas(n, n)
    for (x, y) in sil:
        cv.px[y][x] = 2  # marks the body for ring(); cleared below
    cv.ring(sil, 1, diag=True)
    first = cv.mask(lambda c: c == 1)
    cv.ring(sil | first, 1)
    for (x, y) in sil:
        cv.px[y][x] = 0
    return cv


def bays(seed, h):
    """Car park bays, 4 to a 32 px row (2.5 m each at 10 m wide): white
    lines (1, worn: 2) at 4, 12, 20, 28 the full height (rows of these
    meet with the same spacing); h 32: a double row back to back, the
    line between them across the middle. Worn through here and there."""
    rng = random.Random(seed)
    cv = Canvas(32, h)
    for x in (4, 12, 20, 28):
        for y in range(h):
            cv.px[y][x] = 0 if rng.random() < 0.08 else 2 if rng.random() < 0.3 else 1
    if h == 32:
        for x in range(32):
            cv.px[16][x] = 0 if rng.random() < 0.08 else 2 if rng.random() < 0.3 else 1
    return cv


# ---------------------------------------------------------- palettes ----

PALETTES = {
    # posters
    'poster_warm': [None, (232, 222, 190), (196, 184, 150), (190, 40, 40), (40, 40, 60),
                    (250, 190, 40), (120, 160, 190), (250, 250, 245), (210, 210, 200),
                    (150, 140, 110)],
    'poster_cool': [None, (220, 230, 232), (180, 190, 196), (30, 80, 160), (220, 60, 120),
                    (250, 220, 60), (200, 120, 90), (250, 250, 245), (210, 210, 200),
                    (140, 140, 130)],
    'paint_white': [None, (226, 224, 214), (176, 176, 170)],
    'poster_lime': [None, (240, 236, 210), (200, 196, 170), (40, 40, 40), (120, 200, 60),
                    (240, 120, 40), (90, 120, 200), (250, 250, 245), (210, 210, 200),
                    (150, 150, 120)],
}
# darken factors k (of 32) by index: 1..9 the stain ramp, 10..14 marks
DARK = [32, 29, 27, 25, 23, 21, 19, 17, 15, 13, 24, 21, 12, 25, 18]
PALETTES['dark'] = DARK
# contact darkening by row (index 1 = at the wall), eased out
PALETTES['contact'] = [32, 16, 19, 22, 25, 27, 29, 31, 32]
PALETTES['contact_soft'] = [32, 21, 23, 25, 27, 28, 30, 31, 32]
# the skydiver's shadow, centre to rim (strike.c scales it), and the
# body outline: nearly black
PALETTES['blob'] = [32, 12, 13, 15, 17, 20, 23, 27, 30]
PALETTES['outline'] = [32, 3]
# puddle: the rim's darkening (1..3), then the reflection's strength
# (4: at the water's edge .. 15: well in)
PALETTES['puddle'] = [32, 27, 24, 21, 22, 24, 26, 27, 28, 29, 30, 31, 32, 32, 32, 32]
DARK_PALETTES = ('dark', 'contact', 'contact_soft', 'blob', 'outline', 'puddle')

# name: (draw, mode, default palette)
TEXTURES = [
    ('poster_gig', lambda: poster_gig(9), 'paint', 'poster_warm'),
    ('poster_pair', lambda: poster_pair(10), 'paint', 'poster_cool'),
    ('flyer', lambda: flyer(11), 'paint', 'poster_lime'),
    ('oil_big', lambda: stain_oil(12, 32), 'darken', 'dark'),
    ('oil_small', lambda: stain_oil(13, 16), 'darken', 'dark'),
    ('crack_long', lambda: crack(14, 32, 16), 'darken', 'dark'),
    ('crack_web', lambda: crack(15, 32, 32), 'darken', 'dark'),
    ('wax', lambda: wax(16), 'darken', 'dark'),
    ('skid', lambda: skid(17), 'darken', 'dark'),
    ('contact', contact, 'darken', 'contact'),
    ('blob', blob, 'darken', 'blob'),
    ('outline', outline, 'darken', 'outline'),
    ('puddle_a', lambda: puddle(18, 32, 16), 'reflect', 'puddle'),
    ('puddle_b', lambda: puddle(19, 32, 32), 'reflect', 'puddle'),
    ('bays', lambda: bays(20, 16), 'paint', 'paint_white'),
    ('bays_double', lambda: bays(21, 32), 'paint', 'paint_white'),
    ('streaks', lambda: streaks(22), 'darken', 'dark'),
    ('tag_zubo', lambda: dark_tag('ZUBO', 23), 'darken', 'dark'),
    ('tag_vexa', lambda: dark_tag('VEXA', 24), 'darken', 'dark'),
]
PAL_NAMES = list(PALETTES)


def textures():
    """[(name, canvas, mode, default palette)], drawn."""
    out = [(n, f(), mode, pal) for n, f, mode, pal in TEXTURES]
    for n, cv, _, _ in out:
        assert cv.w in (8, 16, 32) and cv.h in (8, 16, 32), n
    return out


def pal_entries(name):
    """16 values: RGB tuples (paint) or factors (darken)."""
    p = list(PALETTES[name]) + [None] * 16
    return p[:16]


# ------------------------------------------------------------- output ----

def c_rgb565(c):
    if c is None:
        return "0"
    return f"RGB565({c[0]}, {c[1]}, {c[2]})"


def emit():
    tex = textures()
    h = ["/* Generated by tools/gen-decals.py. Do not edit by hand. */",
         "#ifndef GAME_DECALS_H", "#define GAME_DECALS_H", "",
         '#include "render/raster.h"', "",
         "/* Decal textures (k_decal_tex) and palettes (k_decal_pal): see the",
         " * generator for what each is. Darken textures use DPAL_DARK. */",
         "enum {"]
    for i, (n, cv, mode, _) in enumerate(tex):
        h.append(f"  DTEX_{n.upper()} = {i}, /* {cv.w}x{cv.h} {mode} */")
    h += [f"  DTEX_COUNT = {len(tex)}", "};", "enum {"]
    for i, n in enumerate(PAL_NAMES):
        h.append(f"  DPAL_{n.upper()} = {i},")
    h += [f"  DPAL_COUNT = {len(PAL_NAMES)}", "};", "",
          "extern const r_texture_t k_decal_tex[DTEX_COUNT];",
          "extern const color_t k_decal_pal[DPAL_COUNT][16];", "", "#endif", ""]

    c = ["/* Generated by tools/gen-decals.py. Do not edit by hand. */",
         '#include "decals.h"', ""]
    for n, cv, mode, _ in tex:
        data = []
        for row in cv.px:
            for x in range(0, cv.w, 2):
                data.append(row[x] | (row[x + 1] << 4))
        c.append(f"static const uint8_t tx_{n}[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            c.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
        c.append("};")
    c.append("")
    c.append("const r_texture_t k_decal_tex[DTEX_COUNT] = {")
    for n, cv, mode, _ in tex:
        c.append(f"    {{tx_{n}, {cv.w.bit_length() - 1}, {cv.h.bit_length() - 1}, "
                 f"{dict(paint=0, darken=1, reflect=2)[mode]}}},")
    c.append("};")
    c.append("")
    c.append("const color_t k_decal_pal[DPAL_COUNT][16] = {")
    for n in PAL_NAMES:
        e = pal_entries(n)
        if n in DARK_PALETTES:
            vals = [str(v if v is not None else 32) for v in e]
        else:
            vals = [c_rgb565(v) for v in e]
        c.append(f"    /* {n} */ {{" + ", ".join(vals) + "},")
    c.append("};")
    return "\n".join(h), "\n".join(c) + "\n"


# ------------------------------------------------------------ preview ----

def write_png(path, w, h, rows):
    raw = b''.join(b'\x00' + bytes(r) for r in rows)
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def preview(path, scale=4):
    """Each texture over a concrete-grey tile (darken ones multiply it),
    paint ones in their default palette and two others."""
    tex = textures()
    cell = 34
    cols = 4
    n = len(tex)
    W, H = cols * cell * scale, ((n + cols - 1) // cols) * cell * scale
    img = [[(60, 60, 64)] * W for _ in range(H)]
    for i, (name, cv, mode, pal) in enumerate(tex):
        ox, oy = (i % cols) * cell, (i // cols) * cell
        bg = (150, 148, 140) if i % 2 else (176, 120, 100)
        for y in range(cv.h):
            for x in range(cv.w):
                k = cv.px[y][x]
                if mode == 'reflect' and k >= 4:
                    f = pal_entries(pal)[k] / 32
                    col = tuple(int(v * f) for v in (150, 170, 200))
                elif mode in ('darken', 'reflect'):
                    f = (pal_entries(pal)[k] or 32) / 32 if k else 1.0
                    col = tuple(int(v * f) for v in bg)
                else:
                    col = pal_entries(pal)[k] if k else bg
                for sy in range(scale):
                    for sx in range(scale):
                        img[(oy + y + 1) * scale + sy][(ox + x + 1) * scale + sx] = col
    rows = [bytearray(v for c in r for v in c) for r in img]
    write_png(path, W, H, rows)


def main():
    args = sys.argv[1:]
    hdr, src = emit()
    if args[:1] == ['--preview']:
        preview(args[1])
        return
    with open(os.path.join(ROOT, 'game', 'decals.h'), 'w') as f:
        f.write(hdr)
    with open(os.path.join(ROOT, 'game', 'decals.c'), 'w') as f:
        f.write(src)


if __name__ == '__main__':
    main()
