#!/usr/bin/env python3
"""Generate game/meshes.c: the static (flash-resident) meshes.

usage: python3 tools/gen-meshes.py > game/meshes.c

Every face is given with the outward normal it should have; the generator
orders each triangle's vertices so that it is counter-clockwise seen from that
side, which is what the renderer's back-face cull expects. All shapes are
original, simple low-poly skatepark pieces.
"""
import math

# Colours (RGB888, emitted through the RGB565 macro).
CUBE = [(220, 80, 70), (240, 170, 60), (90, 180, 90),
        (70, 130, 210), (170, 90, 190), (235, 225, 210)]
GROUND_A = (150, 150, 144)
GROUND_B = (124, 124, 120)
LEDGE_SIDE = (176, 96, 72)
LEDGE_TOP = (200, 196, 186)
RAMP_FACE = (96, 136, 176)
RAMP_DECK = (190, 186, 176)
RAMP_SIDE = (110, 108, 104)
RAIL_BAR = (236, 190, 48)
RAIL_POST = (70, 74, 84)
# The skater: an original blocky figure, no reference to any existing game.
BOARD_DECK = (214, 92, 52)
BOARD_GRIP = (58, 58, 64)
BOARD_WHEELS = (232, 226, 206)
RIDER_PANTS = (52, 64, 100)
RIDER_SHIRT = (36, 170, 150)
RIDER_SKIN = (222, 178, 140)
RIDER_CAP = (250, 204, 44)


class Mesh:
    def __init__(self, name):
        self.name = name
        self.verts = []
        self.tris = []

    def v(self, p):
        p = tuple(round(c, 6) for c in p)
        if p in self.verts:
            return self.verts.index(p)
        self.verts.append(p)
        return len(self.verts) - 1

    def tri(self, a, b, c, normal, color):
        ia, ib, ic = self.v(a), self.v(b), self.v(c)
        A, B, C = self.verts[ia], self.verts[ib], self.verts[ic]
        e1 = [B[i] - A[i] for i in range(3)]
        e2 = [C[i] - A[i] for i in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
             e1[0] * e2[1] - e1[1] * e2[0])
        d = sum(n[i] * normal[i] for i in range(3))
        assert abs(d) > 1e-9, f"{self.name}: degenerate or edge-on face"
        if d < 0:
            ib, ic = ic, ib
        self.tris.append((ia, ib, ic, color))

    def quad(self, a, b, c, d, normal, color):
        """Convex quad a-b-c-d in order around its edge."""
        self.tri(a, b, c, normal, color)
        self.tri(a, c, d, normal, color)

    def bounds(self):
        lo = [min(v[i] for v in self.verts) for i in range(3)]
        hi = [max(v[i] for v in self.verts) for i in range(3)]
        c = [(lo[i] + hi[i]) / 2 for i in range(3)]
        r = max(math.dist(c, v) for v in self.verts)
        return c, r * 1.001 + 1e-4


def box(m, x0, x1, y0, y1, z0, z1, colors, skip=()):
    """Axis-aligned box. colors: dict face -> rgb, faces +x -x +y -y +z -z."""
    faces = {
        '+x': ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), (1, 0, 0)),
        '-x': ((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (-1, 0, 0)),
        '+y': ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (0, 1, 0)),
        '-y': ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, -1, 0)),
        '+z': ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, 1)),
        '-z': ((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (0, 0, -1)),
    }
    for k, (a, b, c, d, n) in faces.items():
        if k not in skip:
            m.quad(a, b, c, d, n, colors[k] if isinstance(colors, dict) else colors)


def cube():
    m = Mesh('cube')
    s = 0.8
    names = ['+x', '-x', '+y', '-y', '+z', '-z']
    box(m, -s, s, -s, s, -s, s, dict(zip(names, CUBE)))
    return m


def ground_block():
    """Two by two 4 m checker tiles; instanced to tile the ground."""
    m = Mesh('ground_block')
    t = 4.0
    for i in range(2):
        for j in range(2):
            col = GROUND_A if (i + j) % 2 == 0 else GROUND_B
            x0, z0 = i * t, j * t
            m.quad((x0, 0, z0), (x0 + t, 0, z0), (x0 + t, 0, z0 + t),
                   (x0, 0, z0 + t), (0, 1, 0), col)
    return m


def ledge():
    """Box ledge: 1.2 m wide, 0.5 m tall, 5 m long, along z. No bottom."""
    m = Mesh('ledge')
    side = {'+x': LEDGE_SIDE, '-x': LEDGE_SIDE, '+z': LEDGE_SIDE,
            '-z': LEDGE_SIDE, '+y': LEDGE_TOP}
    box(m, -0.6, 0.6, 0.0, 0.5, -2.5, 2.5, side, skip=('-y',))
    return m


def quarter_pipe():
    """Quarter pipe facing +z: a circular transition of radius R rising from
    the ground at z=0 to vertical at z=-R, a flat deck behind it, a back wall
    and two side walls. No bottom."""
    m = Mesh('quarter_pipe')
    R, deck, half_w, segs = 2.0, 1.2, 3.0, 6
    # Arc points in (z, y); the arc's centre is (z=0, y=R).
    arc = [(-R * math.sin(a), R - R * math.cos(a))
           for a in (math.pi / 2 * i / segs for i in range(segs + 1))]
    for i in range(segs):
        (za, ya), (zb, yb) = arc[i], arc[i + 1]
        # Normal of the chord, pointing at the arc's centre (up and toward +z).
        mid_a = math.pi / 2 * (i + 0.5) / segs
        n = (0, math.cos(mid_a), math.sin(mid_a))
        m.quad((-half_w, ya, za), (half_w, ya, za), (half_w, yb, zb),
               (-half_w, yb, zb), n, RAMP_FACE)
    zb_back = -R - deck
    m.quad((-half_w, R, -R), (half_w, R, -R), (half_w, R, zb_back),
           (-half_w, R, zb_back), (0, 1, 0), RAMP_DECK)
    m.quad((-half_w, 0, zb_back), (half_w, 0, zb_back), (half_w, R, zb_back),
           (-half_w, R, zb_back), (0, 0, -1), RAMP_SIDE)
    # Side walls: fan from the back-bottom corner, which sees the whole
    # profile (checked by the convexity assert in Mesh.tri).
    profile = arc + [(zb_back, R)]
    corner = (zb_back, 0.0)
    for x, nx in ((-half_w, -1), (half_w, 1)):
        for i in range(len(profile) - 1):
            (za, ya), (zb, yb) = profile[i], profile[i + 1]
            m.tri((x, corner[1], corner[0]), (x, ya, za), (x, yb, zb),
                  (nx, 0, 0), RAMP_SIDE)
    return m


def rail():
    """Flat-bar rail along z: a 6 m bar on two posts."""
    m = Mesh('rail')
    box(m, -0.1, 0.1, 0.5, 0.7, -3.0, 3.0, RAIL_BAR)
    for z in (-2.4, 2.4):
        box(m, -0.06, 0.06, 0.0, 0.5, z - 0.06, z + 0.06, RAIL_POST,
            skip=('+y', '-y'))
    return m


def board():
    """Skateboard in its own frame: +y up, nose toward -z, contact point
    (the wheels' bottom) at the origin. Deck 0.24 x 0.84 m."""
    m = Mesh('board')
    sides = {'+x': BOARD_DECK, '-x': BOARD_DECK, '+z': BOARD_DECK,
             '-z': BOARD_DECK, '-y': BOARD_DECK, '+y': BOARD_GRIP}
    box(m, -0.12, 0.12, 0.07, 0.11, -0.42, 0.42, sides)
    for z in (-0.28, 0.28):  # trucks + wheels, one block per axle
        box(m, -0.13, 0.13, 0.0, 0.07, z - 0.04, z + 0.04, BOARD_WHEELS,
            skip=('+y',))
    return m


# The rider, in parts for the skeleton in game/rig.c. Each part is in its
# own frame with its joint at the origin; limbs hang down -y from the joint
# and face +x (the rider stands sideways on the board, facing +x, the toe
# side). Lengths must match the RIG_* constants in game/rig.h.
THIGH_LEN = 0.38
SHIN_LEN = 0.36
UPPER_ARM_LEN = 0.30
FOREARM_LEN = 0.31
RIDER_SHOES = (40, 40, 48)


def rider_pelvis():
    """Pelvis, origin at its centre; hip joints at (0, -0.02, +-0.10)."""
    m = Mesh('rider_pelvis')
    box(m, -0.11, 0.11, -0.07, 0.07, -0.17, 0.17, RIDER_PANTS)
    return m


def rider_torso():
    """Torso with head and cap, origin at the waist (pelvis top); shoulders
    at (0, 0.44, +-0.24). The cap's peak points +x."""
    m = Mesh('rider_torso')
    box(m, -0.12, 0.12, 0.0, 0.48, -0.19, 0.19, RIDER_SHIRT, skip=('-y',))
    box(m, -0.10, 0.10, 0.48, 0.70, -0.10, 0.10, RIDER_SKIN, skip=('-y',))
    box(m, -0.11, 0.21, 0.66, 0.76, -0.11, 0.11, RIDER_CAP)
    return m


def rider_thigh():
    m = Mesh('rider_thigh')
    box(m, -0.075, 0.075, -THIGH_LEN, 0.0, -0.07, 0.07, RIDER_PANTS,
        skip=('+y',))
    return m


def rider_shin():
    m = Mesh('rider_shin')
    box(m, -0.065, 0.065, -SHIN_LEN, 0.02, -0.06, 0.06, RIDER_PANTS,
        skip=('+y', '-y'))
    return m


def rider_foot():
    """Shoe, origin at the ankle, sole 0.05 below it, toes toward +x."""
    m = Mesh('rider_foot')
    box(m, -0.07, 0.15, -0.05, 0.0, -0.055, 0.055, RIDER_SHOES)
    return m


def rider_upper_arm():
    m = Mesh('rider_upper_arm')
    box(m, -0.055, 0.055, -UPPER_ARM_LEN, 0.03, -0.055, 0.055, RIDER_SHIRT,
        skip=('+y',))
    return m


def rider_forearm():
    """Forearm and hand, origin at the elbow, hand at -FOREARM_LEN."""
    m = Mesh('rider_forearm')
    box(m, -0.045, 0.045, -FOREARM_LEN, 0.0, -0.045, 0.045, RIDER_SKIN,
        skip=('+y',))
    return m


def marker(name, col):
    """Challenge marker: a diamond 0.5 m across floating 1.6 m up, on a
    thin pole. Origin on the ground."""
    m = Mesh(name)
    cy, r, h = 1.6, 0.35, 0.5
    ring = [(r, cy, 0), (0, cy, r), (-r, cy, 0), (0, cy, -r)]
    top, bot = (0, cy + h, 0), (0, cy - h, 0)
    dark = tuple(int(c * 0.7) for c in col)
    for i in range(4):
        a, b = ring[i], ring[(i + 1) % 4]
        mx, mz = (a[0] + b[0]) / 2, (a[2] + b[2]) / 2
        m.tri(a, b, top, (mx, 0.7, mz), col)
        m.tri(a, b, bot, (mx, -0.7, mz), dark)
    box(m, -0.03, 0.03, 0.0, cy - h, -0.03, 0.03, (60, 64, 72),
        skip=('+y', '-y'))
    return m


def fmt(x):
    s = f"{x:.6f}".rstrip('0')
    return (s + '0' if s.endswith('.') else s) + 'f'


def emit(m):
    c, r = m.bounds()
    out = [f"static const vec3_t k_{m.name}_verts[] = {{"]
    for v in m.verts:
        out.append(f"    {{{fmt(v[0])}, {fmt(v[1])}, {fmt(v[2])}}},")
    out.append("};")
    out.append(f"static const mesh_tri_t k_{m.name}_tris[] = {{")
    for a, b, cc, col in m.tris:
        out.append(f"    {{{{{a}, {b}, {cc}}}, RGB565({col[0]}, {col[1]}, {col[2]})}},")
    out.append("};")
    out.append(f"const mesh_t mesh_{m.name} = {{")
    out.append(f"    k_{m.name}_verts, k_{m.name}_tris, {len(m.verts)}, {len(m.tris)},")
    out.append(f"    {{{fmt(c[0])}, {fmt(c[1])}, {fmt(c[2])}}}, {fmt(r)}, NULL, 0, NULL, NULL}};")
    return "\n".join(out)


def main():
    meshes = [cube(), ground_block(), ledge(), quarter_pipe(), rail(),
              board(), rider_pelvis(), rider_torso(), rider_thigh(),
              rider_shin(), rider_foot(), rider_upper_arm(), rider_forearm(),
              marker('marker_open', (255, 196, 40)),
              marker('marker_done', (90, 220, 120))]
    for m in meshes:
        assert len(m.verts) <= 64, m.name  # R_MAX_VERTS
    print("/* Generated by tools/gen-meshes.py. Do not edit by hand. */")
    print('#include "meshes.h"\n')
    print("\n\n".join(emit(m) for m in meshes))


if __name__ == '__main__':
    main()
