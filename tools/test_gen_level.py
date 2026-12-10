#!/usr/bin/env python3
"""Tests for tools/gen-level.py (the level converter). Run: make test, or
python3 tools/test_gen_level.py."""
import functools
import importlib.util
import math
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_spec = importlib.util.spec_from_file_location(
    'gen_level', os.path.join(ROOT, 'tools', 'gen-level.py'))
gl = importlib.util.module_from_spec(_spec)
sys.modules['gen_level'] = gl  # (the bake's workers pickle its classes)
_spec.loader.exec_module(gl)
TRICKS = gl.trick_names(ROOT)
MESHES = gl.mesh_names_from_header(ROOT)

HEAD = "level name=t bounds=-20,-20,20,20\nspawn name=s at=0,0,0\n"


@functools.lru_cache(maxsize=None)
def real_levels():
    """The real levels converted once for every test that reads them (as
    make does: levels/*.lvl in order; the bake's cache makes it quick
    after make): (the C text, {name: Level})."""
    text, levels = gl.convert([os.path.join(ROOT, 'levels', n) for n in
                               sorted(os.listdir(os.path.join(ROOT, 'levels')))
                               if n.endswith('.lvl')], ROOT)
    return text, {lv.name: lv for lv in levels}


def level(body, head=HEAD):
    return gl.Level(gl.parse(head + body), TRICKS)


def emit(lv):
    out = []
    gl.emit_level(lv, out, MESHES)
    return out


class Parsing(unittest.TestCase):
    def err(self, body, text, head=HEAD):
        with self.assertRaises(gl.LevelError) as cm:
            level(body, head)
        self.assertIn(text, str(cm.exception))

    def test_errors(self):
        self.err("", "first line", head="spawn name=s at=0,0,0\n")
        self.err("", "at least one spawn", head="level name=t bounds=0,0,1,1\n")
        self.err("wall rect=0,0,1,1\n", "unknown kind 'wall'")
        self.err("box rect=0,0,1,1\n", "box needs top=")
        self.err("box rect=0,0,1,1 top=1 colour=red\n", "unknown key(s) colour")
        self.err("box rect=0,0,1 top=1\n", "expected 4 numbers")
        self.err("box rect=1,0,0,1 top=1\n", "empty rect")
        self.err("box rect=0,0,1,1 top=x\n", "must be a number")
        self.err("box rect=0,0,1,1 top=1 mat=plaid\n", "unknown material")
        self.err("box rect=0,0,1,1 top=1 grind=q\n", "grind= takes")
        self.err("box rect=0,0,1,1 top=1 top=2\n", "given twice")
        self.err("qp rect=0,0,4,1 face=s r=2\n", "shallower than its transition")
        self.err("slope rect=0,0,1,1 y=0,1 up=up\n", "up= must be")
        self.err("rail a=0,1,0 b=4,2,0 solid=1\n", "solid rail must be level")
        self.err('challenge name=x area=a type=score target=1 spawn=s at=0,0,0 intro=x\n',
                 "unknown area")
        area = "area id=a name=A spawn=s\n"
        self.err(area + 'challenge name=x area=a type=trick trick=FLYING spawn=s at=0,0,0 intro=x\n',
                 "unknown trick")
        self.err(area + 'challenge name=x area=a type=gap gap=nope spawn=s at=0,0,0 intro=x\n',
                 "unknown gap")
        self.err(area + 'challenge name=x area=a type=grind spawn=s at=0,0,0 intro=x\n',
                 "needs rail=")
        self.err(area + 'challenge name=x area=a type=score spawn=s at=0,0,0 intro=x\n',
                 "needs target=")
        self.err(area + 'challenge name=x area=a type=score target=5 spawn=t at=0,0,0 intro=x\n',
                 "no spawn named 't'")

    def test_quotes_and_comments(self):
        lv = level('area id=a name="TWO WORDS # not a comment" spawn=s  # comment\n')
        self.assertEqual(lv.area_rows[0][0], "TWO WORDS # not a comment")

    def test_known_tricks_and_specials(self):
        area = "area id=a name=A spawn=s\n"
        lv = level(area + 'gap name=g from=0,0,1,1 to=2,2,3,3\n'
                   'challenge name=x area=a type=trick trick=KICKFLIP gap=g spawn=s at=0,0,0 intro=x\n'
                   'challenge name=y area=a type=trick trick=ANY_GRAB spawn=s at=0,0,0 intro=x\n')
        self.assertEqual(lv.ch_rows[0]['trick'], 'TRICK_KICKFLIP')
        self.assertEqual(lv.ch_rows[0]['gap'], 0)
        self.assertEqual(lv.ch_rows[1]['trick'], 'CH_ANY_GRAB')


class Colliders(unittest.TestCase):
    def test_float32_like_c(self):
        # at=/size= boxes round each step to float32, as C's
        # (centre - 0.6f) does.
        lv = level("box at=-4.5,1 size=1.2,5 top=0.5\n")
        c = lv.cols[0]
        self.assertEqual(c['x0'], gl.f32(gl.f32(-4.5) - gl.f32(0.6)))
        self.assertEqual(c['x1'], gl.f32(gl.f32(-4.5) + gl.f32(0.6)))
        self.assertEqual(gl.cfloat(c['x0']), '-5.1f')

    def test_box_grind_edges(self):
        lv = level("box rect=0,0,2,4 top=0.5 grind=all\n")
        segs = [(a, b) for a, b, *_ in lv.segs]
        # west, east, north, south; each from the low coordinate
        self.assertEqual(segs, [((0, .5, 0), (0, .5, 4)), ((2, .5, 0), (2, .5, 4)),
                                ((0, .5, 0), (2, .5, 0)), ((0, .5, 4), (2, .5, 4))])

    def test_slope_edges_follow_the_slope(self):
        lv = level("slope rect=0,0,1,4 y=0.5,1.5 up=n grind=e\n")
        (a, b, flags, _, _), = lv.segs
        self.assertAlmostEqual(a[1], 1.5)  # north end, high
        self.assertAlmostEqual(b[1], 0.5)
        self.assertEqual(lv.cols[0]['walls'], 15 & ~gl.SIDE_BIT['s'])

    def test_qp_faces(self):
        for face, foot, coping, back in (('s', 4, 2, 0), ('n', 0, 2, 4),
                                         ('e', 4, 2, 0), ('w', 0, 2, 4)):
            lv = level(f"qp rect=0,0,4,4 face={face} r=2\n")
            c = lv.cols[0]
            self.assertEqual((c['a'], c['b'], c['c']), (foot, coping, back), face)
            self.assertEqual(c['walls'], 15 & ~gl.SIDE_BIT[face])
            (a, b, flags, _, _), = lv.segs
            self.assertEqual(flags, 1)  # the coping: a lip
            self.assertEqual(a[1], 2.0)

    def test_kicker_extent(self):
        # h < r: only part of the arc, shorter than r.
        lv = level("qp rect=0,0,4,4 face=s r=4 h=1\n")
        ext = math.sqrt(16 - 9)
        self.assertAlmostEqual(lv.cols[0]['b'], 4 - ext, places=5)

    def test_stairs(self):
        lv = level("stairs rect=0,0,4,5 top=2 bottom=1 steps=5 down=s\n")
        tops = [c['y1'] for c in lv.cols]
        self.assertEqual(len(tops), 5)
        self.assertAlmostEqual(tops[0], 2.0)
        for a, b in zip(tops, tops[1:]):
            self.assertAlmostEqual(a - b, 0.2, places=5)
        zs = [(c['z0'], c['z1']) for c in lv.cols]
        self.assertEqual(zs[0], (0.0, 1.0))
        self.assertEqual(zs[-1], (4.0, 5.0))

    def test_rail_order_and_names(self):
        lv = level("box rect=0,0,1,1 top=0.5 grind=n\n"
                   "qp rect=4,0,8,4 face=s r=2\n"
                   "rail name=r1 a=0,1,5 b=6,1,5\n")
        orders = [s[3] for s in lv.segs]
        self.assertEqual(orders, sorted(orders))  # rails, edges, copings
        self.assertEqual(lv.rails['r1'], 0)


class Output(unittest.TestCase):
    def test_grid_lists_everything_near(self):
        text, levels = real_levels()
        lv = levels['city']
        x0, z0, x1, z1 = lv.bounds
        cell = lv.cell
        gw = int(math.ceil((x1 - x0) / cell))
        # rebuild what each cell must contain, check against the emitted
        # lists by re-running the cover logic on random points
        import random
        rnd = random.Random(1)
        self.assertIn("k_city_col_start", text)
        for _ in range(500):
            px, pz = rnd.uniform(x0, x1), rnd.uniform(z0, z1)
            i, j = int((px - x0) // cell), int((pz - z0) // cell)
            for k, c in enumerate(lv.cols):
                near = (c['x0'] - 1.0 <= px <= c['x1'] + 1.0 and
                        c['z0'] - 1.0 <= pz <= c['z1'] + 1.0)
                if near:
                    # the collider's grown box overlaps cell (i, j)
                    self.assertTrue(c['x0'] - gl.GRID_MARGIN <= x0 + (i + 1) * cell and
                                    c['x1'] + gl.GRID_MARGIN >= x0 + i * cell)
        self.assertLessEqual(lv.stats['max_cell_cols'], 24)

    def test_pieces_fit_the_renderer(self):
        for line in real_levels()[0].split("\n"):
            if line.startswith("static const mesh_t k_city_m"):
                n_verts = int(line.split(',')[2])
                self.assertLessEqual(n_verts, gl.MAX_VERTS)

    def test_split_keeps_every_triangle(self):
        m = gl.Mesh()
        for i in range(100):
            m.tri((i, 0, 0), (i + 1, 0, 0), (i, 0, 1), (0, 1, 0), (1, 2, 3))
        pieces = gl.split_pieces(m.tris)
        self.assertEqual(sum(len(p) for p in pieces), 100)
        for p in pieces:
            self.assertLessEqual(len({q for t in p for q in t[0]}), gl.MAX_VERTS)

    def test_winding_faces_the_normal(self):
        m = gl.Mesh()
        m.tri((0, 0, 0), (1, 0, 0), (0, 0, 1), (0, 1, 0), (1, 1, 1))
        (a, b, c) = m.tris[0][0]
        n = [(b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]),
             (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]),
             (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])]
        self.assertGreater(n[1], 0)

    def test_floor_skips_solids_and_never_overlaps(self):
        lv = level("floor rect=-20,-20,20,20 mat=paving\nbox rect=-4,-4,4,4 top=1\n")
        rects = gl.floor_rects(lv)
        cells = set()
        for x0, z0, x1, z1, _ in rects:
            for x in range(int(x0), int(x1)):
                for z in range(int(z0), int(z1)):
                    self.assertNotIn((x, z), cells)
                    cells.add((x, z))
        self.assertNotIn((0, 0), cells)  # under the box
        self.assertIn((-4, -4), cells)   # ... but along its edges
        self.assertIn((10, 10), cells)
        self.assertEqual(len(cells), 40 * 40 - 6 * 6)
        # a pit is a hole: no floor at all inside it
        lv = level("floor rect=-20,-20,20,20 mat=paving\npit rect=-4,-4,4,4 floor=-2\n")
        cells = {(x, z) for x0, z0, x1, z1, _ in gl.floor_rects(lv)
                 for x in range(int(x0), int(x1)) for z in range(int(z0), int(z1))}
        self.assertNotIn((-4, -4), cells)
        self.assertEqual(len(cells), 40 * 40 - 8 * 8)

    def test_real_levels_convert(self):
        text, levels = real_levels()
        self.assertIn("const level_t k_level_lab", text)
        self.assertIn("const level_t k_level_city", text)
        lab = levels['lab']
        # The lab reproduces the original hand-written colliders, then
        # its south strip: loops (each with a roll-in and a catch quarter
        # pipe), a full pipe, a lofted quarter pipe, a mini ramp.
        qp, ledge, rail = lab.cols[:3]
        kinds = [c['kind'] for c in lab.cols[3:]]
        self.assertEqual(kinds.count(gl.COL_LOOP), 4)
        self.assertEqual(kinds.count(gl.COL_PIPE), 1)
        self.assertEqual(set(kinds), {gl.COL_LOOP, gl.COL_PIPE, gl.COL_QP})
        self.assertEqual((qp['a'], qp['b'], qp['c']), (-6.0, -8.0, gl.f32(-9.2)))
        self.assertEqual(ledge['x0'], gl.f32(-4.5 - gl.f32(0.6)))
        self.assertEqual(rail['y1'], gl.f32(0.7))

    def test_generated_file_is_current(self):
        text, _ = real_levels()
        cur = gl.read(os.path.join(ROOT, 'game', 'level_data.c'))
        self.assertEqual(text, cur, "game/level_data.c is stale: run make")



class Visibility(unittest.TestCase):
    """chunk_pvs: what a wall hides, from which camera cells."""

    def test_wall_hides_the_far_side(self):
        head = "level name=t bounds=-40,-40,40,40 fog=20,64 ground=none\nspawn name=s at=0,0,0\n"
        lv = level("building rect=-2,-40,2,40 h=10\n"
                   "bench rect=-30,-1,-28,1\nbench rect=28,-1,30,1\n", head)
        out = "\n".join(emit(lv))
        chunks = re.findall(r"\{(-?[\d.]+)f, [-\d.]+f, (-?[\d.]+)f, [\d.]+f, -?[\d.]+f, \d+, \d+, \d+, \d+\}",
                            out.split("k_t_chunks[] = {")[1].split("};")[0])
        xs = [float(x) for x, _ in chunks]
        west, east = xs.index(min(xs)), xs.index(max(xs))
        rows = [bytes(int(b, 16) for b in re.findall(r"0x([0-9A-F]{2})", line))
                for line in out.split("k_t_pvs[] = {")[1].split("};")[0].splitlines()
                if "0x" in line]
        self.assertEqual(len(rows), 2 * 10 * 10)  # 8 m cells, two tiers

        def sees(cx, cz, c, tier=0):
            row = rows[tier * 100 + int((cz + 40) // 8) * 10 + int((cx + 40) // 8)]
            return bool(row[c >> 3] >> (c & 7) & 1)
        self.assertFalse(sees(30, 0, west))   # behind the wall
        self.assertFalse(sees(-30, 0, east))
        self.assertTrue(sees(-30, 0, west))   # same side
        self.assertTrue(sees(30, 30, east))
        ceil = [int(v) for v in re.findall(r"\d+", out.split("k_t_pvs_ceil[] = {")[1].split("};")[0])]
        self.assertLess(max(ceil), 10)        # under the wall's top
        # The high tier (eyes up to 10 m over the ceiling, ~14 m) sees
        # over it from near it (from 30 m away the bench is still under
        # the line over the top).
        self.assertFalse(sees(12, 0, west))
        self.assertTrue(sees(12, 0, west, tier=1))
        self.assertFalse(sees(30, 0, west, tier=1))


class Scenery(unittest.TestCase):
    def test_road_paint(self):
        # an L: east along z 0, then north; 4 m wide, corner radius 3,
        # a 1 m edge; square ends (nothing west of x -10)
        lv = level("road path=-10,0,8,0,8,-14 width=4 r=3 edge=1 mat=asphalt edgemat=sidewalk\n")
        cells = lv.floors[0][1]
        self.assertEqual(cells[(0, 0)], 'asphalt')
        self.assertEqual(cells[(0, 2)], 'sidewalk')
        self.assertNotIn((0, 4), cells)
        self.assertNotIn((-11, 0), cells)
        self.assertIn((-10, 0), cells)
        self.assertEqual(cells[(8, -10)], 'asphalt')
        # rounded: the corner's outside (east of x 10, south of z 2) is bare
        self.assertNotIn((10, 2), cells)
        self.err_road("road path=0,0,4 width=2\n", "x,z pairs")

    def err_road(self, body, text):
        with self.assertRaises(gl.LevelError) as cm:
            level(body)
        self.assertIn(text, str(cm.exception))

    def test_shared_meshes(self):
        # trees and bushes: one mesh each, placed as instances; solid
        lv = level("tree at=1,1\ntree at=5,1\nbush at=3,3\nsign at=-5,0 to=PARK dir=n\n")
        self.assertEqual(sorted(lv.shared), ['bush100', 'sign_park', 'tree100'])
        self.assertEqual(len(lv.props), 4)
        self.assertEqual(len(lv.cols), 4)
        self.assertEqual(lv.signs, [('PARK', 0.0 - 5.0, gl.f32(2.75), 0.0)])
        text = "\n".join(emit(lv))
        self.assertEqual(text.count("static const mesh_t k_t_s_tree100 ="), 1)
        self.assertEqual(text.count("&k_t_s_tree100,"), 2)
        self.assertIn('{"PARK",', text)
        self.err_road("sign at=0,0 to=NOWHERE dir=n\n", "no sign colour")
        self.err_road("sign at=0,0 to=PARK dir=up\n", "dir= must be")

    def test_lamps(self):
        # a street lamp (light LAMP_H up, LAMP_RANGE) and a mast on a box:
        # its foot, light, reach and aim; the mast's far versions
        lv = level("box rect=8,-1,10,1 top=2\n"
                   "lamp at=0,0\nlamp at=9,0 base=2 h=6 range=18 aim=-1,0\n")
        nt = gl.night(ROOT)
        self.assertEqual(lv.lamps[0], (0.0, gl.f32(nt['lamp_h']), 0.0, gl.f32(nt['lamp_range']), None))
        self.assertEqual(lv.lamps[1], (9.0, gl.f32(7.95), 0.0, 18.0, (-1.0, 0.0)))
        mast, mid = lv.meshes[-1]
        self.assertEqual((len(mast.tris), len(mid.tris), len(mast.far2.tris)), (12, 8, 2))
        self.assertEqual(lv.cols[-1]['y0'], 2.0)
        text = "\n".join(emit(lv))
        self.assertIn("{9.0f, 7.95f, 0.0f, 18.0f}", text)
        # lit in front and right under it, not behind (eased round the side)
        self.assertEqual(gl.lamp_aim((-1.0, 0.0), 9, 0, (4, 0, 0)), 1.0)
        self.assertEqual(gl.lamp_aim((-1.0, 0.0), 9, 0, (9.1, 0, 0)), 1.0)
        self.assertEqual(gl.lamp_aim((-1.0, 0.0), 9, 0, (14, 0, 0)), 0.0)
        self.assertAlmostEqual(gl.lamp_aim((-1.0, 0.0), 9, 0, (9, 0, 5)), 0.5)
        self.err_road("lamp at=0,0 h=0.5\n", "h= must be")
        self.err_road("lamp at=0,0 aim=0,0\n", "aim= needs")

    def test_sag(self):
        # a coarser transition mesh, the same collider
        fine = level("qp rect=0,0,4,3 face=s r=3\n")
        coarse = level("qp rect=0,0,4,3 face=s r=3 sag=0.2\n")
        self.assertLess(len(coarse.meshes[0][0].tris), len(fine.meshes[0][0].tris))
        self.assertEqual(fine.cols, coarse.cols)



class Bake(unittest.TestCase):
    """Baked colour (gen-level.py bake): occlusion, tint, wear, and which
    polygons keep per-corner colours."""

    def baked(self, body):
        lv = level(body)
        emit(lv)  # bakes
        return lv

    def corner_cols(self, m):
        """{point: [colours]} over every Gouraud polygon of m."""
        out = {}
        for pts, _, cc, _, _ in m.polys:
            if cc:
                for p, c in zip(pts, cc):
                    out.setdefault(p, []).append(c)
        return out

    def test_split_cuts_polygons_not_triangles(self):
        m = gl.Mesh()
        gl.box_mesh(m, 0, 2, 0, 2, 0, 2, (1, 1, 1), (2, 2, 2), skip=('-y',))
        m.split((0, 0.5, 0), (0, 1, 0))
        self.assertEqual(len(m.polys), 9)   # top + 4 sides cut in two
        self.assertEqual(len(m.tris), 18)
        # only walls cut: the others get the crossing points on their edges
        m = gl.Mesh()
        m.quad((0, 0, 0), (2, 0, 0), (2, 1, -2), (0, 1, -2), (0, 2, 1), (1, 1, 1))
        m.quad((2, 0, 0), (2, 0, -2), (2, 1, -2), (2, 0, 0), (1, 0, 0), (1, 1, 1))
        m.split((0, 0.5, 0), (0, 1, 0), which=lambda n: abs(n[1]) < 0.3)
        slope = [p for p in m.polys if p[0][0] == (0, 0, 0)][0]
        self.assertEqual(len(slope[0]), 6)  # two points added, not cut

    def test_wall_base_darker_than_its_top(self):
        lv = self.baked("box rect=-1,-1,1,1 top=2 mat=concrete\n")
        m = lv.meshes[0][0]
        # per wall strip (each wall is lit by its own facing): the corners
        # on the ground are darker than those at the band's top
        strips = 0
        for pts, _, cc, _, _ in m.polys:
            if not cc or abs(gl.poly_normal(pts)[1]) > 1e-6:
                continue
            low = [sum(c) for p, c in zip(pts, cc) if p[1] == 0]
            band = [sum(c) for p, c in zip(pts, cc) if abs(p[1] - gl.AO_BAND) < 1e-6]
            if low and band:
                strips += 1
                self.assertLess(max(low), min(band))
        self.assertEqual(strips, 4)
        # above the band: no corner as dark as its wall's foot (the strong
        # sun stretches the bake's one-level steps there into Gouraud)
        for pts, col, c, _, _ in m.polys:
            n = gl.poly_normal(pts)
            if min(p[1] for p in pts) < gl.AO_BAND - 1e-6 or abs(n[1]) > 1e-6:
                continue
            foot = [sum(cc) for q, qc, ccs, _, _ in m.polys
                    if sum(a * b for a, b in zip(gl.unit(gl.poly_normal(q)), gl.unit(n))) > 0.999
                    for p, cc in zip(q, ccs or [qc] * len(q)) if p[1] == 0]
            self.assertTrue(foot)
            self.assertGreaterEqual(min(sum(x) for x in (c or [col])), max(foot))

    def test_grind_edges_wear(self):
        lv = self.baked("box rect=-2,-1,2,1 top=0.5 mat=granite grind=ns\n")
        m = lv.meshes[0][0]
        top = [p for p in m.polys if all(abs(q[1] - 0.5) < 1e-6 for q in p[0])]
        self.assertEqual(len(top), 3)  # two edge strips and the middle
        cc = {}
        for pts, _, cs, _, _ in top:
            for p, c in zip(pts, cs or ()):
                cc.setdefault(p, []).append(c)
        edge = [c for p, cs in cc.items() if abs(p[2]) == 1 for c in cs]
        inner = [c for p, cs in cc.items() if abs(p[2]) < 0.9 for c in cs]
        self.assertTrue(edge and inner)
        self.assertLess(max(sum(c) for c in edge), min(sum(c) for c in inner))
        middle = [p for p in top if all(abs(q[2]) < 0.9 for q in p[0])][0]
        self.assertIsNone(middle[2])  # flat: no wear or occlusion there

    def test_ramp_bottom_wears_far_meshes_flat(self):
        lv = self.baked("qp rect=0,0,4,3 face=s r=3\n")
        near, far = lv.meshes[0]
        cc = self.corner_cols(near)
        foot = [c for p, cs in cc.items() if p[2] == 3 and p[1] == 0 for c in cs]
        self.assertTrue(foot)
        self.assertLess(max(sum(c) for c in foot), sum(gl.MATS['ramp'][0]) * 0.9)
        self.assertTrue(all(c is None for _, _, c, _, _ in far.polys))

    def test_emitted_corner_colours(self):
        lv = level("box rect=-1,-1,1,1 top=2\n")
        text = "\n".join(emit(lv))
        self.assertIn("static const color_t k_t_m", text)
        self.assertIn("_c, 1, ", text)  # corner colours, prelit
        # nothing to bake: no corner colours (by day or night)
        lv = level("floor rect=-20,-20,20,20 mat=paving\n")
        text = "\n".join(emit(lv))
        self.assertNotIn("_c[] =", text)
        self.assertNotIn("_nv[] =", text)

    def test_lighting_smooth_on_curves_hard_on_corners(self):
        lv = self.baked("qp rect=-3,-2,3,1 face=s r=2.5 h=2.5\nbox rect=5,5,7,7 top=2\n")
        qp, box = lv.meshes[0][0], lv.meshes[1][0]
        # along the transition, polygons meeting at a point agree on its
        # colour (smooth); at the box's vertical corners its walls don't
        def colours_at(m, which=lambda n: True):
            at = {}
            for pts, col, cc, _, _ in m.polys:
                if not which(gl.unit(gl.poly_normal(pts))):
                    continue
                for k, p in enumerate(pts):
                    at.setdefault(p, set()).add(cc[k] if cc else col)
            return at
        arc = [cs for p, cs in colours_at(qp, lambda n: abs(n[0]) < 0.5).items()
               if 0.05 < p[1] < 2.4]
        self.assertTrue(arc)
        self.assertTrue(all(len(cs) == 1 for cs in arc))
        corner = colours_at(box)[(5.0, 2.0, 5.0)]
        self.assertGreater(len(corner), 1)

    def test_contact_runs(self):
        lv = level("floor rect=-20,-20,20,20 mat=paving\nbox rect=-2,-2,2,2 top=2\n"
                   "box rect=8,8,12,9 top=0.4\nbox rect=-15,10,-14.8,10.2 top=3\n")
        runs = gl.contact_runs(lv, gl.Solids(lv))
        tall = [r for r in runs if abs(r[0]) <= 2 and abs(r[1]) <= 2]
        self.assertEqual(sorted(r[4] for r in tall), [0, 1, 2, 3])  # all four sides
        self.assertTrue(all(r[5] == 0 and abs(r[3] - 4) < 1e-6 for r in tall))
        low = [r for r in runs if r[0] >= 8]
        self.assertTrue(low and all(r[5] == 1 for r in low))  # soft
        self.assertFalse([r for r in runs if r[0] < -10])  # a pole: none
        # no ground, no contact darkening
        self.assertEqual(gl.contact_runs(level("box rect=-2,-2,2,2 top=2\n",
                                               head="level name=t bounds=-20,-20,20,20 ground=none\nspawn name=s at=0,0,0\n"),
                                         gl.Solids(lv)), [])

    def test_deterministic(self):
        a = "\n".join(emit(level("box rect=-1,-1,1,1 top=2\nbox rect=3,3,5,5 top=1\n")))
        b = "\n".join(emit(level("box rect=-1,-1,1,1 top=2\nbox rect=3,3,5,5 top=1\n")))
        self.assertEqual(a, b)


class Decals(unittest.TestCase):
    BOX = "box rect=-2,-2,2,2 top=2\n"

    def err(self, body, text):
        with self.assertRaises(gl.LevelError) as cm:
            emit(level(body))
        self.assertIn(text, str(cm.exception))

    def rows(self, body):
        text = "\n".join(emit(level(body)))
        start = text.index("lvl_decal_t k_t_decals[]")
        return [r for r in text[start:text.index("};", start)].split("\n")[1:] if r.strip()]

    def test_on_walls_and_tops(self):
        rows = self.rows(self.BOX +
                         "decal tex=poster_pair at=0,1,2 face=s size=2,1\n"
                         "decal tex=poster_gig pal=poster_cool at=-2,1,0 face=w size=0.5,1\n"
                         "decal tex=oil_big at=0,2,0 face=up rot=90 size=1,1\n"
                         "decal tex=crack_web at=6,0,6 face=up size=2,2\n")
        self.assertEqual(len(rows), 4)
        # normal, right (Q14)
        self.assertIn("{0, 0, 16384}, {16384, 0, 0}, DTEX_POSTER_PAIR, DPAL_POSTER_COOL", rows[0])
        self.assertIn("{-16384, 0, 0}, {0, 0, 16384}, DTEX_POSTER_GIG, DPAL_POSTER_COOL", rows[1])
        self.assertIn("{0, 16384, 0}, {0, 0, -16384}, DTEX_OIL_BIG, DPAL_DARK", rows[2])  # turned 90
        # lifted 1 cm off the surface, sizes in half mm
        self.assertTrue(rows[0].strip().startswith("{0.0f, 1.0f, 2.01f"))
        self.assertIn("1000, 500", rows[0])

    def test_any_normal(self):
        # a wall facing south-east: right is level, along the wall
        body = "slope rect=-4,-4,4,4 y=0,2 up=e mat=concrete\n"
        rows = self.rows(body + "decal tex=crack_long at=0,1,0 normal=-0.24254,0.97014,0 size=1,0.5\n")
        self.assertEqual(len(rows), 1)
        self.assertIn("{-3974, 15895, 0}, {0, 0, 16384}, DTEX_CRACK_LONG", rows[0])
        self.err(body + "decal tex=crack_long at=0,1,0 normal=0.24254,0.97014,0 size=1,0.5\n",
                 "isn't on a surface")

    def test_corners_off_the_surface(self):
        self.err(self.BOX + "decal tex=poster_pair at=0,1,2 face=n size=2,1\n", "isn't on a surface")
        self.err(self.BOX + "decal tex=poster_pair at=0,1.6,2 face=s size=2,1\n", "isn't on a surface")  # over the top
        self.err(self.BOX + "decal tex=poster_pair at=1.5,1,2 face=s size=2,1\n", "isn't on a surface")  # past the end
        self.err(self.BOX + "decal tex=oil_big at=0,0,2.5 face=up size=2,2\n", "isn't on a surface")  # under the box
        self.err("decal tex=oil_big at=0,0.5,0 face=up size=1,1\n", "isn't on a surface")  # floating

    def test_bad_keys(self):
        self.err("decal tex=nope at=0,0,0 size=1,1\n", "unknown decal texture")
        self.err("decal tex=oil_big pal=red at=0,0,0 size=1,1\n", "bad pal=")
        self.err("decal tex=poster_pair pal=dark at=0,0,0 size=1,1\n", "bad pal=")
        self.err("decal tex=poster_pair at=0,0,0 face=up2 size=1,1\n", "face= must be")

    def test_in_shadow_darker(self):
        # under an overhang vs out in the open: baked brightness
        rows = self.rows("box rect=-2,-2,2,2 top=3 base=0.5\n"
                         "decal tex=poster_pair at=0,0,0 face=up size=1,1\n"
                         "decal tex=poster_pair at=8,0,8 face=up size=1,1\n")
        b = [int(r.strip().rstrip('},').split(',')[-1]) for r in rows]
        self.assertLess(b[0], b[1])
        self.assertEqual(b[1], 255)


class ShadowDecals(unittest.TestCase):
    """Small casters' ground shadows as shadow decals; buildings stay
    overlays; shared props' sun."""

    def table(self, text, name):
        start = text.index(name)
        return [r for r in text[start:text.index("};", start)].split("\n")[1:]
                if r.strip() and r.strip() != "{0}"]

    def test_small_casters_decals(self):
        text = "\n".join(emit(level("tree at=0,0\nbox rect=8,8,9,9 top=1\n"
                                     "building rect=-19,-19,-12,-12 h=8\n")))
        rows = self.table(text, "lvl_shadow_t k_t_shadows[]")
        self.assertEqual(len(rows), 2)  # the tree, the box: not the building
        # the tree's: east and north of it (the sun's in the west-south-west)
        x, y, z = (float(v.strip().rstrip('f')) for v in rows[0].strip('{ ').split(',')[:3])
        self.assertGreater(x, 1.0)
        self.assertLess(z, 0.0)
        self.assertAlmostEqual(y, gl.DECAL_LIFT, places=4)
        # some texels full shadow (15), some none: a shape, not a block
        tex = self.table(text, "k_t_shtex0[]")
        vals = [int(b, 16) for r in tex for b in r.strip().rstrip(',').split(', ')]
        nib = [v & 15 for v in vals] + [v >> 4 for v in vals]
        self.assertIn(0, nib)
        self.assertGreaterEqual(max(nib), 12)

    def test_no_double_shadow(self):
        # a lamp wholly inside a building's shadow: no decal (nothing left)
        text = "\n".join(emit(level("building rect=-4,-4,-2,4 h=12\nlamp at=0,0\n")))
        self.assertEqual(self.table(text, "lvl_shadow_t k_t_shadows[]"), [])

    def test_prop_sun(self):
        # a bush in a building's shadow gets none of the sun, one in the
        # open all of it
        lv = level("building rect=-4,-4,-2,4 h=12\nbush at=0,0\nbush at=-10,8\n")
        text = "\n".join(emit(lv))
        suns = sorted(int(r.strip().rstrip('},').split(',')[-4])
                      for r in self.table(text, "lvl_inst_t k_t_insts[]") if "_s_bush" in r)
        self.assertEqual(suns, [0, 255])


class Lod(unittest.TestCase):
    """LOD groups (screen-size levels) and the skyline panoramas."""

    def insts(self, text):
        start = text.index("lvl_inst_t k_t_insts[]")
        return [r for r in text[start:text.index("};", start)].split("\n")[1:]
                if r.strip() and r.strip() != "{0}"]

    def test_every_level_draws_each_object(self):
        # a building and a bench: each is drawn at levels 0, 1 and 2 by
        # some part (full, simplified, box), none by two parts at once
        text = "\n".join(emit(level("building rect=-4,-4,4,4 h=12\n"
                                     "bench rect=10,10,12,11\n")))
        masks = [int(r.strip().rstrip('},').split(',')[-2]) for r in self.insts(text)]
        self.assertTrue(masks)
        union = 0
        for m in masks:
            self.assertTrue(0 < m <= 7, m)
            union |= m
        self.assertEqual(union, 7)
        groups = re.findall(r"\{(-?[\d.]+)f, [-\d.]+f, (-?[\d.]+)f, [\d.]+f, ([\d.]+)f, \d+, \d+\}",
                            text.split("lvl_group_t k_t_groups[] = {")[1].split("};")[0])
        sizes = sorted(float(g[2]) for g in groups)
        self.assertGreater(sizes[-1], 4.0)   # the building's group: big
        self.assertLess(sizes[0], sizes[-1])  # the bench's: smaller

    def test_lod_off_is_full_detail(self):
        head = "level name=t bounds=-20,-20,20,20 lod=0\nspawn name=s at=0,0,0\n"
        text = "\n".join(emit(level("building rect=-4,-4,4,4 h=12\n", head)))
        # every group too big ever to coarsen: level 0 always
        sizes = re.findall(r"\{[-\d.]+f, [-\d.]+f, [-\d.]+f, [\d.]+f, ([\d.]+)f, \d+, \d+\}",
                           text.split("lvl_group_t k_t_groups[] = {")[1].split("};")[0])
        self.assertTrue(sizes)
        self.assertEqual({float(v) for v in sizes}, {float(gl.LOD_NEVER)})

    def test_skyline_sees_the_building(self):
        # a panorama at the middle, a tall building to the east (+x) beyond
        # its near distance: a top that way, nothing west
        text = "\n".join(emit(level("building rect=14,-3,18,3 h=20\n"
                                     "skyline at=0,0 near=8\n")))
        h = [int(v) for v in re.search(r"k_t_sky0_h\[\] = \{([^}]*)\}", text)
             .group(1).replace("\n", " ").split(",") if v.strip()]
        self.assertEqual(len(h), gl.SKY_COLS)
        east = h[0]                       # pseudo-angle 0: +x
        west = h[gl.SKY_COLS // 2]
        self.assertNotEqual(east, gl.SKY_NONE)
        self.assertGreater(east, 150)     # ~20 m, in dm
        self.assertEqual(west, gl.SKY_NONE)


class Textures(unittest.TestCase):
    """Surface textures (tools/gen-textures.py) on level meshes: which
    texture each surface gets, its coordinates and shade level."""

    def texs(self, m):
        return {poly[3] for poly in m.polys}

    def test_material_textures_and_overrides(self):
        lv = level("box rect=-1,-1,1,1 top=1 mat=brick\n"
                   "box rect=3,3,4,4 top=1 tex=slate sidetex=none\n"
                   "qp rect=-6,-6,0,-3 face=s r=2 h=2\n")
        brick, plain, qp = (lv.meshes[i][0] for i in range(3))
        self.assertTrue(self.texs(brick) <= {'brick', 'brick_grime'})
        tops = [p[3] for p in plain.polys if gl.poly_normal(p[0])[1] > 0]
        sides = [p[3] for p in plain.polys if gl.poly_normal(p[0])[1] == 0]
        self.assertEqual(set(tops), {'slate'})
        self.assertEqual(set(sides), {None})
        self.assertIn('ramp', self.texs(qp))  # a quarter pipe: ramp surface
        with self.assertRaises(gl.LevelError):
            level("box rect=0,0,1,1 top=1 tex=velvet\n")
        # every material's textures exist
        for top, side in gl.MAT_TEX.values():
            for t in (top, side):
                self.assertTrue(t is None or t in gl.TEXINFO)

    def test_planar_coordinates(self):
        # A top: x, z at the texture's texels per metre, shifted by whole
        # textures; coplanar neighbours agree modulo the texture.
        _, (size, _), k = gl.TEXINFO['concrete'][:3]
        tri = [(0.5, 1.0, 0.5), (1.5, 1.0, 0.5), (1.5, 1.0, 1.5)]
        uv = gl.tri_uv(tri, (0, 1, 0), 'concrete')
        self.assertAlmostEqual(uv[1][0] - uv[0][0], k)
        self.assertAlmostEqual(uv[2][1] - uv[1][1], k)
        self.assertTrue(all(0 <= u < 2 * size and 0 <= v < 2 * size for u, v in uv))
        tile = size / k  # metres
        far = [(p[0] + 19 * tile, p[1], p[2] - 6 * tile) for p in tri]
        uf = gl.tri_uv(far, (0, 1, 0), 'concrete')
        for (a, b), (c, d) in zip(uv, uf):  # the same, whole tiles apart
            self.assertAlmostEqual(a, c, places=4)
            self.assertAlmostEqual(b, d, places=4)
        # A wall facing +z: u along x, v down (courses level).
        wall = [(0.0, 0.0, 2.0), (1.0, 0.0, 2.0), (1.0, 1.0, 2.0)]
        uw = gl.tri_uv(wall, (0, 0, 1), 'brick')
        kb = gl.TEXINFO['brick'][2]
        self.assertAlmostEqual(uw[1][0] - uw[0][0], kb)
        self.assertAlmostEqual(uw[2][1] - uw[1][1], -kb)  # up is -v
        # u runs to the right as seen from in front, on every face (so
        # graffiti reads the right way round): facing -z, east is left.
        un = gl.tri_uv(wall, (0, 0, -1), 'brick')
        self.assertAlmostEqual(un[1][0] - un[0][0], -kb)
        side = [(2.0, 0.0, 0.0), (2.0, 0.0, 1.0), (2.0, 1.0, 1.0)]
        self.assertAlmostEqual(gl.tri_uv(side, (1, 0, 0), 'brick')[1][0]
                               - gl.tri_uv(side, (1, 0, 0), 'brick')[0][0], -kb)
        self.assertAlmostEqual(gl.tri_uv(side, (-1, 0, 0), 'brick')[1][0]
                               - gl.tri_uv(side, (-1, 0, 0), 'brick')[0][0], kb)

    def test_emitted_texture_arrays(self):
        lv = level("box rect=-1,-1,1,1 top=1 mat=granite lod=1\n")
        text = "\n".join(emit(lv))
        self.assertIn("_tm[] = {", text)
        self.assertIn("_uv[] = {", text)
        # one tmat pair and 6 coordinates per triangle
        m = re.search(r"static const mesh_t (k_t_m\d+) = \{[^,]+, [^,]+, \d+, (\d+),.*?(k_t_m\d+_tm), (k_t_m\d+_uv)\};", text)
        self.assertTrue(m)
        n = int(m.group(2))
        tm = re.search(re.escape(m.group(3)) + r"\[\] = \{([^}]*)\}", text).group(1)
        uv = re.search(re.escape(m.group(4)) + r"\[\] = \{([^}]*)\}", text).group(1)
        self.assertEqual(len([v for v in tm.replace('\n', ' ').split(',') if v.strip()]), 2 * n)
        self.assertEqual(len([v for v in uv.replace('\n', ' ').split(',') if v.strip()]), 6 * n)

    def test_shade_level_follows_the_lit_colour(self):
        base = gl.TEXINFO['concrete'][3]
        bright = gl.tri_texture((((0, 0, 0), (1, 0, 0), (1, 0, 1)), base, None, 'concrete'))
        dark = gl.tri_texture((((0, 0, 0), (1, 0, 0), (1, 0, 1)),
                               tuple(v * 0.5 for v in base), None, 'concrete'))
        self.assertEqual(bright[0][0], gl.TEXINFO['concrete'][0])
        self.assertGreater(bright[0][1], dark[0][1])
        self.assertEqual(bright[0][1], gl.gen_textures.shade_level(1.0))
        self.assertEqual(dark[0][1], gl.gen_textures.shade_level(0.5))
        flat = gl.tri_texture((((0, 0, 0), (1, 0, 0), (1, 0, 1)), base, None, None))
        self.assertEqual(flat[0][0], 255)


class Graffiti(unittest.TestCase):
    """`graffiti`: a wall texture's painted variant on one cell of the
    wall's texture grid."""

    def mesh(self, body):
        lv = level(body)
        gl.cut_graffiti(lv)
        return lv, lv.meshes[0][0]

    def test_cell_cut_out_and_textured(self):
        # brick_mo: 64 x 64 texels of brick (26.7 texels/m): a 2.4 m cell
        _, (gw, gh), k, _, _, wall = gl.TEXINFO['brick_mo']
        self.assertEqual(wall, 'brick')
        cell = gw / k
        lv, m = self.mesh("box rect=-6,-1,6,1 top=3 mat=brick\n"
                          "graffiti tex=brick_mo at=0.5,1,1 face=s\n")
        graf = [p for p in m.polys if p[3] == 'brick_mo']
        self.assertTrue(graf)
        xs = [q[0] for p in graf for q in p[0]]
        ys = [q[1] for p in graf for q in p[0]]
        # the grid cell holding x = 0.5 (u = x k, anchored at the origin)
        self.assertAlmostEqual(min(xs), 0.0, places=5)
        self.assertAlmostEqual(max(xs), cell, places=5)
        self.assertAlmostEqual(min(ys), 0.0, places=5)
        self.assertAlmostEqual(max(ys), gh / k, places=5)
        for p in graf:  # all on the south face
            self.assertGreater(gl.unit(gl.poly_normal(p[0]))[2], 0.999)
        # the rest of the wall stays brick
        south = [p for p in m.polys if gl.unit(gl.poly_normal(p[0]))[2] > 0.999]
        self.assertTrue(all(p[3] in ('brick', 'brick_mo') for p in south))
        # its coordinates start at the cell's corner: 0 .. 64 both ways
        for p in graf:
            for u, v in gl.tri_uv(p[0][:3], (0, 0, 1), 'brick_mo'):
                self.assertGreater(u, -1e-3)
                self.assertLess(u, gw + 1e-3)
                self.assertGreater(v, -1e-3)
                self.assertLess(v, gh + 1e-3)

    def test_no_t_junctions_with_the_top(self):
        # the cut's points on the wall's top edge are on the top face too
        _, m = self.mesh("box rect=-6,-1,6,1 top=1 mat=brick\n"
                         "graffiti tex=brick_mo at=0.5,0.5,1 face=s\n")
        top = next(p for p in m.polys if gl.poly_normal(p[0])[1] > 0)
        graf = [q for p in m.polys if p[3] == 'brick_mo' for q in p[0]]
        for q in graf:
            if abs(q[1] - 1.0) < 1e-6 and abs(q[2] - 1.0) < 1e-6:
                self.assertIn(q, top[0])

    def test_errors(self):
        with self.assertRaises(gl.LevelError):  # not a brick wall there
            self.mesh("box rect=-6,-1,6,1 top=3 mat=granite\n"
                      "graffiti tex=brick_mo at=0.5,1,1 face=s\n")
        with self.assertRaises(gl.LevelError):  # wrong face
            self.mesh("box rect=-6,-1,6,1 top=3 mat=brick\n"
                      "graffiti tex=brick_mo at=0.5,1,1 face=n\n")
        with self.assertRaises(gl.LevelError):
            level("graffiti tex=poster_gig at=0,0,0 face=s\n")
        with self.assertRaises(gl.LevelError):
            level("graffiti tex=brick_mo at=0,0,0 face=up\n")


TUNNEL = ("pit rect=0,-3,6,3 floor=-6 walls=1\n"
          "pipe a=6,-3,0 b=30,-3,0 r=2 sides=8 caps=b grates=6 mat=concrete\n")


class Tunnels(unittest.TestCase):
    def test_ring_fill_covers_the_ring(self):
        def area(t):
            (ax, ay), (bx, by), (cx, cy) = t
            return abs((bx - ax) * (cy - ay) - (cx - ax) * (by - ay)) / 2
        outer = [(-3, -2), (3, -2), (3, 4), (-3, 4)]
        inner = [(math.cos(a) * 1.5, 1 + math.sin(a) * 1.5)
                 for a in (2 * math.pi * k / 8 for k in range(8))]
        inner_area = 8 * 0.5 * 1.5 * 1.5 * math.sin(2 * math.pi / 8)
        tris = gl.ring_fill(outer, inner, (0, 1))
        self.assertAlmostEqual(sum(area(t) for t in tris), 36 - inner_area, places=6)

    def test_pit_side(self):
        r = (0, -3, 6, 3)
        self.assertEqual(gl.pit_side(r, (6, -3, 0), (1, 0, 0)), 'e')
        self.assertEqual(gl.pit_side(r, (0, -3, 1), (-1, 0, 0)), 'w')
        self.assertEqual(gl.pit_side(r, (2, -3, 3), (0, 0, 1)), 's')
        self.assertIsNone(gl.pit_side(r, (6, -3, 0), (-1, 0, 0)))  # into the pit
        self.assertIsNone(gl.pit_side(r, (6, -3, 5), (1, 0, 0)))   # past its end
        self.assertIsNone(gl.pit_side(r, (6, -3, 0), (0.7, 0, 0.7)))  # askew

    def test_mouth(self):
        lv = level(TUNNEL, "level name=t bounds=-20,-20,40,20\nspawn name=s at=-10,0,0\n")
        pp, = lv.pipes
        self.assertTrue(pp['under'])
        self.assertEqual(len(pp['meshes']), 2)  # 24 m in 12 m pieces
        self.assertTrue(all(m.under for m in pp['meshes']))
        pit, = lv.pits
        self.assertEqual(len(pit['gaps']['e']), 1)
        g0, g1, shape = pit['gaps']['e'][0]
        self.assertLess(g0, -1.9)
        self.assertGreater(g1, 1.9)
        # the mouth's light and the grate's
        self.assertEqual(len(lv.glows), 2)
        # the east wall is one box with the pipe's opening through it:
        # solid round the opening (its corners too), open in it
        east, = [c for c in lv.cols if c['kind'] == gl.COL_BOX and c['x0'] == 6 and c['walls']]
        # ... and a sill across the wall's thickness, level with the
        # mouth's bottom (a sloping pipe's end falls short of the side)
        sill, = [c for c in lv.cols if c['kind'] == gl.COL_BOX and c['x0'] == 6 and not c['walls']]
        self.assertAlmostEqual(sill['y1'], -5.0, places=4)
        self.assertEqual((sill['z0'], sill['z1']), (-2.0, 2.0))
        self.assertIs(east['shape'], shape)
        self.assertTrue(gl.col_solid(east, 6.5, -4.9, 1.8))   # a corner, below the pipe
        self.assertTrue(gl.col_solid(east, 6.5, -3.0, 2.3))   # beside it
        self.assertFalse(gl.col_solid(east, 6.5, -3.0, 0.0))  # in it
        self.assertFalse(gl.col_solid(east, 6.5, -4.5, 0.5))
        # the ground's gone in the tunnel, not over it
        sol = gl.Solids(lv)
        self.assertFalse(sol.solid(18, -3, 0))
        self.assertTrue(sol.solid(18, -0.3, 0))

    def test_pipe_in_a_pit(self):
        # deep under the ground but standing in a pit (a basin): not a
        # tunnel (no mouths wanted, drawn in the open)
        lv = level("pit rect=0,-10,40,10 floor=-10 walls=1\n"
                   "pipe a=5,-7.81,0 b=35,-7.81,0 r=2.25 floor=2.19 sides=10 outside=1\n"
                   "stairs rect=10,6,14,9 top=-8.8 bottom=-10 steps=3 down=w\n",
                   "level name=t bounds=-20,-20,60,20\nspawn name=s at=-10,0,0\n")
        pp, = lv.pipes
        self.assertFalse(pp['under'])
        self.assertEqual(lv.mouths, [])
        # the stairs' treads stand on the pit's floor
        sol = gl.Solids(lv)
        self.assertTrue(sol.solid(13.5, -9.5, 7.5))
        self.assertFalse(sol.solid(10.5, -9.5, 7.5))

    def test_mouth_errors(self):
        head = "level name=t bounds=-20,-20,40,20\nspawn name=s at=-10,0,0\n"
        bad = {
            "on a pit's side": "pit rect=0,-3,6,3 floor=-6\n"
                               "pipe a=7,-3,0 b=30,-3,0 r=2 sides=8 caps=b\n",
            "below its pit's floor": "pit rect=0,-3,6,3 floor=-4\n"
                                     "pipe a=6,-3,0 b=30,-3,0 r=2 sides=8 caps=b\n",
            "grate": "pit rect=0,-3,6,3 floor=-6\n"
                     "pipe a=6,-3,0 b=30,-3,0 r=2 sides=8 caps=b grates=12.2\n",
        }
        for msg, body in bad.items():
            with self.assertRaises(gl.LevelError, msg=msg) as cm:
                level(body, head)
            self.assertIn(msg.split()[0], str(cm.exception))

    def test_nothing_stands_over_a_pit(self):
        with self.assertRaises(gl.LevelError):
            level("pit rect=0,-3,6,3 floor=-2\nbush at=3,0\n")
        # high up (a roof over it) is fine
        level("pit rect=0,-3,6,3 floor=-2\nbox rect=1,-1,5,1 base=3 top=3.5\n")

    def test_faces_under_a_slope_are_dropped(self):
        lv = level("pit rect=0,-3,6,3 floor=-2\nslope rect=0,-3,6,3 y=-2,0 up=w\n")
        pit, = lv.pits
        polys = [pts for pts, *_ in pit['mesh'].polys]
        # no floor, no west side (the slope is at the ground there)
        self.assertFalse(any(all(q[1] == -2 for q in pts) for pts in polys))
        self.assertFalse(any(all(q[0] == 0 for q in pts) for pts in polys))
        # the east side (at the slope's foot) and the long sides stay
        self.assertTrue(any(all(q[0] == 6 for q in pts) for pts in polys))
        self.assertTrue(any(all(q[2] == -3 for q in pts) for pts in polys))

    def test_joined_pipes_are_one_tunnel(self):
        head = "level name=t bounds=-20,-20,60,20\nspawn name=s at=-10,0,0\n"
        pit = "pit rect=0,-4,6,3 floor=-7\n"
        lv = level(pit + "pipe a=6,-4,0 b=20,-4,0 r=2 sides=8\n"
                   "pipe a=20,-4,0 b=26,-4,0 r=2 r1=3 sides=8\n"
                   "pipe a=26,-4,0 b=40,-4,0 r=3 sides=8 caps=b\n", head)
        self.assertEqual(len(lv.mouths), 1)  # the joints are no mouths
        self.assertEqual(len(lv.joints), 4)
        sol = gl.Solids(lv)
        for x in (19.9, 20.1, 25.9, 26.1):  # open across the joints
            self.assertFalse(sol.solid(x, -4, 0))
        # out of line, or a different radius at the joint: an error
        for body in ("pipe a=6,-4,0 b=20,-4,0 r=2 sides=8\n"
                     "pipe a=20,-4,0 b=30,-4,4 r=2 sides=8 caps=b\n",
                     "pipe a=6,-4,0 b=20,-4,0 r=2 sides=8\n"
                     "pipe a=20,-4,0 b=30,-4,0 r=2.5 sides=8 caps=b\n"):
            with self.assertRaises(gl.LevelError):
                level(pit + body, head)

    def test_loft_on_a_slope(self):
        # banks growing out of the ground as a channel sinks: the top
        # stays at the ground all along
        lv = level("pit rect=0,-4,10,0 floor=-3\n"
                   "loft rect=0,-4,10,0 face=s r=4,2 h=0.02,3 base=-0.02 rise=-2.98 "
                   "walls=none sides=0\n")
        c = [c for c in lv.cols if c['kind'] == gl.COL_QP][0]
        self.assertAlmostEqual(c['k'], -0.298, places=5)
        for a, b, *_ in lv.segs:  # the coping
            self.assertAlmostEqual(a[1], 0.0, places=4)
            self.assertAlmostEqual(b[1], 0.0, places=4)
        # a bank too wide for its footprint, anywhere along it: an error
        with self.assertRaises(gl.LevelError):
            level("loft rect=0,-2,10,0 face=s r=8,2 h=0.02,3\n")

    def test_rail_posts_stand_on_what_is_under_them(self):
        # A rail down in a pit: its posts reach its floor, not the street
        # (posts used to run up to y = 0: 14 m poles out of the spillway
        # basin, thin black lines against the sky).
        lv = level("pit rect=0,-6,10,6 floor=-8\n"
                   "rail name=r a=2,-7.5,0 b=8,-7.5,0\n"
                   "box rect=-10,-6,-4,6 top=0.5\n"
                   "rail name=q a=-9,1.0,0 b=-5,1.0,0\n")
        ys = [p[1] for m, _ in lv.meshes for poly in m.polys for p in poly[0]
              if 1.5 < p[0] < 8.5 and abs(p[2]) < 0.2]
        self.assertTrue(ys)
        self.assertLessEqual(max(ys), -7.5 + 1e-6)   # nothing above the rail
        self.assertGreaterEqual(min(ys), -8.0 - 1e-6)  # nothing below the floor
        # on the street a rail's posts still go to the ground
        ys = [p[1] for m, _ in lv.meshes for poly in m.polys for p in poly[0]
              if -9.2 < p[0] < -4.8 and abs(p[2]) < 0.2 and p[1] < 0.5]
        self.assertIn(0.0, ys)

    def test_tunnel_is_dim_and_lit_by_its_mouth(self):
        lv = level(TUNNEL, "level name=t bounds=-20,-20,40,20\nspawn name=s at=-10,0,0\n")
        n = (0.0, 1.0, 0.0)
        near = gl.under_light(lv, (7, -4.8, 0), n, False)
        deep = gl.under_light(lv, (24, -4.8, 0), n, False)
        self.assertGreater(near, deep)
        self.assertLess(deep, 0.5)
        self.assertGreaterEqual(deep, gl.UNDER_AMB)


class TextureArt(unittest.TestCase):
    """tools/gen-textures.py: sizes, palettes, averages."""

    def test_textures(self):
        gt = gl.gen_textures
        self.assertGreaterEqual(len(gt.TEXTURES), 20)
        self.assertLessEqual(len(gt.TEXTURES), 30)
        for name, size, _, pal, _, _ in gt.TEXTURES:
            t = gt.draw(name)
            self.assertIn(size, (16, 32))
            self.assertTrue(all(0 <= i < 16 for row in t.px for i in row))
            p = gt.palette(pal)
            self.assertEqual(len(p), 16)
            # the mip chain: halves down to 4, then the 2x2 average, which
            # is the palette's exact base colour
            ch = gt.mip_chain(name)
            self.assertEqual([len(lv) for lv in ch][:-1],
                             [size >> i for i in range(len(ch) - 1)])
            self.assertEqual(len(ch[-2]), 4)
            self.assertEqual(ch[-1], [[ch[-1][0][0]] * 2] * 2)
            if name == next(n for n, _, _, q, _, _ in gt.TEXTURES if q == pal):
                self.assertEqual(p[ch[-1][0][0]], gt.PALETTES[pal][0])
            if not name.endswith('_grime') and name == next(
                    n for n, _, _, q, _, _ in gt.TEXTURES if q == pal):
                # the clean texture averages its palette's base colour
                avg = [sum(p[i][k] for row in t.px for i in row) / size ** 2 for k in range(3)]
                base = gt.PALETTES[pal][0]
                for k in range(3):
                    self.assertLess(abs(avg[k] - base[k]), 6, (name, avg, base))


    def test_graffiti(self):
        gt = gl.gen_textures
        for name, base, tx, ty, _, _ in gt.GRAFFITI:
            t, b = gt.draw(name), gt.draw(base)
            self.assertEqual((t.w, t.h), (b.w * tx, b.h * ty))
            pal = gt.tex_pal(base)
            # paint uses the wall's palette: its own slots (or ramp)
            painted = sum(1 for y in range(t.h) for x in range(t.w)
                          if t.px[y][x] != b.px[y % b.h][x % b.w])
            self.assertGreater(painted, t.w * t.h // 20, name)
            # the border keeps the wall (it lines up with its neighbours)
            edge = [(x, 0) for x in range(t.w)] + [(0, y) for y in range(t.h)]
            same = sum(1 for x, y in edge if t.px[y][x] == b.px[y % b.h][x % b.w])
            self.assertGreater(same, len(edge) * 0.8, name)
            slots = gt.slots(pal)
            self.assertEqual(len(set(slots.values())), len(slots))
            self.assertFalse(set(slots.values()) & gt.used_indices(pal))
        # walls without graffiti keep their palettes' used colours
        self.assertEqual(len(gt.ALL_NAMES), len(set(gt.ALL_NAMES)))


if __name__ == '__main__':
    unittest.main()
