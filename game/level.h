/* Level data: everything tools/gen-level.py generates from levels/ (.lvl files)
 * into game/level_data.c (static const, so it lives in flash).
 *
 * A level is colliders (the exact shapes the physics rides on, park.c),
 * grind segments, a coarse grid that lists which colliders and segments
 * are near each cell (so queries only look at what's close), render
 * chunks of mesh instances (culled as a whole), and game data: spawns,
 * areas, gaps, challenges, lifts, draw-distance zones and the fly path
 * the frame-time benchmark follows; decals (posters, graffiti, stains).
 *
 * Coordinates: metres, +y up, x east, z south (north = -z). */
#ifndef GAME_LEVEL_H
#define GAME_LEVEL_H

#include <stdbool.h>
#include <stdint.h>

#include "render/mesh.h"

/* Directions: which way a surface faces or rises. */
enum { DIR_N, DIR_E, DIR_S, DIR_W }; /* -z, +x, +z, -x */

typedef enum {
  /* Flat top at y1 over the footprint, solid from y0 up. Walls on all
   * sides that are in `walls`. */
  COL_BOX,
  /* Planar top rising from y0 (at the low side) to y1 (at the side
   * `dir` points to); solid underneath, down to the ground. */
  COL_SLOPE,
  /* Quarter pipe: a circular transition of radius r whose riding surface
   * faces `dir`. Foot at the footprint's edge on that side (y = y0),
   * rising to the coping at height h above y0 (h < r: part of the arc, a
   * kicker; h = r: vertical at the top; h > r: plus h - r of vert), then a
   * flat deck back to the footprint's far edge. a = foot, b = coping,
   * c = back, as world coordinates along the facing axis. */
  COL_QP,
  /* Bowl corner: the same transition swept round a vertical axis at
   * (a, b): flat up to radius c from the axis (the foot), rising outward
   * to height h above y0 at radius c + (horizontal extent). `dir` is a
   * quadrant mask (1 NE, 2 SE, 4 SW, 8 NW; 15 = all round). */
  COL_CORNER,
  /* Pipe: the inside of a straight tube along any axis, round (or a
   * cone: the radius changing along it), ridden all the way round
   * (lvl_shape_t: axis, radii, an optional flat floor, capped ends).
   * x0..z1: its footprint (with its shell), y0, y1: its height range. */
  COL_PIPE,
  /* Loop: the inside of a horizontal cylinder (lvl_shape_t), ridden once
   * round in a band that shifts sideways as it goes (from the entry lane
   * to the exit lane, `offset` over the turn), so the way in and the way
   * out don't overlap. */
  COL_LOOP,
  /* Sweep: a cross-section carried along a path in plan (lvl_sweep_t):
   * a channel (a floor, curved sides, a berm, then a hill or a
   * retaining wall up to the ground), a tube (a tunnel that bends, its
   * grade and radius changing along it) or a strip (a ramp or block at
   * any angle: a flat top, solid under it, walls round it). One
   * collider covers pieces i0 .. i1 - 1 of its sweep's path; x0..z1,
   * y0, y1: their footprint. */
  COL_SWEEP,
} col_kind_t;

/* A sweep's path in plan: straight pieces and arcs, joined smoothly. */
typedef struct {
  float x, z;   /* its start */
  float hx, hz; /* unit heading at its start (x, z) */
  float len;    /* length along the path */
  float k;      /* curvature: turn per metre, + to the left (0: straight) */
  float s0;     /* distance along the whole path at its start */
} lvl_piece_t;

/* The cross-section at distance s along a sweep; between two stations
 * the height is cubic (Hermite, from y and its slope g: smooth), the rest
 * linear. Two stations at the same s: a step (a ledge across a channel's
 * floor). Per side ([0] left of the heading, [1] right):
 *   channel: w floor half-width, r transition radius, h wall height
 *            above the floor (h > r: vert above the arc), berm (flat at
 *            the coping's height), run: a hill rising from the berm's
 *            edge to the ground (y = 0) over this much; 0: a vertical
 *            retaining wall there instead
 *   tube:    r[0] the radius (y: its axis)
 *   strip:   w[0] the half-width (y: its top), h[0] its base (solid down
 *            to there) */
typedef struct {
  float s, y, g;
  float w[2], r[2], h[2], berm[2], run[2];
} lvl_station_t;

enum { SWEEP_CHANNEL, SWEEP_TUBE, SWEEP_STRIP };
/* lvl_sweep_t.flags */
enum {
  SWEEP_WALL0 = 1, /* strip: a wall at its start (s = 0) */
  SWEEP_WALL1 = 2, /* ... at its end */
  SWEEP_UNDER = 4, /* tube: a tunnel (under the ground: no ground inside) */
};
typedef struct {
  uint8_t kind;  /* SWEEP_* */
  uint8_t flags;
  uint16_t n_pieces, n_stations;
  const lvl_piece_t *pieces;
  const lvl_station_t *st;
} lvl_sweep_t;

/* lvl_shape_t.flags */
enum {
  SHAPE_CAP0 = 1, /* pipe: closed at its start (t = 0) */
  SHAPE_CAP1 = 2, /* ... at its end (t = len) */
  SHAPE_FWD_NEG = 4, /* loop: forward is up x axis (else axis x up) */
};

/* The extra shape of a pipe, a loop or a lofted quarter pipe. */
typedef struct {
  float ox, oy, oz; /* pipe: axis start; loop: the axis's point at the
                       entry lane */
  float dx, dy, dz; /* unit axis (a loop's is horizontal, pointing from
                       the entry lane to the exit lane) */
  float wx, wy, wz; /* pipe: unit "down" square to the axis (toward the
                       floor) */
  float len;        /* pipe: axis length */
  float r0, r1;     /* pipe: radius at the start and the end; loop: r0 */
  float floor;      /* pipe: a flat floor this far below the axis (along
                       w), the wall under it cut away; 0: none */
  float width, offset; /* loop: band width, sideways shift over the turn */
  float dr, dh;     /* lofted quarter pipe: radius and height change per
                       metre along it (from its x0 or z0 end) */
  uint8_t flags;    /* SHAPE_* */
} lvl_shape_t;

typedef struct {
  uint8_t kind;  /* col_kind_t */
  uint8_t dir;   /* DIR_* (slope: rises toward; qp: faces); corner: mask */
  uint8_t walls; /* sides that block: bit DIR_* (1 << DIR_N, ...) */
  uint8_t flags;
  float x0, z0, x1, z1; /* footprint */
  float y0, y1;         /* base, top (qp/corner: top = y0 + h) */
  float r, h;           /* qp/corner: transition radius, height */
  float a, b, c;        /* qp: foot, coping, back; corner: axis x, z, foot
                           radius */
  float k;              /* qp: rise per metre along it (from its x0 or z0
                           end): a quarter pipe on a slope; else 0 */
  const lvl_shape_t *shape; /* pipe, loop: its shape; qp: lofted (its
                               radius and height change along it), or
                               NULL */
  const lvl_sweep_t *sweep; /* sweep: its path and stations */
  uint16_t i0, i1;          /* sweep: the pieces this collider covers */
} lvl_col_t;

/* Grind segment from a to b. */
enum {
  SEG_LIP = 1, /* a quarter pipe's coping: for lip tricks (not locked
                  onto yet) */
};
typedef struct {
  float ax, ay, az, bx, by, bz;
  uint8_t flags;
} lvl_seg_t;

/* A mesh drawn at a position, turned a whole number of quarter turns. */
typedef struct {
  const mesh_t *mesh;
  float x, y, z;
  uint8_t yaw; /* quarter turns to the left (about +y) */
  uint8_t sun; /* a shared prop (lit at run time): the share of the sun
                  reaching it, /255 (the level's shadows on it) */
  uint8_t lamp; /* a shared prop: the street lamps' light on it at night,
                   /255 (NIGHT) */
  uint8_t lods; /* the LOD levels it's drawn at: bit k for level k (0 full,
                   1 simplified, 2 a box or silhouette) */
  const mesh_night_t *night; /* a prelit mesh's night colours, or NULL */
} lvl_inst_t;

/* A LOD group: one render chunk's objects of one size class
 * (tools/gen-level.py LOD_CLASS), drawn at the level that how big `size`
 * looks from the eye picks (game.c draw_level: LOD_PX_*, cross-fading
 * between levels; culled below the last). Its instances say which levels
 * they're in (lvl_inst_t.lods). */
typedef struct {
  float cx, cy, cz, radius; /* bounding sphere of everything it draws */
  float size;               /* its objects' radius (m) */
  uint16_t first, n;        /* instances */
} lvl_group_t;

/* A render chunk: its LOD groups, culled as a whole by a bounding sphere.
 * Its shadow overlays (mesh.h MESH_SHADE: the sun's shadows on the ground
 * and on big surfaces, tools/gen-level.py) are drawn after the whole
 * level, over what's there. */
typedef struct {
  float cx, cy, cz, radius;
  float top; /* a tunnel's: the highest point of what it draws; 0 else */
  uint16_t group_first, n_groups;
  uint16_t shade_first, shade_n;
} lvl_chunk_t;

/* A light underground: at (x, y, z), `day` (`night`) of full daylight,
 * falling off as 1 / (1 + (d / range)^2). */
typedef struct {
  float x, y, z, day, night, range;
} lvl_glow_t;

/* A skyline (tools/gen-level.py skyline_bake): the distant scene round a
 * spot (x, z; eye y up), drawn behind everything (game/skyline.c). Per
 * column (SKY_COLS round it, by game/skyline.c sky_angle): the near
 * layer, the level's own geometry far from the spot: its top's height
 * (dm; SKY_NONE: nothing, the far ground) and distance (SKY_D m), its
 * colour by day and by night; the far layer, hills beyond the bounds:
 * top (dm) and distance (SKY_D2 m). */
#define SKY_COLS 512
#define SKY_NONE (-32768)
#define SKY_D 2.0f
#define SKY_D2 8.0f
typedef struct {
  float x, y, z;
  const int16_t *h;
  const uint8_t *d;
  const color_t *day, *night;
  const int16_t *h2;
  const uint8_t *d2;
} lvl_skyline_t;

typedef struct {
  const char *name;
  float x, y, z, yaw; /* yaw: 0 = facing -z, + turns left */
} lvl_spawn_t;

/* An area of the world (for the challenge list and teleports). */
typedef struct {
  const char *name;
  uint8_t spawn;
} lvl_area_t;

/* Take off inside `from` and land inside `to` in one air: a gap. */
typedef struct {
  const char *name;
  float fx0, fz0, fx1, fz1;
  float tx0, tz0, tx1, tz1;
  uint8_t hidden; /* only a zone for challenges: no "GAP!" popup */
} lvl_gap_t;

typedef enum {
  CH_SCORE, /* reach `target` points (from the start) */
  CH_TRICK, /* land `trick` (a TRICK_*, or CH_ANY_*) in an air that
               clears gap `gap` */
  CH_GRIND, /* grind segment `seg` from end to end */
  CH_COMBO, /* land one combo worth `target` points */
  CH_GAP,   /* clear gap `gap` */
  CH_REACH, /* get to gap `gap`'s landing area (riding or not) */
  CH_CARVE, /* ride a pipe or loop upside down in gap `gap`'s landing
               area */
} ch_kind_t;

/* Special trick values for CH_TRICK. */
#define CH_ANY_GRAB 0xFE
#define CH_ANY_FLIP 0xFD

typedef struct {
  const char *name;
  const char *intro; /* lines separated by '|' */
  uint8_t kind;      /* ch_kind_t */
  uint8_t area;
  uint8_t spawn;     /* where it starts */
  uint8_t trick;
  int16_t gap, seg;
  uint32_t target;
  uint16_t time_s;   /* time limit */
  uint8_t clean;     /* failed by any bail */
  float mx, my, mz;  /* its marker in the world */
} lvl_challenge_t;

/* Draw distance by area: fog from fog0 to fog1 (m, view depth) while the
 * camera is inside (and below `below`), blended over `blend` m outside
 * the rectangle (and above `below`). */
typedef struct {
  float x0, z0, x1, z1;
  float fog0, fog1, blend;
  float below; /* only for the eye below this (m; blended over `blend` m)
                * and in a hole; ZONE_ANY_Y: any eye */
} lvl_zone_t;
#define ZONE_ANY_Y 10000.0f /* tools/gen-level.py ZONE_ANY_Y */

/* A lift: stop on its pad and it carries you to its top spawn; a
 * teleport (`teleport`) puts you there after a moment's warp instead. */
typedef struct {
  float x0, z0, x1, z1;
  uint8_t spawn;
  uint8_t teleport;
} lvl_lift_t;

/* A hole in the ground (y = 0): no ground inside it. Something else must
 * cover it (a pit's floor, a bowl's deck and transitions). */
typedef struct {
  float x0, z0, x1, z1;
} lvl_hole_t;

/* Fly path point for the benchmark: eye and look-at target. */
typedef struct {
  float ex, ey, ez, tx, ty, tz;
} lvl_fly_t;

/* A signpost's label: drawn over the board when you're near. */
typedef struct {
  const char *text;
  float x, y, z;
} lvl_sign_t;

/* A decal (render/raster.h r_draw_decal) on a surface: its centre (just
 * off the surface), bounding radius, half width and height (mm), the
 * surface's normal and the texture's right (Q14, 1 = 16384; turned by
 * the decal's rotation; its down is right x normal); texture and palette
 * (game/decals.h), and its brightness (/255) baked from the occlusion. */
typedef struct {
  float x, y, z, radius;
  int16_t hw, hh;
  int16_t n[3], u[3];
  uint8_t tex, pal, bright;
} lvl_decal_t;

/* Contact darkening along a wall's base (baked AO on the ground, drawn as
 * darken decals: game.c draw_contacts): a run on the surface at height y
 * in front of a wall facing `dir`, from (x, z) along +x (walls facing n or
 * s) or +z (e, w), len long, out from the wall by its width. All in cm
 * (len in dm). flags: DIR_* | CONTACT_SOFT (a low wall: narrower and
 * lighter). */
#define CONTACT_SOFT 4
typedef struct {
  int16_t x, z, y;
  uint8_t len, flags;
} lvl_contact_t;

/* A light shaft (game.c draw_shafts): sunlight through a gap, from its top
 * (x0, y0, z0) along the sun to the ground (x1, y1, z1), half_w wide each
 * way. */
typedef struct {
  float x0, y0, z0, x1, y1, z1, half_w;
} lvl_shaft_t;

/* A shadow decal (game.c draw_shadow_decals): a small caster's shadow on
 * the ground (y = 0) as one textured quad facing up, laid like a decal:
 * centre, bounding radius, half width and height (mm), turn (cos, sin,
 * 1 = 16384) of texture right from east; 4-bit coverage texels,
 * 2^wlog2 x 2^hlog2 (as decals: 0 none, 15 its full shadow). */
typedef struct {
  float x, y, z, radius;
  int16_t hw, hh;
  int16_t rc, rs;
  const uint8_t *texels;
  uint8_t wlog2, hlog2;
} lvl_shadow_t;

/* A street lamp's light (just under its head: LAMP_H m over the foot of
 * a street lamp; higher on a mast) and how far it reaches (LAMP_RANGE on
 * a street lamp). */
typedef struct {
  float x, y, z, range;
} lvl_lamp_t;

typedef struct {
  const char *name;
  float x0, z0, x1, z1; /* bounds: the world ends here (walls) */
  float fog0, fog1; /* default draw distance */
  const lvl_col_t *cols;
  uint16_t n_cols;
  const lvl_seg_t *segs;
  uint16_t n_segs;
  /* Collision grid: cells of `cell` m from (x0, z0), gw x gh. Cell i lists
   * colliders items[col_start[i] .. col_start[i + 1]) and segments
   * items[seg_start[i] .. seg_start[i + 1]), in ascending index order. */
  float cell;
  uint16_t gw, gh;
  const uint16_t *col_start, *seg_start;
  const uint16_t *items;
  const lvl_chunk_t *chunks;
  uint16_t n_chunks;
  const lvl_group_t *groups;
  uint16_t n_groups;
  const lvl_inst_t *insts;
  /* Chunk visibility (tools/gen-level.py chunk_pvs): camera cells of
   * pvs_cell m over the chunk grid from (x0, z0), pvs_w x pvs_h. Row
   * pvs[cell * pvs_stride ..] has bit c (byte c / 8, bit c % 8) set if
   * chunk c can be seen from anywhere in the cell with the eye at most
   * pvs_ceil[cell] m up; a hidden chunk is behind solid from all of it.
   * The high tier, rows pvs[(pvs_w * pvs_h + cell) * pvs_stride ..], is
   * the same for the eye up to pvs_hi m above that. Higher, or outside
   * the grid, every chunk may be seen. NULL: none. Underground (the eye
   * below the ground, not in a hole: in a tunnel), cell's row is
   * pvs[(2 * pvs_w * pvs_h + pvs_under[cell]) * pvs_stride ..]; 255 (or
   * pvs_under NULL): every chunk. Down in a pit (the eye below the
   * ground, in a hole) where pvs_pit[cell] isn't 255, the row is
   * pvs[(2 * pvs_w * pvs_h + pvs_pit[cell]) * pvs_stride ..] (what's seen
   * down a tunnel from there; the cell's own row is for eyes above the
   * ground); else the cell's row. */
  const uint8_t *pvs, *pvs_ceil;
  uint16_t pvs_w, pvs_h;
  float pvs_cell;
  uint16_t pvs_stride;
  float pvs_hi;
  const uint8_t *pvs_under;
  const uint8_t *pvs_pit;
  /* Deep in a channel (the eye at or below pvs_deep_y[cell] m, in a
   * hole) where pvs_deep[cell] isn't 0xFFFF, the row is
   * pvs[pvs_deep[cell] * pvs_stride ..]: the ground round the channel
   * hides what isn't tall enough to be seen over its rim (gen-level.py
   * deep_pvs). NULL: none. */
  const uint16_t *pvs_deep;
  const int8_t *pvs_deep_y;
  const lvl_spawn_t *spawns;
  uint8_t n_spawns;
  const lvl_area_t *areas;
  uint8_t n_areas;
  const lvl_gap_t *gaps;
  uint8_t n_gaps;
  const lvl_challenge_t *challenges;
  uint8_t n_challenges;
  const lvl_zone_t *zones;
  uint8_t n_zones;
  const lvl_lift_t *lifts;
  uint8_t n_lifts;
  const lvl_hole_t *holes;
  uint8_t n_holes;
  const lvl_fly_t *fly;
  uint16_t n_fly;
  const lvl_sign_t *signs;
  uint8_t n_signs;
  const lvl_decal_t *decals;
  uint16_t n_decals;
  const lvl_contact_t *contacts;
  uint16_t n_contacts;
  const lvl_shaft_t *shafts;
  uint8_t n_shafts;
  const lvl_shadow_t *shadows;
  uint16_t n_shadows;
  const lvl_lamp_t *lamps;
  uint8_t n_lamps;
  /* Light underground (tools/gen-level.py under_light): tunnel mouths
   * and grates; the rider in a tunnel is lit by them (game.c). */
  const lvl_glow_t *glows;
  uint8_t n_glows;
  /* Skylines (none: the fog goes all the way to the sky, as before), the
   * far layer's colour by day and by night, and the ground's beyond the
   * draw distance (under the near layer's buildings: seen from high up). */
  const lvl_skyline_t *skylines;
  uint8_t n_skylines;
  color_t back_day, back_night;
  color_t ground_day, ground_night;
} level_t;

extern const level_t k_level_lab;  /* the test park (tests, replays) */
extern const level_t k_level_city; /* the game's world */

/* Level by name ("lab", "city"), or NULL. */
const level_t *level_by_name(const char *name);
/* Spawn by name in level lv, or -1. */
int level_spawn(const level_t *lv, const char *name);

#endif
