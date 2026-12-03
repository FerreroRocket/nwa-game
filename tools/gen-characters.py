#!/usr/bin/env python3
"""Generate game/characters.[ch]: the riders you can pick (CHARACTERS on
the title screen), as static const data.

usage: python3 tools/gen-characters.py [--preview OUT.png]

Each character is an entry of CHARACTERS below: proportions, colours, hair,
top, trousers, accessories, shirt art and stats. The game has no code per
character: it draws whichever entry is chosen through the same skeleton
(game/rig.c), with this entry's bone lengths and its own part meshes
(colours and sizes baked in, like game/meshes.c). Shirt art and the face
are small 4-bit textures drawn here, with box-filtered mip levels and
palettes pre-darkened to every shade level, all in flash (the rasteriser
reads them through r_surftex_t, game/texcache.c registers them after the
level textures). All art is original.

Part frames (must match game/rig.c): x toward the toes (the rider faces
+x), y up, z toward the tail. Limbs hang down -y from their joint at the
origin. The torso's origin is the waist (top of the pelvis); the head's is
the top of the torso (neck_up above the waist).
"""
import os
import sys

# ------------------------------------------------------------------ data --

SKIN = (222, 178, 140)
GOLD = (255, 212, 48)
LIGHT_JEANS = (128, 166, 206)
WHITE_SOLE = (232, 230, 222)

# Proportions are multipliers on the base rider (about 1.75 m standing):
#   height  everything (heads scale by half as much)
#   legs, arms, torso   bone lengths on top of height
#   width   shoulders, hips and the body's width
# hair: style (short, curly, twotone, medium, middle_part, long), colours
#   (twotone: base, highlights). hat: None or 'cone' (a straight-sided
#   rice hat).
# top: tee or hoodie (sleeves down the forearms, a hood on the back);
#   long: the top comes down over the hips to the legs;
#   front / back: shirt art (ART below) or None.
# trousers: fit baggy (wide, over the shoes) or slim.
# accessories: necklace (a gold ring at the neck, a pendant in front),
#   bracelets (gold bands at both wrists).
# quirks: the rider's stats and random event, over NEUTRAL (rider_t in
#   game/skater.h says what each is; durations and the like are in
#   game/tuning.h, "Quirks"). QUIRKS OFF in the game gives everyone
#   NEUTRAL. quirk: one short line for the character screen.
NEUTRAL = dict(land_chance=1.0, ollie_chance=1.0, grind_chance=1.0,
               trans_bail=0.0, ollie_max_pop=0.0, push_bail=0.0,
               prove_tricks=0, pop_height=1.0,
               push_speed=1.0, pump_speed=1.0, carve=1.0, spin=1.0,
               land_limit=1.0, bail_drama=1.0, bail_slide=1.0,
               event='NONE', event_every=0.0, event_chance=0.0)
CHARACTERS = [
    dict(name='ANZU', height=0.90, legs=1.0, arms=0.98, torso=0.98, width=0.90,
         hair=dict(style='long', colour=(66, 40, 26)), hat=None,
         top=dict(type='tee', colour=(30, 30, 34), front='moon', back=None),
         trousers=dict(fit='baggy', colour=(74, 74, 80)),
         shoes=((236, 234, 228), (150, 150, 150)),
         accessories=['necklace', 'bracelets'], quirks=dict(pop_height=0.5),
         quirk="POPS HALF AS HIGH"),
    dict(name='GEORGE', height=1.06, legs=1.0, arms=1.0, torso=1.0, width=1.02,
         hair=dict(style='curly', colour=(104, 66, 38)), hat=None,
         top=dict(type='hoodie', colour=(30, 38, 80), front=None, back='sunset'),
         trousers=dict(fit='slim', colour=LIGHT_JEANS),
         shoes=((40, 40, 48), WHITE_SOLE),
         accessories=[], quirks=dict(
             land_chance=0.25, grind_chance=0.25, ollie_chance=0.9,
             bail_drama=1.5, event='CRASHOUT', event_every=30.0,
             event_chance=0.5),
         quirk="LANDS 1 IN 4 TRICKS. CRASHES OUT"),
    dict(name='STEFAN', height=1.0, legs=1.0, arms=1.0, torso=1.0, width=1.0,
         hair=dict(style='short', colour=(232, 204, 112)), hat=None,
         top=dict(type='tee', colour=(56, 156, 68), front=None, back=None),
         trousers=dict(fit='slim', colour=(36, 48, 100)),
         shoes=((60, 60, 66), WHITE_SOLE),
         accessories=[], quirks=dict(
             event='SLEEP', event_every=120.0, event_chance=0.5),
         quirk="FALLS ASLEEP"),
    dict(name='ETHAN', height=1.06, legs=1.02, arms=1.0, torso=1.0, width=1.0,
         hair=dict(style='twotone', colour=(96, 62, 36),
                   colour2=(230, 200, 124)), hat=None,
         top=dict(type='hoodie', colour=(28, 28, 32), front=None, back=None),
         trousers=dict(fit='slim', colour=LIGHT_JEANS),
         shoes=((200, 60, 50), WHITE_SOLE),
         accessories=[], quirks=dict(
             event='FALL', event_every=45.0, bail_slide=3.0),
         quirk="FALLS OVER. SLIDES A LONG WAY"),
    dict(name='JONNY', height=1.0, legs=1.0, arms=1.0, torso=1.0, width=1.0,
         hair=dict(style='middle_part', colour=(92, 58, 34)), hat=None,
         top=dict(type='hoodie', colour=(142, 98, 62), front=None, back=None),
         trousers=dict(fit='baggy', colour=(128, 130, 136)),
         shoes=((36, 36, 40), WHITE_SOLE),
         accessories=[], quirks=dict(
             push_speed=1.5, pump_speed=1.5, land_limit=1 / 1.5),
         quirk="FAST. SKETCHY LANDINGS BAIL"),
    dict(name='ROBERT', height=0.96, legs=1.0, arms=1.0, torso=1.0, width=1.0,
         hair=dict(style='medium', colour=(122, 82, 48)), hat=None,
         top=dict(type='tee', colour=(236, 236, 232), front=None, back=None),
         trousers=dict(fit='slim', colour=(108, 108, 114)),
         shoes=((44, 44, 50), WHITE_SOLE),
         accessories=[], quirks=dict(carve=1.5, spin=1.5, land_chance=0.75),
         quirk="TURNS FAST. LANDS 3 IN 4 TRICKS"),
    dict(name='ANYA', height=0.95, legs=1.0, arms=0.98, torso=0.98, width=0.90,
         hair=dict(style='long', colour=(130, 88, 52)), hat=None,
         top=dict(type='hoodie', colour=(238, 238, 236), front=None, back=None,
                  long=True),
         trousers=dict(fit='slim', colour=LIGHT_JEANS),
         shoes=((236, 234, 228), (170, 170, 170)),
         accessories=[], quirks=dict(trans_bail=0.15),
         quirk="SHAKY ON RAMPS"),
    dict(name='EDIE', height=1.06, legs=1.02, arms=1.0, torso=1.0, width=1.0,
         hair=dict(style='medium', colour=(22, 20, 24)), hat='cone',
         top=dict(type='tee', colour=(30, 30, 34), front=None, back='bloom'),
         trousers=dict(fit='slim', colour=LIGHT_JEANS),
         shoes=((44, 44, 50), WHITE_SOLE),
         accessories=[], quirks=dict(ollie_max_pop=0.5),
         quirk="CAN'T OLLIE"),
    dict(name='MCSHANE', height=1.1, legs=1.0, arms=1.0, torso=1.0, width=1.15,
         hair=dict(style='short', colour=(98, 62, 36)), hat=None,
         top=dict(type='tee', colour=(238, 238, 234), front=None, back=None),
         trousers=dict(fit='slim', colour=(30, 30, 34)),
         shoes=((44, 44, 50), WHITE_SOLE),
         accessories=[], quirks=dict(push_speed=1.5, pump_speed=1.5),
         quirk="FAST. NO DOWNSIDES"),
    dict(name='RYAN', height=1.02, legs=1.0, arms=1.0, torso=1.0, width=1.0,
         hair=dict(style='short', colour=(170, 136, 86)), hat=None,
         top=dict(type='tee', colour=(238, 238, 234), front='idol', back=None),
         trousers=dict(fit='slim', colour=LIGHT_JEANS),
         shoes=((210, 210, 206), (120, 120, 124)),
         accessories=[], quirks=dict(
             push_bail=0.75, land_chance=0.25, ollie_chance=0.25,
             grind_chance=0.25, prove_tricks=2),
         quirk="1 IN 4: PUSH, 2 TRICKS. THEN AURA"),
]

# Figures drawn on the same skeleton that aren't riders you can pick:
# the ALI STRIKE skydiver (game/strike.c), emitted as k_skydiver. Top
# type 'suit': a one-piece jumpsuit (long sleeves, no hood), with
# trousers of the same colour. Accessories: goggles (a strap round the
# head and a tinted lens over the eyes), stripe (a band round the chest).
SKYDIVER = dict(
    name='SKYDIVER', height=1.0, legs=1.0, arms=1.0, torso=1.0, width=1.05,
    hair=dict(style='short', colour=(60, 44, 34)), hat=None,
    top=dict(type='suit', colour=(255, 120, 24), front=None, back=None,
             long=True, stripe=(250, 232, 60)),
    trousers=dict(fit='slim', colour=(255, 120, 24)),
    shoes=((40, 40, 46), (90, 90, 96)),
    accessories=['goggles', 'stripe'], quirks={}, quirk="")
GOGGLE_STRAP = (36, 36, 44)
GOGGLE_LENS = (80, 210, 250)

HAT_STRAW = (212, 188, 126)

# Base skeleton (height 1; game/rig.h RIG_* are these).
THIGH, SHIN, UPPER_ARM, FOREARM = 0.38, 0.36, 0.30, 0.31
HIP_DROP, HIP_HALF, WAIST_UP = 0.02, 0.10, 0.07
SHOULDER_UP, SHOULDER_HALF, NECK_UP = 0.44, 0.24, 0.48

# Textures: a shade level for lit rider faces (0.2 + 0.06 k = 0.98).
BASE_SHADE = 13
SHADE0, SHADE_STEP, SHADES = 0.2, 0.06, 16

# ------------------------------------------------------------------- art --
# Shirt art and the face: index grids (top row first) over a palette,
# index 0 the cloth (or skin). Characters: '.' = 0, others per ART_KEYS.

ART = {
    # Anzu, front of a black tee: a small grey crescent and a star.
    'moon': (16, 16, {'w': (150, 150, 152)}, [
        '................',
        '................',
        '................',
        '.......ww.......',
        '......ww....w...',
        '.....ww....www..',
        '.....ww.....w...',
        '.....ww.........',
        '......ww........',
        '.......www......',
        '................',
        '................',
        '................',
        '................',
        '................',
        '................',
    ]),
    # George, back of a navy hoodie (the hood covers the top rows): a sun
    # sinking behind waves, in muted greys and tan.
    'sunset': (16, 16, {'o': (132, 118, 104), 'y': (176, 164, 146),
                        'w': (168, 174, 186)}, [
        '................',
        '................',
        '................',
        '................',
        '................',
        '................',
        '.....oyyyo......',
        '....oyyyyyo.....',
        '...oooyyyooo....',
        '...oooooooo.....',
        '..wwww..wwww....',
        '.w....ww....w...',
        '................',
        '..wwww..wwww....',
        '.w....ww....w...',
        '................',
    ]),
    # Edie, back of a black tee: a pink five-petal bloom round a white eye.
    'bloom': (16, 16, {'p': (236, 92, 140), 'w': (240, 240, 236),
                       'g': (90, 180, 110)}, [
        '................',
        '................',
        '................',
        '.......pp.......',
        '......pppp......',
        '..pp..pppp..pp..',
        '.pppp.pwwp.pppp.',
        '..ppppwwwwpppp..',
        '.....pwwwwp.....',
        '....pp.ww.pp....',
        '...ppp....ppp...',
        '...ppp.gg.ppp...',
        '........g.......',
        '.......gg.......',
        '........g.......',
        '................',
    ]),
    # Ryan, front of a white tee: an original cartoon idol (a girl with a
    # pink bob, big eyes and a yellow star), drawn for this game.
    'idol': (16, 16, {'p': (236, 110, 160), 'k': (50, 40, 60),
                      's': (246, 214, 186), 'y': (250, 210, 60),
                      'b': (90, 140, 220)}, [
        '................',
        '.....pppppp.....',
        '....pppppppp..y.',
        '...pppppppppp.yy',
        '...ppssssssppy..',
        '...pssssssssp...',
        '...pskbsskbsp...',
        '...pskksskksp...',
        '...pssssssssp...',
        '....ssskksss....',
        '.....ssssss.....',
        '......bbbb......',
        '....bbbbbbbb....',
        '...bbbbbbbbbb...',
        '................',
        '................',
    ]),
    # Everyone's face (front of the head): eyes and a mouth. The hair
    # covers the top rows.
    'face': (8, 8, {'e': (40, 30, 30), 'm': (176, 110, 96)}, [
        '........',
        '........',
        '........',
        '........',
        '..e..e..',
        '........',
        '...mm...',
        '........',
    ]),
}


def art_palette(name, base):
    """16 colours: base, the art's, then the mip averages added later."""
    _, _, keys, _ = ART[name]
    pal = [base] + [keys[k] for k in sorted(keys)]
    return pal


def art_grid(name, base):
    w, h, keys, rows = ART[name]
    order = sorted(keys)
    assert len(rows) == h and all(len(r) == w for r in rows), name
    return [[0 if c == '.' else 1 + order.index(c) for c in r] for r in rows]


def nearest(c, cols):
    best, bi = None, 0
    for i, q in cols:
        d = 2 * (c[0] - q[0]) ** 2 + 4 * (c[1] - q[1]) ** 2 + 3 * (c[2] - q[2]) ** 2
        if best is None or d < best:
            best, bi = d, i
    return bi


class Tex:
    """A shirt-art texture for one cloth colour: levels + palette."""

    def __init__(self, art, base):
        self.key = (art, base)
        self.w, self.h = ART[art][0], ART[art][1]
        pal = art_palette(art, base)
        grid = art_grid(art, base)
        levels = [grid]
        cur = [[pal[i] for i in row] for row in grid]
        w, h = self.w, self.h
        cols = list(enumerate(pal))
        while min(w, h) > 4:
            w, h = w // 2, h // 2
            cur = [[tuple((cur[2 * y][2 * x][k] + cur[2 * y][2 * x + 1][k] +
                           cur[2 * y + 1][2 * x][k] + cur[2 * y + 1][2 * x + 1][k]) / 4
                          for k in range(3)) for x in range(w)] for y in range(h)]
            # Filtered levels may take a blend as a new colour while there's
            # room, so small art fades rather than vanishing or flashing.
            row_out = []
            for row in cur:
                out = []
                for c in row:
                    i = nearest(c, cols)
                    q = cols[i][1]
                    err = sum((c[k] - q[k]) ** 2 for k in range(3))
                    if err > 300 and len(pal) < 15:
                        pal.append(tuple(int(round(v)) for v in c))
                        cols = list(enumerate(pal))
                        i = len(pal) - 1
                    out.append(i)
                row_out.append(out)
            levels.append(row_out)
        avg = tuple(sum(c[k] for row in cur for c in row) / (w * h) for k in range(3))
        pal.append(tuple(int(round(v)) for v in avg))
        a = len(pal) - 1
        levels.append([[a, a], [a, a]])
        assert len(pal) <= 16, art
        self.pal = pal + [(0, 0, 0)] * (16 - len(pal))
        self.levels = levels
        self.avg = self.pal[a]


# --------------------------------------------------------------- meshes --

class Mesh:
    def __init__(self, name):
        self.name = name
        self.verts = []
        self.tris = []  # (a, b, c, colour, tex or None, uv or None)

    def v(self, p):
        p = tuple(round(c, 6) for c in p)
        if p in self.verts:
            return self.verts.index(p)
        self.verts.append(p)
        return len(self.verts) - 1

    def tri(self, a, b, c, normal, color, tex=None, uv=None):
        ia, ib, ic = self.v(a), self.v(b), self.v(c)
        A, B, C = self.verts[ia], self.verts[ib], self.verts[ic]
        e1 = [B[i] - A[i] for i in range(3)]
        e2 = [C[i] - A[i] for i in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
             e1[0] * e2[1] - e1[1] * e2[0])
        d = sum(n[i] * normal[i] for i in range(3))
        assert abs(d) > 1e-12, f"{self.name}: degenerate or edge-on face"
        if d < 0:
            ib, ic = ic, ib
            if uv:
                uv = [uv[0], uv[2], uv[1]]
        self.tris.append((ia, ib, ic, color, tex, uv))

    def quad(self, a, b, c, d, normal, color, tex=None, uv=None):
        if uv:
            self.tri(a, b, c, normal, color, tex, [uv[0], uv[1], uv[2]])
            self.tri(a, c, d, normal, color, tex, [uv[0], uv[2], uv[3]])
        else:
            self.tri(a, b, c, normal, color)
            self.tri(a, c, d, normal, color)

    def box(self, x0, x1, y0, y1, z0, z1, colors, skip=(), tex=None):
        """colors: rgb or {face: rgb}; tex: {face: Tex} textures that face
        whole (u screen-right seen from outside, v down)."""
        F = {
            '+x': ((x1, y1, z1), (x1, y1, z0), (x1, y0, z0), (x1, y0, z1), (1, 0, 0)),
            '-x': ((x0, y1, z0), (x0, y1, z1), (x0, y0, z1), (x0, y0, z0), (-1, 0, 0)),
            '+y': ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (0, 1, 0)),
            '-y': ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, -1, 0)),
            '+z': ((x0, y1, z1), (x1, y1, z1), (x1, y0, z1), (x0, y0, z1), (0, 0, 1)),
            '-z': ((x1, y1, z0), (x0, y1, z0), (x0, y0, z0), (x1, y0, z0), (0, 0, -1)),
        }
        for k, (a, b, c, d, n) in F.items():
            if k in skip:
                continue
            col = colors[k] if isinstance(colors, dict) else colors
            t = (tex or {}).get(k)
            if t:
                W, H = t.w * 8, t.h * 8  # R_MESH_UV_ONE
                # +x/-x/+z/-z corners above run top-left, top-right,
                # bottom-right, bottom-left seen from outside.
                self.quad(a, b, c, d, n, t.avg, t, [(0, 0), (W, 0), (W, H), (0, H)])
            else:
                self.quad(a, b, c, d, n, col)

    def bounds(self):
        lo = [min(v[i] for v in self.verts) for i in range(3)]
        hi = [max(v[i] for v in self.verts) for i in range(3)]
        c = [(lo[i] + hi[i]) / 2 for i in range(3)]
        r = max(sum((c[i] - v[i]) ** 2 for i in range(3)) ** 0.5 for v in self.verts)
        return c, r * 1.001 + 1e-4


def sun_tint(f):
    """Shade level f's factor per channel (game/texcache.c sun_tint): the
    light a surface with that much light gets from the golden-hour sun
    (tuning.h SUN_*), cool when dark (shadow), warm when bright."""
    import re
    src = open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                            'game', 'tuning.h')).read()
    v = {k: float(re.search(r'#define %s (-?[0-9.]+)f' % k, src).group(1))
         for k in ('SUN_AMBIENT', 'SUN_AMB_R', 'SUN_AMB_G', 'SUN_AMB_B',
                   'SUN_LIGHT_R', 'SUN_LIGHT_G', 'SUN_LIGHT_B')}
    amb = v['SUN_AMBIENT']
    A = [amb * v['SUN_AMB_' + c] for c in 'RGB']
    S = [(1 - amb) * v['SUN_LIGHT_' + c] for c in 'RGB']
    lum = lambda c: 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]
    s_ = max(0.0, (f - lum(A)) / lum(S))
    L = [A[i] + s_ * S[i] for i in range(3)]
    return [L[i] * f / lum(L) for i in range(3)]


def shade(c, k):
    t = sun_tint(k)
    return tuple(max(0, min(255, int(c[i] * t[i] + 0.5))) for i in range(3))


class Body:
    """A character's sizes (m)."""

    def __init__(self, ch):
        h = ch['height']
        self.h = h
        self.head = 1.0 + (h - 1.0) * 0.5
        self.thigh = THIGH * h * ch['legs']
        self.shin = SHIN * h * ch['legs']
        self.upper_arm = UPPER_ARM * h * ch['arms']
        self.forearm = FOREARM * h * ch['arms']
        self.hip_drop = HIP_DROP * h
        self.hip_half = HIP_HALF * h * ch['width']
        self.waist_up = WAIST_UP * h
        self.shoulder_up = SHOULDER_UP * h * ch['torso']
        self.shoulder_half = SHOULDER_HALF * h * ch['width']
        self.neck_up = NECK_UP * h * ch['torso']
        self.w = h * ch['width']  # body width scale


def tex_for(texs, art, base):
    key = (art, base)
    if key not in texs:
        texs[key] = Tex(art, base)
    return texs[key]


def part_meshes(i, ch, texs):
    """The character's 9 part meshes: pelvis, torso, head, thigh, shin,
    foot, upper arm, forearm (pairs share one)."""
    b = Body(ch)
    pre = f"ch{i}_"
    top, trs = ch['top'], ch['trousers']
    tc, pc = top['colour'], trs['colour']
    hoodie = top['type'] == 'hoodie'
    sleeves = hoodie or top['type'] == 'suit'  # down to the wrists
    baggy = trs['fit'] == 'baggy'
    acc = ch['accessories']
    w = b.w

    pelvis = Mesh(pre + 'pelvis')
    px, pz = (0.12, 0.18) if baggy else (0.105, 0.165)
    pelvis.box(-px * w, px * w, -0.07 * b.h, 0.07 * b.h, -pz * w, pz * w, pc)

    torso = Mesh(pre + 'torso')
    T = b.neck_up
    tx, tz = 0.12 * w, 0.19 * w
    ttex = {}
    if top.get('front'):
        ttex['+x'] = tex_for(texs, top['front'], tc)
    if top.get('back'):
        ttex['-x'] = tex_for(texs, top['back'], tc)
    # A long top covers the pelvis (down to its bottom, 0.14 below the
    # waist), so it reaches the legs.
    y0 = -0.14 * b.h if top.get('long') else 0.0
    torso.box(-tx, tx, y0, T, -tz, tz, tc, skip=('-y',), tex=ttex)
    if hoodie:
        hood = shade(tc, 0.85) if sum(tc) > 200 else shade(tc, 1.25)
        # The hood bunched on the back, and its rim round the neck.
        torso.box(-tx - 0.07 * w, -tx, T - 0.17 * b.h, T + 0.02, -0.12 * w,
                  0.12 * w, hood, skip=('+x',))
        torso.box(-tx + 0.01, tx - 0.03, T, T + 0.035, -0.12 * w, 0.12 * w,
                  hood, skip=('-y',))
        # Front pocket.
        torso.box(tx, tx + 0.012, 0.05 * b.h, 0.19 * b.h, -0.11 * w, 0.11 * w,
                  shade(tc, 0.8), skip=('-x',))
    if 'stripe' in acc:
        torso.box(-tx - 0.006, tx + 0.006, 0.52 * T, 0.64 * T, -tz - 0.006,
                  tz + 0.006, top['stripe'], skip=('-y', '+y'))
    if 'necklace' in acc:
        r = 0.108 * b.head
        torso.box(-r, r, T, T + 0.028, -r, r, GOLD, skip=('-y',))
        torso.box(tx, tx + 0.012, T - 0.09, T - 0.04, -0.025, 0.025, GOLD,
                  skip=('-x',))

    head = Mesh(pre + 'head')
    a, hh = 0.10 * b.head, 0.22 * b.head
    face = tex_for(texs, 'face', SKIN)
    head.box(-a, a, 0.0, hh, -a, a, SKIN, skip=('-y',), tex={'+x': face})
    # Long hair hangs over the back of the top: behind the hood if there
    # is one (head and torso share x and z).
    back = -tx - (0.07 * w if hoodie else 0.0)
    hair_meshes(head, ch, a, hh, back)
    if 'goggles' in acc:
        g = 0.012
        head.box(-a - g, a + g, 0.36 * hh, 0.52 * hh, -a - g, a + g,
                 GOGGLE_STRAP, skip=('-y', '+y'))
        head.box(a + g, a + g + 0.025, 0.32 * hh, 0.58 * hh, -0.085 * b.head,
                 0.085 * b.head, GOGGLE_LENS, skip=('-x',))

    thigh = Mesh(pre + 'thigh')
    lx, lz = (0.085, 0.08) if baggy else (0.068, 0.063)
    thigh.box(-lx * w, lx * w, -b.thigh, 0.0, -lz * w, lz * w, pc, skip=('+y',))

    shin = Mesh(pre + 'shin')
    sx, sz = (0.082, 0.078) if baggy else (0.058, 0.054)
    s_bot = -b.shin - (0.03 if baggy else 0.0)
    shin.box(-sx * w, sx * w, s_bot, 0.02, -sz * w, sz * w, pc, skip=('+y',))

    foot = Mesh(pre + 'foot')
    shoe, sole = ch['shoes']
    foot.box(-0.07, 0.15, -0.035, 0.0, -0.055, 0.055, shoe, skip=('-y',))
    foot.box(-0.075, 0.155, -0.05, -0.035, -0.058, 0.058, sole, skip=('+y',))

    upper = Mesh(pre + 'upper_arm')
    U = b.upper_arm
    if sleeves:
        upper.box(-0.058, 0.058, -U, 0.03, -0.058, 0.058, tc, skip=('+y',))
    else:
        cut = -0.5 * U
        upper.box(-0.06, 0.06, cut, 0.03, -0.06, 0.06, tc, skip=('+y',))
        upper.box(-0.045, 0.045, -U, cut, -0.045, 0.045, SKIN, skip=('+y', '-y'))

    fore = Mesh(pre + 'forearm')
    F = b.forearm
    hand = 0.075
    if sleeves:
        fore.box(-0.052, 0.052, -F + hand, 0.0, -0.052, 0.052, tc, skip=('+y',))
        fore.box(-0.04, 0.04, -F, -F + hand, -0.04, 0.04, SKIN, skip=('+y',))
    else:
        fore.box(-0.045, 0.045, -F, 0.0, -0.045, 0.045, SKIN, skip=('+y',))
    if 'bracelets' in acc:
        fore.box(-0.054, 0.054, -F + hand, -F + hand + 0.03, -0.054, 0.054,
                 GOLD, skip=('+y', '-y'))

    return [pelvis, torso, head, thigh, shin, foot, upper, fore]


def hair_meshes(m, ch, a, hh, back):
    """Hair (and hat) on the head mesh: head box x, z in -a..a, y 0..hh;
    back: x of the back of the top (hood included) below the head."""
    hc = ch['hair']['colour']
    st = ch['hair']['style']
    o = 0.018  # how far hair stands off the head
    top = hh + 0.03
    fringe = 0.64 * hh
    if st == 'middle_part':
        # Two halves meeting at a parting down the middle (skin shows in a
        # thin line), falling to the jaw at the sides; behind, it stops at
        # the hairline, above the neck.
        g = 0.012
        m.box(-a - o, a + o * 0.6, fringe, top, g, a + o, hc)
        m.box(-a - o, a + o * 0.6, fringe, top, -a - o, -g, hc)
        m.box(-a - o, a * 0.35, 0.2 * hh, fringe, a, a + o, hc, skip=('+y',))
        m.box(-a - o, a * 0.35, 0.2 * hh, fringe, -a - o, -a, hc, skip=('+y',))
        m.box(-a - o, -a, 0.2 * hh, fringe, -a, a, hc, skip=('+y', '+z', '-z'))
    elif st in ('short', 'curly', 'twotone'):
        m.box(-a - o, a + o * 0.6, fringe, top - 0.01, -a - o, a + o, hc)
        m.box(-a - o, -a, 0.3 * hh, fringe, -a - o, a + o, hc, skip=('+y',))
        if st == 'curly':
            # Curls: little lumps over the crown.
            for (x, z) in ((-0.05, -0.045), (0.035, -0.05), (-0.045, 0.05),
                           (0.04, 0.045)):
                c = 0.036
                m.box(x * a / 0.1 - c, x * a / 0.1 + c, top - 0.012, top + 0.022,
                      z * a / 0.1 - c, z * a / 0.1 + c, hc, skip=('-y',))
        if st == 'twotone':
            # Blond streaks over the brown, front to back.
            h2 = ch['hair']['colour2']
            for z in (-0.07, -0.02, 0.03, 0.075):
                zz = z * a / 0.1
                m.box(-a - o + 0.01, a + o * 0.6 - 0.005, top - 0.012, top + 0.006,
                      zz - 0.014, zz + 0.014, h2, skip=('-y',))
    elif st == 'medium':
        if not ch['hat']:  # (under a hat, the hat is the top)
            m.box(-a - o, a + o * 0.6, fringe, top, -a - o, a + o, hc)
        m.box(-a - o, -a, 0.05 * hh, fringe, -a - o, a + o, hc, skip=('+y',))
        m.box(-a, a * 0.2, 0.3 * hh, fringe, a, a + o, hc, skip=('+y', '-x'))
        m.box(-a, a * 0.2, 0.3 * hh, fringe, -a - o, -a, hc, skip=('+y', '-x'))
    elif st == 'long':
        # Down past the shoulders at the back, to the chin at the sides.
        m.box(-a - o, a + o * 0.6, fringe, top, -a - o, a + o, hc)
        x0 = min(-a - 0.035, back - 0.02)
        m.box(x0, -a, -0.24 * hh / 0.22, fringe, -a - o - 0.01,
              a + o + 0.01, hc, skip=('+y',))
        m.box(-a, a * 0.5, 0.05 * hh, fringe, a, a + o + 0.01, hc, skip=('+y', '-x'))
        m.box(-a, a * 0.5, 0.05 * hh, fringe, -a - o - 0.01, -a, hc,
              skip=('+y', '-x'))
    else:
        raise ValueError(st)
    if ch['hat'] == 'cone':
        cone_hat(m, a, hh)


def cone_hat(m, a, hh):
    """A low-poly rice hat: one straight-sided, shallow cone (8 sides)
    from a wide rim to its point, and its underside."""
    import math
    n, rb = 8, 0.27 * a / 0.1
    y0 = 0.8 * hh
    apex = (0.0, y0 + 0.17 * a / 0.1, 0.0)
    rim = [(rb * math.cos(2 * math.pi * (k + 0.5) / n), y0,
            rb * math.sin(2 * math.pi * (k + 0.5) / n)) for k in range(n)]
    under = shade(HAT_STRAW, 0.7)
    for k in range(n):
        k2 = (k + 1) % n
        mx, mz = (rim[k][0] + rim[k2][0]) / 2, (rim[k][2] + rim[k2][2]) / 2
        # outward and up: the slope's normal (rise over run of the cone)
        rise = apex[1] - y0
        nrm = (mx * rise, mx * mx + mz * mz, mz * rise)
        col = HAT_STRAW if k % 2 == 0 else shade(HAT_STRAW, 0.9)
        m.tri(rim[k], rim[k2], apex, nrm, col)
        m.tri(rim[k], rim[k2], (0.0, y0 + 0.02, 0.0), (0, -1, 0), under)


# --------------------------------------------------------------- output --

def fmt(x):
    s = f"{x:.6f}".rstrip('0')
    return (s + '0' if s.endswith('.') else s) + 'f'


def emit_mesh(m, tex_index):
    c, r = m.bounds()
    out = [f"static const vec3_t k_{m.name}_verts[] = {{"]
    for v in m.verts:
        out.append(f"    {{{fmt(v[0])}, {fmt(v[1])}, {fmt(v[2])}}},")
    out.append("};")
    out.append(f"static const mesh_tri_t k_{m.name}_tris[] = {{")
    for a, b, cc, col, _, _ in m.tris:
        out.append(f"    {{{{{a}, {b}, {cc}}}, RGB565({col[0]}, {col[1]}, {col[2]})}},")
    out.append("};")
    textured = any(t[4] for t in m.tris)
    tm, uv = "NULL", "NULL"
    if textured:
        out.append(f"static const uint8_t k_{m.name}_tmat[] = {{")
        out.append("    " + ", ".join(
            f"{tex_index(t[4])}, {BASE_SHADE}" if t[4] else "R_TEX_NONE, 0"
            for t in m.tris) + ",")
        out.append("};")
        out.append(f"static const int16_t k_{m.name}_uv[] = {{")
        for t in m.tris:
            q = t[5] or [(0, 0)] * 3
            out.append("    " + ", ".join(f"{u}, {v}" for u, v in q) + ",")
        out.append("};")
        tm, uv = f"k_{m.name}_tmat", f"k_{m.name}_uv"
    out.append(f"static const mesh_t k_{m.name} = {{")
    out.append(f"    k_{m.name}_verts, k_{m.name}_tris, {len(m.verts)}, {len(m.tris)},")
    out.append(f"    {{{fmt(c[0])}, {fmt(c[1])}, {fmt(c[2])}}}, {fmt(r)}, NULL, 0, {tm}, {uv}}};")
    return "\n".join(out)


def pack(px):
    data = []
    for row in px:
        for x in range(0, len(row), 2):
            data.append(row[x] | (row[x + 1] << 4))
    return data


def build():
    texs = {}
    parts = [part_meshes(i, ch, texs)
             for i, ch in enumerate(CHARACTERS + [SKYDIVER])]
    for ps in parts:
        for m in ps:
            assert len(m.verts) <= 64, (m.name, len(m.verts))  # R_MAX_VERTS
    return parts, list(texs.values())


def emit_character(c, i, ch):
    """A character_t initialiser (with a trailing comma) onto c."""
    b = Body(ch)
    p = f"&k_ch{i}_"
    c.append(f"    {{\"{ch['name']}\",")
    c.append(f"     {{{fmt(b.thigh)}, {fmt(b.shin)}, {fmt(b.upper_arm)}, {fmt(b.forearm)}, "
             f"{fmt(b.hip_drop)}, {fmt(b.hip_half)}, {fmt(b.waist_up)},")
    c.append(f"      {fmt(b.shoulder_up)}, {fmt(b.shoulder_half)}, {fmt(b.neck_up)}}},")
    c.append(f"     {{{p}pelvis, {p}torso, {p}head, {p}thigh, {p}thigh, {p}shin, {p}shin,")
    c.append(f"      {p}foot, {p}foot, {p}upper_arm, {p}upper_arm, {p}forearm, {p}forearm}},")
    q = dict(NEUTRAL, **ch['quirks'])
    assert set(q) == set(NEUTRAL), ch['name']
    fields = [f".{k} = QUIRK_EV_{v}" if k == 'event' else
              f".{k} = {v}" if isinstance(v, int) else f".{k} = {fmt(v)}"
              for k, v in q.items()]
    rows = [", ".join(fields[j:j + 4]) for j in range(0, len(fields), 4)]
    c.append("     {" + ",\n      ".join(rows) + "},")
    c.append(f"     \"{ch['quirk']}\", {fmt(ch['height'])}}},")


def main():
    args = sys.argv[1:]
    parts, texs = build()
    if args[:1] == ['--preview']:
        preview(args[1], texs)
        return
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'game')
    order = {t.key: k for k, t in enumerate(texs)}
    tex_index = lambda t: f"TEX_COUNT + {order[t.key]}"

    c = ["/* Generated by tools/gen-characters.py. Do not edit by hand. */",
         '#include "characters.h"', '', '#include "textures.h"', '']
    for k, t in enumerate(texs):
        data = [b for lv in t.levels for b in pack(lv)]
        c.append(f"/* {t.key[0]} on RGB({t.key[1][0]}, {t.key[1][1]}, {t.key[1][2]}) */")
        c.append(f"static const uint8_t k_ctex{k}_texels[] = {{")
        for j in range(0, len(data), 16):
            c.append("    " + ", ".join(f"0x{v:02X}" for v in data[j:j + 16]) + ",")
        c.append("};")
        c.append(f"static const color_t k_ctex{k}_pals[{SHADES} * 16] = {{")
        for s in range(SHADES):
            f = SHADE0 + SHADE_STEP * s
            cols = [shade(p, f) for p in t.pal]
            c.append("    " + ", ".join(f"RGB565({r}, {g}, {b})" for r, g, b in cols) + ",")
        c.append("};")
    c.append("const r_surftex_t k_char_tex[CHAR_TEX_COUNT] = {")
    for k, t in enumerate(texs):
        c.append(f"    {{k_ctex{k}_texels, k_ctex{k}_pals, {t.w.bit_length() - 1}, "
                 f"{t.h.bit_length() - 1}, {len(t.levels)}}},")
    c.append("};")
    c.append("")
    for ps in parts:
        for m in ps:
            c.append(emit_mesh(m, tex_index))
            c.append("")
    c.append("const character_t k_characters[CHARACTER_COUNT] = {")
    for i, ch in enumerate(CHARACTERS):
        emit_character(c, i, ch)
    c.append("};")
    c.append("/* Not a rider you can pick: the ALI STRIKE skydiver (strike.c). */")
    c.append("const character_t k_skydiver =")
    emit_character(c, len(CHARACTERS), SKYDIVER)
    c[-1] = c[-1].rstrip(',') + ';'



    h = ["/* Generated by tools/gen-characters.py. Do not edit by hand. */",
         "#ifndef GAME_CHARACTERS_H", "#define GAME_CHARACTERS_H", "",
         '#include "character.h"', '#include "render/raster.h"', "",
         f"#define CHARACTER_COUNT {len(CHARACTERS)}",
         "/* Shirt art and the face: surface textures registered after the",
         " * level's (texcache.c), indices TEX_COUNT + k. In flash. */",
         f"#define CHAR_TEX_COUNT {len(texs)}", "",
         "extern const character_t k_characters[CHARACTER_COUNT];",
         "/* Not a rider you can pick: the ALI STRIKE skydiver (strike.c). */",
         "extern const character_t k_skydiver;",
         "extern const r_surftex_t k_char_tex[CHAR_TEX_COUNT];", "", "#endif", ""]
    with open(os.path.join(root, 'characters.c'), 'w') as f:
        f.write("\n".join(c) + "\n")
    with open(os.path.join(root, 'characters.h'), 'w') as f:
        f.write("\n".join(h))


def preview(path, texs):
    """The textures' level 0, 8x, side by side (a quick look at the art)."""
    import struct
    import zlib
    S = 8
    W = sum(t.w * S + 4 for t in texs)
    H = max(t.h for t in texs) * S
    img = [[(40, 40, 40)] * W for _ in range(H)]
    x0 = 0
    for t in texs:
        for y in range(t.h * S):
            for x in range(t.w * S):
                img[y][x0 + x] = t.pal[t.levels[0][y // S][x // S]]
        x0 += t.w * S + 4
    raw = b"".join(b"\0" + bytes(c for p in row for c in p) for row in img)
    chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(
        ">I", zlib.crc32(k + d) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


if __name__ == '__main__':
    main()
