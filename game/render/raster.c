#include "raster.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ state */

/* Band buffers. The z-buffer holds scaled inverse depth (1/w): larger =
 * nearer, cleared to 0 (infinitely far). 1/w is affine in screen space, so
 * it interpolates exactly across a triangle without a per-pixel divide. */
static color_t s_band_px[R_BAND_H_MAX * FB_W];
static uint16_t s_band_z[R_BAND_H_MAX * FB_W];

/* A queued screen triangle: snapped 28.4 fixed-point corners (they lie in
 * the guard band, x in [-80, 240] px, y in [-60, 180] px, so int16 holds
 * them), inverse depth per corner, lit colour per corner, whether it may
 * need fog and its kind: flat (color[0] is the colour), Gouraud (corners
 * differ), textured (color[0] indexes s_ttris) or a shadow overlay
 * (color[0] is its factor, mesh.h MESH_SHADE). 32 bytes. */
enum { TK_FLAT, TK_GOURAUD, TK_TEX, TK_SHADE, TK_ADD };
typedef struct {
  float iw[3];
  int16_t x[3], y[3];
  color_t color[3];
  uint8_t fog;
  uint8_t kind;
} stri_t;

/* A textured screen triangle's texture and shade level, and its corners'
 * texture coordinates in 1/UVT_ONE texel (from 0 .. a texture's size at
 * the smallest). 14 bytes. */
typedef struct {
  int16_t u[3], v[3];
  uint8_t tex, shade;
} ttri_t;
#define UVT_ONE 16
static ttri_t s_ttris[R_MAX_TEX_TRIS];
static uint16_t s_n_ttris;
static const r_surftex_t *s_surftex;
static int s_n_surftex;
static float s_tex_far; /* this frame's: min(tex_far, fog_start), 0 none */
static float s_tex_slab = R_TEX_SLAB; /* r_debug_tex_slab */
static bool s_tex_mark; /* r_debug_tex_mark */
static const color_t k_tex_mark[16] = {
    R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK,
    R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK,
    R_TEX_MARK, R_TEX_MARK, R_TEX_MARK, R_TEX_MARK};

static stri_t s_tris[R_MAX_TRIS];
/* its first pixel row (its last: tri_y1, from its corners) */
static uint8_t s_tri_y0[R_MAX_TRIS];
static uint16_t s_n_tris;
/* Band sweep: triangle indices sorted by first band, and the active list
 * (triangles touching the current band, in submission order), double
 * buffered for the merge. */
static uint16_t s_order[R_MAX_TRIS];
static uint16_t s_active[2][R_MAX_TRIS];
static uint16_t s_band_first[FB_H + 1];

/* Decals: each queued decal's texture and its palette lit and fogged for
 * this frame (paint), or its factors faded by the fog (darken); and their
 * screen triangles, texture coordinates in 1/64 texel. */
typedef struct {
  const uint8_t *texels;
  uint8_t wlog2, hlog2, darken; /* r_texture_t.darken: 2 reflects */
  color_t lpal[16];
} decal_t;
typedef struct {
  float iw[3];
  int16_t x[3], y[3];
  int16_t u[3], v[3];
  uint8_t decal, y0, y1;
} dtri_t;
#define UV_ONE 64 /* dtri_t texture coordinate units per texel */
static decal_t s_decals[R_MAX_DECALS];
static dtri_t s_dtris[R_MAX_DECAL_TRIS];
static uint16_t s_n_decals, s_n_dtris;

/* Vertex scratch for the mesh being drawn. */
static vec4_t s_clip[R_MAX_VERTS];
static uint8_t s_outcode[R_MAX_VERTS];

static bool s_begun;
static r_camera_t s_cam;
static uint8_t s_dither_phase; /* r_camera_t.dither_phase */
/* r_set_dither's, packed: keep | flip << 5; DITHER_NONE: every pixel. */
#define DITHER_NONE R_DITHER_ALL
static uint8_t s_dither = DITHER_NONE;
static const r_skyline_t *s_sky; /* r_set_skyline */
static bool s_rolled; /* r_camera_t.up isn't the world's up */
static float s_light_vis = 1.0f; /* r_set_light_vis */
static mat4_t s_view;
static mat4_t s_vp; /* projection * view */
static vec3_t s_to_light; /* unit vector pointing at the light, world space */
static float s_depth_scale; /* iw -> z-buffer units */
static float s_zmax;        /* largest iw: 1 / near */
static float s_fog_k;       /* view depth -> fog level */
static float s_tan_x, s_tan_y;
static float s_side_nx, s_side_ny; /* lengths of the side-plane normals */
static r_stats_t s_stats;

/* Sides are clipped against x,y = +-GUARD * w rather than +-w. Triangles that
 * merely overhang the screen edge are not clipped (the fill loop clamps to
 * the screen), and snapped coordinates stay small enough for int32 edge
 * functions: x in [-80, 240] px, y in [-60, 180] px. */
#define GUARD 2.0f
#define SUBPIX 16 /* 4 bits of sub-pixel precision */
#define FOG_LEVELS 32
/* Gouraud colour (and its fog) is worked out once per span of
 * 2^GOURAUD_SPAN_LOG2 pixels, aligned to screen x, and held across it. */
#define GOURAUD_SPAN_LOG2 2
#define GOURAUD_SPAN (1 << GOURAUD_SPAN_LOG2)

enum {
  CLIP_NEAR = 1,
  CLIP_FAR = 2,
  CLIP_LEFT = 4,
  CLIP_RIGHT = 8,
  CLIP_BOTTOM = 16,
  CLIP_TOP = 32,
};

/* Signed distance to clip plane `bit`; >= 0 is inside. */
static float plane_dist(const vec4_t *v, int bit) {
  switch (bit) {
    case CLIP_NEAR: return v->z + v->w;
    case CLIP_FAR: return v->w - v->z;
    case CLIP_LEFT: return GUARD * v->w + v->x;
    case CLIP_RIGHT: return GUARD * v->w - v->x;
    case CLIP_BOTTOM: return GUARD * v->w + v->y;
    default: return GUARD * v->w - v->y;
  }
}

static uint8_t outcode(const vec4_t *v) {
  uint8_t c = 0;
  for (int bit = CLIP_NEAR; bit <= CLIP_TOP; bit <<= 1)
    if (plane_dist(v, bit) < 0.0f) c |= (uint8_t)bit;
  return c;
}

/* --------------------------------------------------------------- shading */

typedef struct {
  color_t solid;      /* lit colour without fog */
  bool fog;           /* fogged: each pixel blends solid toward the sky by
                         its fog level (fog_mix); else every pixel is
                         `solid` */
  const color_t *vc;  /* Gouraud: the 3 corners' lit colours (solid
                         unused; fog blended per span); NULL: flat */
  const dtri_t *dt;   /* a decal triangle (solid, fog and vc unused) */
  bool shade;         /* a shadow overlay: solid is the factor */
  bool near;          /* ... cast by something near (r_draw_shadow): not
                         faded by shade_far, only by the fog */
  bool add;           /* light added (r_draw_glow): solid is the light */
  const ttri_t *tt;   /* a textured triangle (solid, fog and vc unused) */
  bool dithered;      /* flat, r_set_dither's: keeps the pixels where
                         (pattern < dkeep) != dflip */
  uint8_t dkeep;
  bool dflip;
} shade_t;

static void unpack(color_t c, int *r, int *g, int *b) {
  *r = (c >> 11) & 31;
  *g = (c >> 5) & 63;
  *b = c & 31;
}

/* base * f per channel (r, g, b), rounded, clamped. */
static color_t lit_color3(color_t base, const float f[3]) {
  int r, g, b;
  unpack(base, &r, &g, &b);
  int rr = (int)((float)r * f[0] + 0.5f);
  int gg = (int)((float)g * f[1] + 0.5f);
  int bb = (int)((float)b * f[2] + 0.5f);
  if (rr > 31) rr = 31;
  if (gg > 63) gg = 63;
  if (bb > 31) bb = 31;
  return (color_t)((rr << 11) | (gg << 5) | bb);
}

/* The light on a face with n.L = l (unit normal), per channel; returns its
 * luminance (for textured faces' shade level). */
static float light_rgb(float l, float f[3]) {
  const float d = (1.0f - s_cam.ambient) * (l > 0.0f ? l : 0.0f);
  for (int c = 0; c < 3; c++) f[c] = s_cam.ambient * s_cam.amb_rgb[c] + d * s_cam.sun_rgb[c];
  return 0.299f * f[0] + 0.587f * f[1] + 0.114f * f[2];
}

/* Fog blend of a flat colour: level i of FOG_LEVELS is i / (FOG_LEVELS - 1)
 * of the way to the sky, each channel rounded (an integer blend). Set up
 * once per triangle and band, worked out only when a pixel's fog level
 * changes. (Until 2026-12-02 a palette of all FOG_LEVELS, cached for 16
 * colours a frame: baked colour made nearly every triangle's colour its
 * own, so most fogged triangles rebuilt one in every band.) */
typedef struct {
  int r0, g0, b0; /* the colour */
  int dr, dg, db; /* sky - colour */
  int hr, hg, hb; /* rounding: +-(FOG_LEVELS - 1) / 2, the sign of d */
} fog_mix_t;

static void fog_mix_init(fog_mix_t *m, color_t solid, color_t to) {
  int r1, g1, b1;
  const int h = (FOG_LEVELS - 1) / 2;
  unpack(solid, &m->r0, &m->g0, &m->b0);
  unpack(to, &r1, &g1, &b1);
  m->dr = r1 - m->r0;
  m->dg = g1 - m->g0;
  m->db = b1 - m->b0;
  m->hr = m->dr >= 0 ? h : -h;
  m->hg = m->dg >= 0 ? h : -h;
  m->hb = m->db >= 0 ? h : -h;
}

static color_t fog_mix(const fog_mix_t *m, int i) {
  const int d = FOG_LEVELS - 1;
  const int r = m->r0 + (m->dr * i + m->hr) / d;
  const int g = m->g0 + (m->dg * i + m->hg) / d;
  const int b = m->b0 + (m->db * i + m->hb) / d;
  return (color_t)((r << 11) | (g << 5) | b);
}

/* Gouraud fog: level i of FOG_LEVELS blends i / (FOG_LEVELS - 1) of the
 * way to the sky, as the palettes do, in 1/256ths. */
static uint16_t s_fog_w[FOG_LEVELS];
static int s_sky_r, s_sky_g, s_sky_b;
/* With a fog gap (r_camera_t.fog_gap): the blend level fog_mix takes for
 * each fog level (held short of the sky), and how many of every 16
 * pixels each level keeps (the last R_FOG_DITHER_LEVELS dither out).
 * Without: level i blends i, every pixel kept. */
static uint8_t s_fog_map[FOG_LEVELS];
static uint8_t s_fog_keep[FOG_LEVELS];

/* The ordered dither (r_set_dither, the fog's end): pixel (x, y) is kept
 * when k_bayer[y & 3][x & 3] < keep. Rows are stored twice so a row
 * offset by the x phase is 4 entries from k_bayer[r] + phase. */
static const uint8_t k_bayer[4][8] = {{0, 8, 2, 10, 0, 8, 2, 10},
                                      {12, 4, 14, 6, 12, 4, 14, 6},
                                      {3, 11, 1, 9, 3, 11, 1, 9},
                                      {15, 7, 13, 5, 15, 7, 13, 5}};
/* The 4 pattern entries for screen row py, indexed by px & 3. */
static const uint8_t *bayer_row(int py) {
  return &k_bayer[(py + (s_dither_phase >> 2)) & 3][(4 - (s_dither_phase & 3)) & 3];
}

/* The fog's colour by screen column, FOG_SEG_W px at a time (sky_begin):
 * the sky's horizon, brighter and warmer looking toward the sun
 * (r_camera_t sun_haze). A triangle fogs toward its middle's column. */
#define FOG_SEG_W 8
#define FOG_SEGS (FB_W / FOG_SEG_W)
static color_t s_fog_seg[FOG_SEGS];
static bool s_fog_hazy; /* the columns differ */

static color_t fog_target(const int32_t X[3]) {
  int x = (X[0] + X[1] + X[2]) / (3 * SUBPIX) / FOG_SEG_W;
  return s_fog_seg[x < 0 ? 0 : x >= FOG_SEGS ? FOG_SEGS - 1 : x];
}

/* A pixel's fog level from its inverse depth zc (> 0, clamped to s_zmax):
 * the view depth 1 / zc mapped from fog_start .. fog_end onto 0 ..
 * FOG_LEVELS, clamped to 0 .. FOG_LEVELS - 1. */
static int fog_level(float zc) {
  const float f = (1.0f / zc - s_cam.fog_start) * s_fog_k;
  if (!(f < (float)(FOG_LEVELS - 1))) return FOG_LEVELS - 1;
  const int lvl = (int)f;
  return lvl > 0 ? lvl : 0;
}

/* The same without a divide per pixel: fog_level is a step function of zc
 * (never rising as zc grows), so s_fog_t[L] (L = 1 .. FOG_LEVELS - 1) is
 * the largest zc whose level is >= L, found exactly at r_begin (0: none);
 * s_fog_t[0] = +inf and s_fog_t[FOG_LEVELS] = -1 stop the walks. A loop
 * keeps the level of the last pixel and walks it one step at a time as zc
 * crosses a threshold, which along a row is rare. */
static float s_fog_t[FOG_LEVELS + 1];

static inline __attribute__((always_inline)) int fog_walk(const float *t,
                                                          float zc, int lvl) {
  while (zc <= t[lvl + 1]) lvl++;
  while (zc > t[lvl]) lvl--;
  return lvl;
}

static float f_of(uint32_t b) {
  float f;
  memcpy(&f, &b, sizeof f);
  return f;
}

static uint32_t bits_of(float f) {
  uint32_t b;
  memcpy(&b, &f, sizeof b);
  return b;
}

static void fog_thresholds(void) {
  const uint32_t top = bits_of(s_zmax);
  s_fog_t[0] = INFINITY;
  s_fog_t[FOG_LEVELS] = -1.0f;
  for (int L = 1; L < FOG_LEVELS; L++) {
    if (fog_level(s_zmax) >= L) { /* every depth: nearest clamps to zmax */
      s_fog_t[L] = s_zmax;
      continue;
    }
    if (fog_level(f_of(1)) < L) { /* none */
      s_fog_t[L] = 0.0f;
      continue;
    }
    /* Start from the boundary worked out in reals, then step float by
     * float (positive floats order like their bits) to the exact one. */
    const float g = 1.0f / (s_cam.fog_start + (float)L / s_fog_k);
    uint32_t b = g > 0.0f && g < s_zmax ? bits_of(g) : top - 1;
    while (b > 1 && fog_level(f_of(b)) < L) b--;
    while (b + 1 < top && fog_level(f_of(b + 1)) >= L) b++;
    s_fog_t[L] = f_of(b);
  }
}

/* ------------------------------------------------------------------ fill */

/* Pixel range (clamped to the screen) whose centres a triangle in 28.4
 * coordinates can cover; false if empty. Centre of pixel p = p*16+8. */
static bool pixel_bounds(const int32_t X[3], const int32_t Y[3], int *px0,
                         int *px1, int *py0, int *py1) {
  int32_t minx = X[0] < X[1] ? (X[0] < X[2] ? X[0] : X[2])
                             : (X[1] < X[2] ? X[1] : X[2]);
  int32_t maxx = X[0] > X[1] ? (X[0] > X[2] ? X[0] : X[2])
                             : (X[1] > X[2] ? X[1] : X[2]);
  int32_t miny = Y[0] < Y[1] ? (Y[0] < Y[2] ? Y[0] : Y[2])
                             : (Y[1] < Y[2] ? Y[1] : Y[2]);
  int32_t maxy = Y[0] > Y[1] ? (Y[0] > Y[2] ? Y[0] : Y[2])
                             : (Y[1] > Y[2] ? Y[1] : Y[2]);
  *px0 = (int)((minx - 8 + SUBPIX - 1 + 4096 * SUBPIX) / SUBPIX) - 4096;
  *px1 = (int)((maxx - 8 + 4096 * SUBPIX) / SUBPIX) - 4096;
  *py0 = (int)((miny - 8 + SUBPIX - 1 + 4096 * SUBPIX) / SUBPIX) - 4096;
  *py1 = (int)((maxy - 8 + 4096 * SUBPIX) / SUBPIX) - 4096;
  if (*px0 < 0) *px0 = 0;
  if (*py0 < 0) *py0 = 0;
  if (*px1 > FB_W - 1) *px1 = FB_W - 1;
  if (*py1 > FB_H - 1) *py1 = FB_H - 1;
  return *px0 <= *px1 && *py0 <= *py1;
}

/* A queued triangle's last pixel row (pixel_bounds' py1, unclamped:
 * only compared with band starts). */
static inline int tri_y1(const stri_t *t) {
  const int32_t a = t->y[0], b = t->y[1], c = t->y[2];
  const int32_t maxy = a > b ? (a > c ? a : c) : (b > c ? b : c);
  return (int)((maxy - 8 + 4096 * SUBPIX) / SUBPIX) - 4096;
}

/* Narrows [*k0, *k1] to the steps k where an edge function, w at k = 0
 * and changing by a per step, is >= 0. */
static inline __attribute__((always_inline)) void edge_span_in(int32_t w, int32_t a, int *k0, int *k1) {
  if (a > 0) {
    if (w < 0) {
      int32_t k = (-w + a - 1) / a; /* first k with w + a k >= 0 */
      if (k > *k0) *k0 = (int)k;
    }
  } else if (a < 0) {
    if (w < 0) {
      *k1 = -1; /* only gets worse */
    } else {
      int32_t k = w / -a; /* last k with w + a k >= 0 */
      if (k < *k1) *k1 = (int)k;
    }
  } else if (w < 0) {
    *k1 = -1;
  }
}

/* One row of a Gouraud triangle, pixels px .. pend: depth z (stepping by
 * dzdx), colour accumulators rb and g (see fill_triangle; stepping by drb
 * and dg). The colour, fogged if `fog`, is worked out at the first pixel
 * of each span and held across it. Returns the pixels written. */
/* The frame's constants gouraud_row needs, copied into locals once per
 * triangle and band (stores to the band buffers would otherwise make the
 * compiler reload them). */
typedef struct {
  float zmax, depth_scale;
  const float *fog_t;
  int sky_r, sky_g, sky_b;
} gconst_t;

static inline __attribute__((always_inline)) uint32_t gouraud_row(
    uint16_t *zline, color_t *line, int px, int pend, float z, float dzdx,
    uint32_t rb, uint32_t drb, uint32_t g, uint32_t dg, bool fog,
    const gconst_t *k, uint32_t *fogged, int *fog_lvl) {
  const float zmax = k->zmax, depth_scale = k->depth_scale;
  uint32_t written = 0;
  int flvl = *fog_lvl;
  while (px <= pend) {
    int send = px | (GOURAUD_SPAN - 1);
    if (send > pend) send = pend;
    color_t c;
    float zc = z < zmax ? z : zmax;
    int lvl = 0;
    if (fog && zc > 0.0f) lvl = flvl = fog_walk(k->fog_t, zc, flvl);
    if (lvl > 0) {
      int w = s_fog_w[lvl];
      int cr = (int)(rb >> 27), cg = (int)(g >> 11),
          cb = (int)((rb >> 11) & 31);
      cr += ((k->sky_r - cr) * w + 128) >> 8;
      cg += ((k->sky_g - cg) * w + 128) >> 8;
      cb += ((k->sky_b - cb) * w + 128) >> 8;
      c = (color_t)((cr << 11) | (cg << 5) | cb);
      (*fogged)++;
    } else {
      c = (color_t)(((rb >> 16) & 0xF800u) | ((g >> 6) & 0x07E0u) |
                    ((rb >> 11) & 0x001Fu));
    }
    const uint32_t len = (uint32_t)(send - px + 1);
    rb += drb * len;
    g += dg * len;
    uint16_t *zp = zline + px, *zend = zline + send;
    color_t *cp = line + px;
    do {
      zc = z < zmax ? z : zmax;
      int d = (int)(zc * depth_scale);
      if (d < 1) d = 1;
      if (d > *zp) {
        *zp = (uint16_t)d;
        *cp = c;
        written++;
      }
      zp++;
      cp++;
      z += dzdx;
    } while (zp <= zend);
    px = send + 1;
  }
  *fog_lvl = flvl;
  return written;
}

/* Decal texture coordinates are stepped along a row as one 32-bit value:
 * u in the top 16 bits, v in the low 16, each with UV_FRAC fraction bits
 * (texels below 32, so each field is 15 bits). Adding a packed step is
 * exact modulo 2^32, so both fields stay right while v stays in 0 .. 2^16
 * (decal_quad insets the texture by 1/UV_ONE, far more than a row's
 * rounding drift). */
#define UV_FRAC 10

/* One row of a decal triangle, pixels px .. pend: depth z (stepping by
 * dzdx; tested with `bias` in the decal's favour, never written), packed
 * texture coordinates uv (stepping by duv; wrapped to the texture).
 * Transparent texels are skipped before the depth test. Returns the pixels
 * drawn. Paint and darken get their own copy of the loop. */
static inline __attribute__((always_inline)) uint32_t decal_row(
    const uint16_t *zp, color_t *cp, int n, float z, float dzdx,
    uint32_t uv, uint32_t duv, const decal_t *d, int32_t bias, bool darken) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  const uint8_t *tex = d->texels;
  const color_t *pal = d->lpal;
  /* Byte of texel (u, v): v's row (bits UV_FRAC.. of the low field)
   * shifted to its place, plus u / 2; nibble: u's low bit. */
  const unsigned rs = UV_FRAC - (d->wlog2 - 1u);
  const uint32_t rmask = ((1u << d->hlog2) - 1u) << (d->wlog2 - 1u);
  const uint32_t cmask = (1u << (d->wlog2 - 1u)) - 1u;
  uint32_t written = 0;
  const uint16_t *zend = zp + n;
  for (; zp < zend; zp++, cp++, z += dzdx, uv += duv) {
    const unsigned b = tex[((uv >> rs) & rmask) | ((uv >> (17 + UV_FRAC)) & cmask)];
    const unsigned idx = (b >> ((uv >> (14 + UV_FRAC)) & 4u)) & 15u;
    if (!idx) continue;
    float zc = z < zmax ? z : zmax;
    if ((int32_t)(zc * depth_scale) + bias <= (int32_t)*zp) continue;
    written++;
    if (darken) {
      /* c * k / 32 per channel: R and B together, then G. */
      const uint32_t c = *cp, k = pal[idx];
      *cp = (color_t)((((c & 0xF81Fu) * k >> 5) & 0xF81Fu) |
                      (((c & 0x07E0u) * k >> 5) & 0x07E0u));
    } else {
      *cp = pal[idx];
    }
  }
  return written;
}

static __attribute__((noinline)) uint32_t decal_row_paint(
    const uint16_t *zp, color_t *cp, int n, float z, float dzdx,
    uint32_t uv, uint32_t duv, const decal_t *d, int32_t bias) {
  return decal_row(zp, cp, n, z, dzdx, uv, duv, d, bias, false);
}

static __attribute__((noinline)) uint32_t decal_row_darken(
    const uint16_t *zp, color_t *cp, int n, float z, float dzdx,
    uint32_t uv, uint32_t duv, const decal_t *d, int32_t bias) {
  return decal_row(zp, cp, n, z, dzdx, uv, duv, d, bias, true);
}

/* A shade decal's row (r_texture_t darken 3): each pixel that passes
 * (as decal_row) multiplied per channel by its entry (an RGB565 factor:
 * r / 32, g / 64, b / 32), then marked as a shadow overlay marks (z just
 * past the slack), so neither another shade decal nor an overlay darkens
 * it again. */
static __attribute__((noinline)) uint32_t decal_row_shade(
    uint16_t *zp, color_t *cp, int n, float z, float dzdx, uint32_t uv,
    uint32_t duv, const decal_t *d, int32_t bias) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  const uint8_t *tex = d->texels;
  const color_t *pal = d->lpal;
  const unsigned rs = UV_FRAC - (d->wlog2 - 1u);
  const uint32_t rmask = ((1u << d->hlog2) - 1u) << (d->wlog2 - 1u);
  const uint32_t cmask = (1u << (d->wlog2 - 1u)) - 1u;
  uint32_t written = 0;
  for (int i = 0; i < n; i++, z += dzdx, uv += duv) {
    const unsigned b = tex[((uv >> rs) & rmask) | ((uv >> (17 + UV_FRAC)) & cmask)];
    const unsigned idx = (b >> ((uv >> (14 + UV_FRAC)) & 4u)) & 15u;
    if (!idx) continue;
    const float zc = z < zmax ? z : zmax;
    const int32_t dz = (int32_t)(zc * depth_scale);
    if (dz + bias <= (int32_t)zp[i] || dz - bias >= (int32_t)zp[i]) continue;
    written++;
    const uint32_t c = cp[i], k = pal[idx];
    cp[i] = (color_t)((((c >> 11) * (k >> 11) >> 5) << 11) |
                      ((((c >> 5) & 63u) * ((k >> 5) & 63u) >> 6) << 5) |
                      ((c & 31u) * (k & 31u) >> 5));
    const int32_t mark = (int32_t)zp[i] + 2 * bias + 1;
    zp[i] = (uint16_t)(mark < 65535 ? mark : 65535);
  }
  return written;
}

/* A puddle's row (r_texture_t darken 2) at screen row py from pixel px:
 * the sky mirrored there (sky_reflect: by the row, the haze by px) and
 * the sun's glint (pixels gx0 .. gx1 of the row near it, toward
 * sun_disc). Indices 1..3 darken what's drawn (pal: factors), 4..15
 * paint the reflection times pal[idx] / 32. */
static color_t sky_reflect(int px, int py, float *gx, float *gr2);
static color_t mix565(color_t a, color_t b, int w /* 0..256 */);
static __attribute__((noinline)) uint32_t decal_row_reflect(
    uint16_t *zp, color_t *cp, int n, float z, float dzdx,
    uint32_t uv, uint32_t duv, const decal_t *d, int32_t bias, int px,
    int py) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  const uint8_t *tex = d->texels;
  const color_t *pal = d->lpal;
  const unsigned rs = UV_FRAC - (d->wlog2 - 1u);
  const uint32_t rmask = ((1u << d->hlog2) - 1u) << (d->wlog2 - 1u);
  const uint32_t cmask = (1u << (d->wlog2 - 1u)) - 1u;
  float gx = 0.0f, gr2;
  const uint32_t rc = sky_reflect(px, py, &gx, &gr2);
  uint32_t written = 0;
  for (int i = 0; i < n; i++, z += dzdx, uv += duv) {
    const unsigned b = tex[((uv >> rs) & rmask) | ((uv >> (17 + UV_FRAC)) & cmask)];
    const unsigned idx = (b >> ((uv >> (14 + UV_FRAC)) & 4u)) & 15u;
    if (!idx) continue;
    const float zc = z < zmax ? z : zmax;
    const int32_t dz = (int32_t)(zc * depth_scale);
    if (dz + bias <= (int32_t)zp[i]) continue;
    written++;
    if (idx >= 4) {
      /* Water mirrors the sky in shade too: marked as a shadow overlay
       * marks, so none darkens it. */
      const int32_t mark = (int32_t)zp[i] + 2 * bias + 1;
      zp[i] = (uint16_t)(mark < 65535 ? mark : 65535);
    }
    const uint32_t k = pal[idx];
    const uint32_t c = idx < 4 ? cp[i] : rc;
    color_t out = (color_t)((((c & 0xF81Fu) * k >> 5) & 0xF81Fu) |
                            (((c & 0x07E0u) * k >> 5) & 0x07E0u));
    if (idx >= 4 && gr2 > 0.0f) {
      const float dx = (float)(px + i) + 0.5f - gx;
      if (dx * dx < gr2) {
        const float t = 1.0f - dx * dx / gr2;
        out = mix565(out, s_cam.sun_disc, (int)(t * 256.0f));
      }
    }
    cp[i] = out;
  }
  return written;
}

/* One row of a shadow overlay, n pixels from zp / cp: depth z (stepping
 * by dzdx; only where what's drawn is within `bias` of it either way:
 * the surface it lies on; never written); each pixel that passes is
 * multiplied by kr / 32, kg / 64, kb / 32 per channel.
 * Returns the pixels darkened. */
static __attribute__((noinline)) uint32_t shade_row(
    uint16_t *zp, color_t *cp, int n, float z, float dzdx, int32_t bias,
    uint32_t kr, uint32_t kg, uint32_t kb) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  uint32_t written = 0;
  const uint16_t *zend = zp + n;
  for (; zp < zend; zp++, cp++, z += dzdx) {
    const float zc = z < zmax ? z : zmax;
    const int32_t d = (int32_t)(zc * depth_scale);
    if (d + bias <= (int32_t)*zp || d - bias >= (int32_t)*zp) continue;
    const uint32_t c = *cp;
    *cp = (color_t)((((c >> 11) * kr >> 5) << 11) |
                    ((((c >> 5) & 63u) * kg >> 6) << 5) | ((c & 31u) * kb >> 5));
    /* Marked just past the slack, so another overlay on this surface
     * (the same plane: the same slack) leaves it, and it's darkened
     * once; the additive pass after still sees about its depth. */
    const int32_t mark = d + 2 * bias + 1;
    *zp = (uint16_t)(mark < 65535 ? mark : 65535);
    written++;
  }
  return written;
}

/* A row of added light (r_draw_glow): where it's nearer than what's
 * drawn, each channel plus (ar, ag, ab), saturating. */
static __attribute__((noinline)) uint32_t add_row(
    const uint16_t *zp, color_t *cp, int n, float z, float dzdx,
    uint32_t ar, uint32_t ag, uint32_t ab) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  uint32_t written = 0;
  const uint16_t *zend = zp + n;
  for (; zp < zend; zp++, cp++, z += dzdx) {
    const float zc = z < zmax ? z : zmax;
    if ((int32_t)(zc * depth_scale) <= (int32_t)*zp) continue;
    const uint32_t c = *cp;
    uint32_t r = (c >> 11) + ar, g = ((c >> 5) & 63u) + ag, b = (c & 31u) + ab;
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
    *cp = (color_t)((r << 11) | (g << 5) | b);
    written++;
  }
  return written;
}

/* Mip levels: texture coordinate units per texel at level k (level k's
 * texels are 2^k of level 0's). */
static const float k_uv_one[R_TEX_LEVELS] = {
    (float)(1 << UV_FRAC), (float)(1 << UV_FRAC) / 2, (float)(1 << UV_FRAC) / 4,
    (float)(1 << UV_FRAC) / 8, (float)(1 << UV_FRAC) / 16,
    (float)(1 << UV_FRAC) / 32};
/* This frame's: twice the level bias, plus 1 (rounding) unless dithered;
 * and the dither's thresholds by row (a 4-row ordered dither, x2). */
static float s_lod_bias2;
static bool s_lod_dither;
static const float k_lod_dither2[4] = {0.25f, 1.25f, 0.75f, 1.75f};

/* The mip level (0 .. nlev - 1) for a squared texel density r2 (texels
 * per pixel, squared) on row py: log2(r2) / 2 + bias, rounded, or with
 * the dither, rounded up past a threshold that varies by row. log2 is
 * the float's exponent plus its mantissa (a straight line between powers
 * of two): exact bits, cheap. */
static inline int mip_level(float r2, int py, int nlev) {
  union {
    float f;
    uint32_t u;
  } b = {r2};
  const float lg2 = (float)((int)(b.u >> 23) - 127) +
                    (float)(b.u & 0x7FFFFFu) * (1.0f / 8388608.0f);
  float t = lg2 + s_lod_bias2; /* twice the level, biased */
  if (s_lod_dither) t += k_lod_dither2[py & 3];
  int l = (int)floorf(t * 0.5f);
  if (l < 0) l = 0;
  if (l > nlev - 1) l = nlev - 1;
  return l;
}

/* One row of a textured surface triangle, n pixels from zp / cp: depth z
 * (stepping by dzdx, tested and written as a flat pixel's), texture
 * coordinates u, v in 1/2^UV_FRAC texel (stepping by du, dv; wrapped to
 * the texture by masking, so any value works). Only a pixel that passes the depth test fetches its texel
 * and palette colour. No fog: textured pieces are nearer than it.
 * Returns the pixels written. */
static __attribute__((noinline)) uint32_t tex_row(
    uint16_t *zp, color_t *cp, int n, float z, float dzdx, uint32_t u,
    uint32_t du, uint32_t v, uint32_t dv, const uint8_t *tex,
    const color_t *pal, unsigned wlog2, unsigned hlog2) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  const unsigned rs = UV_FRAC - (wlog2 - 1u);
  const uint32_t rmask = ((1u << hlog2) - 1u) << (wlog2 - 1u);
  const uint32_t cmask = (1u << (wlog2 - 1u)) - 1u;
  uint32_t written = 0;
  for (int i = 0; i < n; i++, z += dzdx, u += du, v += dv) {
    const float zc = z < zmax ? z : zmax;
    int d = (int)(zc * depth_scale);
    if (d < 1) d = 1;
    if (d > zp[i]) {
      zp[i] = (uint16_t)d;
      const unsigned b =
          tex[((v >> rs) & rmask) | ((u >> (UV_FRAC + 1)) & cmask)];
      cp[i] = pal[(b >> ((u >> (UV_FRAC - 2)) & 4u)) & 15u];
      written++;
    }
  }
  return written;
}

/* A Gouraud triangle's rows in one band, set up by fill_triangle: edge
 * functions at the first row (bias added) and their steps, the pixel range,
 * depth and colour planes at the first row's px0 and their steps. */
typedef struct {
  int32_t w[3], sA[3], sB[3];
  int px0, span, ry0, ry1, band_y0;
  float zrow, dzdx, dzdy;
  uint32_t rb, g, drb, dg, drb_y, dg_y;
  bool fog;
  color_t fog_to; /* fog_target */
} grows_t;

/* Fills a Gouraud triangle's rows (the per-row work of fill_triangle,
 * with gouraud_row inlined): one call per triangle and band instead of one
 * per row, which matters for the many short rows of thin strips. Adds to
 * *written and *covered. Same arithmetic as row by row, so the same
 * pixels whatever the band. */
static __attribute__((noinline)) void gouraud_rows(const grows_t *t,
                                                   uint32_t *written,
                                                   uint32_t *covered) {
  int32_t w0 = t->w[0], w1 = t->w[1], w2 = t->w[2];
  float zrow = t->zrow;
  uint32_t rb_row = t->rb, g_row = t->g;
  uint32_t wr = 0, cov = 0, rows = 0, spans = 0, fogged = 0;
  const gconst_t k = {s_zmax, s_depth_scale, s_fog_t, t->fog_to >> 11,
                      (t->fog_to >> 5) & 63, t->fog_to & 31};
  int fog_lvl = 0;
  for (int py = t->ry0; py <= t->ry1; py++) {
    int k0 = 0, k1 = t->span;
    edge_span_in(w0, t->sA[0], &k0, &k1);
    edge_span_in(w1, t->sA[1], &k0, &k1);
    edge_span_in(w2, t->sA[2], &k0, &k1);
    if (k0 <= k1) {
      const int off = (py - t->band_y0) * FB_W;
      const float z = zrow + t->dzdx * (float)k0;
      wr += gouraud_row(&s_band_z[off], &s_band_px[off], t->px0 + k0,
                        t->px0 + k1, z, t->dzdx, rb_row + (uint32_t)k0 * t->drb,
                        t->drb, g_row + (uint32_t)k0 * t->dg, t->dg, t->fog,
                        &k, &fogged, &fog_lvl);
      cov += (uint32_t)(k1 - k0 + 1);
      rows++;
      spans += (uint32_t)(((t->px0 + k1) >> GOURAUD_SPAN_LOG2) -
                          ((t->px0 + k0) >> GOURAUD_SPAN_LOG2) + 1);
    }
    w0 += t->sB[0];
    w1 += t->sB[1];
    w2 += t->sB[2];
    zrow += t->dzdy;
    rb_row += t->drb_y;
    g_row += t->dg_y;
  }
  *written += wr;
  *covered += cov;
  s_stats.g_written += wr;
  s_stats.g_rows += rows;
  s_stats.g_spans += spans;
  s_stats.g_scanned += cov;
  s_stats.g_fog += fogged;
}

/* A flat row that r_set_dither keeps part of (shade_t.dithered): pixels
 * px .. pend at depth z (stepping by dzdx), kept where the pattern says
 * (and where the fog's end keeps them), fogged by fm (NULL: none). The
 * fog level state (lvl, its colour c and keep kp) carries on as in
 * fill_triangle's own loop. Returns the pixels written. */
static __attribute__((noinline)) uint32_t flat_row_dither(
    uint16_t *zline, color_t *line, int px, int pend, int py, float z,
    float dzdx, const shade_t *sh, const fog_mix_t *fm, int *lvl_io,
    color_t *c_io, int *kp_io, uint32_t *fogged) {
  const float zmax = s_zmax, depth_scale = s_depth_scale;
  const uint8_t *bay = bayer_row(py);
  const unsigned dk = sh->dkeep;
  const bool flip = sh->dflip;
  int lvl = *lvl_io, kp = *kp_io;
  color_t c = *c_io;
  uint32_t written = 0;
  for (; px <= pend; px++, z += dzdx) {
    const unsigned b = bay[px & 3];
    if ((b < dk) == flip) continue;
    const float zc = z < zmax ? z : zmax;
    int d = (int)(zc * depth_scale);
    if (d < 1) d = 1;
    if (d <= zline[px]) continue;
    color_t out = sh->solid;
    if (fm && zc > 0.0f) {
      const int l = fog_walk(s_fog_t, zc, lvl);
      if (l != lvl) {
        lvl = l;
        c = fog_mix(fm, s_fog_map[l]);
        kp = s_fog_keep[l];
        s_stats.fog_changes++;
      }
      if (kp < R_DITHER_ALL && b >= (unsigned)kp) continue;
      out = c;
      (*fogged)++;
    }
    zline[px] = (uint16_t)d;
    line[px] = out;
    written++;
  }
  *lvl_io = lvl;
  *kp_io = kp;
  *c_io = c;
  return written;
}

/* Fill the part of a triangle that lies in screen rows band_y0 .. band_y1
 * (inclusive) into the band buffers. The triangle is given in 28.4
 * fixed-point pixel coordinates (pixel centres at +8) with per-vertex
 * inverse depth iw. Either winding is accepted.
 *
 * Top-left fill rule: a pixel centre exactly on an edge belongs to the
 * triangle only if that edge is a top or left edge, so triangles sharing an
 * edge cover every pixel along it exactly once.
 *
 * Every pixel gets bit-for-bit the depth a whole-screen fill would give: the
 * plane is still set up at the triangle's top row and stepped down to the
 * band with the same float additions, whatever the band height. */
static void fill_triangle(const int32_t X[3], const int32_t Y[3],
                          const float iw[3], const shade_t *sh, int band_y0,
                          int band_y1) {
  int i0 = 0, i1 = 1, i2 = 2;
  int64_t area0 = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0]) -
                  (int64_t)(Y[1] - Y[0]) * (X[2] - X[0]);
  if (area0 == 0) return;
  if (area0 < 0) { /* make it positive (clockwise on screen, y down) */
    i1 = 2;
    i2 = 1;
  }
  const int32_t x0 = X[i0], y0 = Y[i0], x1 = X[i1], y1 = Y[i1], x2 = X[i2],
                y2 = Y[i2];
  const float z0 = iw[i0], z1 = iw[i1], z2 = iw[i2];

  int px0, px1, py0, py1;
  if (!pixel_bounds(X, Y, &px0, &px1, &py0, &py1)) return;
  const int ry0 = py0 > band_y0 ? py0 : band_y0;
  const int ry1 = py1 < band_y1 ? py1 : band_y1;
  if (ry0 > ry1) return;
  s_stats.fills++;

  /* Edge e is opposite vertex e: w_e(p) = A_e * (p.x - a.x) + B_e * (p.y -
   * a.y) for the edge a -> b, positive inside. */
  const int32_t A0 = y1 - y2, B0 = x2 - x1; /* edge v1 -> v2 */
  const int32_t A1 = y2 - y0, B1 = x0 - x2; /* edge v2 -> v0 */
  const int32_t A2 = y0 - y1, B2 = x1 - x0; /* edge v0 -> v1 */
  /* Top edge: horizontal, going right. Left edge: going up (A > 0). */
  const int32_t bias0 = (A0 > 0 || (A0 == 0 && B0 > 0)) ? 0 : -1;
  const int32_t bias1 = (A1 > 0 || (A1 == 0 && B1 > 0)) ? 0 : -1;
  const int32_t bias2 = (A2 > 0 || (A2 == 0 && B2 > 0)) ? 0 : -1;

  const int32_t sx = px0 * SUBPIX + SUBPIX / 2, sy = py0 * SUBPIX + SUBPIX / 2;
  int32_t row0 = A0 * (sx - x1) + B0 * (sy - y1);
  int32_t row1 = A1 * (sx - x2) + B1 * (sy - y2);
  int32_t row2 = A2 * (sx - x0) + B2 * (sy - y0);

  /* Inverse depth as a plane over the triangle (barycentric weights / area),
   * stepped per pixel. */
  const float inv_area = 1.0f / (float)(area0 < 0 ? -area0 : area0);
  const float dzdx = (float)SUBPIX *
                     ((float)A0 * z0 + (float)A1 * z1 + (float)A2 * z2) *
                     inv_area;
  const float dzdy = (float)SUBPIX *
                     ((float)B0 * z0 + (float)B1 * z1 + (float)B2 * z2) *
                     inv_area;
  float zrow = ((float)row0 * z0 + (float)row1 * z1 + (float)row2 * z2) *
               inv_area;

  const int32_t sA0 = A0 * SUBPIX, sA1 = A1 * SUBPIX, sA2 = A2 * SUBPIX;
  const int32_t sB0 = B0 * SUBPIX, sB1 = B1 * SUBPIX, sB2 = B2 * SUBPIX;
  const float zmax = 1.0f / s_cam.near;
  uint32_t covered = 0;

  /* Step from the triangle's top row to the band's first row. The edge
   * functions are integers, so multiply; depth must repeat the additions. */
  const int skip = ry0 - py0;
  row0 += sB0 * skip;
  row1 += sB1 * skip;
  row2 += sB2 * skip;
  for (int i = 0; i < skip; i++) zrow += dzdy;

  uint32_t written = 0, scanned = 0;
  const int span = px1 - px0;

  /* Gouraud: each channel is a plane over the triangle too, in fixed point
   * with 11 fraction bits: R and B share one accumulator (R in the top 16
   * bits, B in the low 16), G has its own. The planes' steps per pixel
   * across and down are worked out once; the value is anchored at the pixel
   * centre nearest corner 0 and stepped from there with integer adds, so
   * every pixel gets the same value whatever the band. The arithmetic is
   * exact modulo 2^32, so a field may wander out of range away from the
   * triangle (the bounding box's corner) as long as it's in range where
   * it's used: inside the triangle every channel is a blend of the
   * corners', give or take < 0.2 of truncated steps (+0.5 rounds), so
   * fields stay within 0 .. 2^16 and decode cleanly. */
  uint32_t rb_row = 0, g_row = 0, drb = 0, dg = 0, drb_y = 0, dg_y = 0;
  if (sh->vc) {
    float c[3][3]; /* corner, channel */
    for (int k = 0; k < 3; k++) {
      int r, g, b;
      unpack(sh->vc[k == 0 ? i0 : k == 1 ? i1 : i2], &r, &g, &b);
      c[k][0] = (float)r;
      c[k][1] = (float)g;
      c[k][2] = (float)b;
    }
    /* Nearest pixel centre to corner 0, and its offset from it. */
    const int ax = (int)((x0 + 4096 * SUBPIX) / SUBPIX) - 4096;
    const int ay = (int)((y0 + 4096 * SUBPIX) / SUBPIX) - 4096;
    const float ox = (float)(ax * SUBPIX + SUBPIX / 2 - x0);
    const float oy = (float)(ay * SUBPIX + SUBPIX / 2 - y0);
    int32_t at[3], sx_[3], sy_[3];
    for (int ch = 0; ch < 3; ch++) {
      /* Change per sub-pixel across and down (edge e weighs corner e). */
      float gx = ((float)A0 * c[0][ch] + (float)A1 * c[1][ch] +
                  (float)A2 * c[2][ch]) * inv_area;
      float gy = ((float)B0 * c[0][ch] + (float)B1 * c[1][ch] +
                  (float)B2 * c[2][ch]) * inv_area;
      at[ch] = (int32_t)((c[0][ch] + gx * ox + gy * oy) * 2048.0f) + 1024;
      sx_[ch] = (int32_t)(gx * (float)(SUBPIX * 2048));
      sy_[ch] = (int32_t)(gy * (float)(SUBPIX * 2048));
    }
    drb = ((uint32_t)sx_[0] << 16) + (uint32_t)sx_[2];
    drb_y = ((uint32_t)sy_[0] << 16) + (uint32_t)sy_[2];
    dg = (uint32_t)sx_[1];
    dg_y = (uint32_t)sy_[1];
    /* Value at (px0, ry0): from the anchor, stepped across and down. */
    const uint32_t ddx = (uint32_t)(px0 - ax), ddy = (uint32_t)(ry0 - ay);
    rb_row = ((uint32_t)at[0] << 16) + (uint32_t)at[2] + ddx * drb + ddy * drb_y;
    g_row = (uint32_t)at[1] + ddx * dg + ddy * dg_y;
  }

  /* Decal: texture coordinates as planes too, in texels per sub-pixel,
   * from corner 0; each row's start is worked out from them directly (so
   * it's the same whatever the band), then stepped in 16.16 across. The
   * depth test gives the decal half a pixel's depth change (and 2 units)
   * of slack over the surface it lies on. */
  /* A textured surface triangle: the same planes from its coordinates;
   * its texture and the palette at its shade level. */
  float gux = 0, guy = 0, gvx = 0, gvy = 0, u0 = 0, v0 = 0;
  uint32_t duv = 0;
  int32_t dbias = 0;
  const decal_t *dec = NULL;
  const r_surftex_t *stx = NULL;
  const color_t *tpal = NULL;
  /* Textured: u and v are perspective-correct at each row's ends (u / w
   * and v / w are planes over the screen, as 1/w is: gsx .. gtz, from
   * corner 0) and stepped linearly between them. On level ground a row
   * has one depth, so that's exact; along a wall the slabs
   * (draw_textured) bound the error. Worked out from the pixel's position
   * alone: the same whatever the band. */
  float gsx = 0, gsy = 0, gtx = 0, gty = 0, s0 = 0, t0 = 0;
  if (sh->tt) {
    const int ord[3] = {i0, i1, i2};
    const float iwk[3] = {z0, z1, z2};
    float sk[3], tk[3];
    for (int k = 0; k < 3; k++) {
      sk[k] = (float)sh->tt->u[ord[k]] * (1.0f / UVT_ONE) * iwk[k];
      tk[k] = (float)sh->tt->v[ord[k]] * (1.0f / UVT_ONE) * iwk[k];
    }
    gsx = ((float)A0 * sk[0] + (float)A1 * sk[1] + (float)A2 * sk[2]) * inv_area;
    gsy = ((float)B0 * sk[0] + (float)B1 * sk[1] + (float)B2 * sk[2]) * inv_area;
    gtx = ((float)A0 * tk[0] + (float)A1 * tk[1] + (float)A2 * tk[2]) * inv_area;
    gty = ((float)B0 * tk[0] + (float)B1 * tk[1] + (float)B2 * tk[2]) * inv_area;
    s0 = sk[0];
    t0 = tk[0];
    stx = &s_surftex[sh->tt->tex];
    tpal = s_tex_mark ? k_tex_mark : stx->pals + sh->tt->shade * 16;
    s_stats.t_fills++;
  }
  if (sh->dt) {
    float u[3], v[3];
    const int ord[3] = {i0, i1, i2};
    for (int k = 0; k < 3; k++) {
      u[k] = (float)sh->dt->u[ord[k]] * (1.0f / UV_ONE);
      v[k] = (float)sh->dt->v[ord[k]] * (1.0f / UV_ONE);
    }
    gux = ((float)A0 * u[0] + (float)A1 * u[1] + (float)A2 * u[2]) * inv_area;
    guy = ((float)B0 * u[0] + (float)B1 * u[1] + (float)B2 * u[2]) * inv_area;
    gvx = ((float)A0 * v[0] + (float)A1 * v[1] + (float)A2 * v[2]) * inv_area;
    gvy = ((float)B0 * v[0] + (float)B1 * v[1] + (float)B2 * v[2]) * inv_area;
    u0 = u[0];
    v0 = v[0];
    const float one = (float)(1 << UV_FRAC);
    const int32_t du = (int32_t)floorf(gux * (float)SUBPIX * one + 0.5f);
    const int32_t dv = (int32_t)floorf(gvx * (float)SUBPIX * one + 0.5f);
    duv = ((uint32_t)du << 16) + (uint32_t)dv;
    dbias = (int32_t)((fabsf(dzdx) + fabsf(dzdy)) * 0.5f * s_depth_scale) + 2;
    dec = &s_decals[sh->dt->decal];
    s_stats.d_fills++;
  }

  /* A shadow overlay: the decal's depth slack, its factor per channel
   * (out of 32, 64, 32), faded toward 1 by the fog at the triangle's
   * farthest corner. */
  uint32_t skr = 0, skg = 0, skb = 0;
  if (sh->shade) {
    dbias = (int32_t)((fabsf(dzdx) + fabsf(dzdy)) * 0.5f * s_depth_scale) + 2;
    int r, g, b;
    unpack(sh->solid, &r, &g, &b);
    skr = (uint32_t)((r * 33) >> 5);
    skg = (uint32_t)((g * 65) >> 6);
    skb = (uint32_t)((b * 33) >> 5);
    /* faded by the fog, or past 2/3 of shade_far, whichever is more */
    float zf = z0 < z1 ? z0 : z1;
    if (z2 < zf) zf = z2;
    int fw = sh->fog ? s_fog_w[zf > 0.0f ? fog_level(zf) : FOG_LEVELS - 1] : 0;
    if (s_cam.shade_far > 0.0f && !sh->near) {
      const float u = (zf > 0.0f ? 1.0f / zf : 1e9f) * (3.0f / s_cam.shade_far) - 2.0f;
      const int w = u <= 0.0f ? 0 : u >= 1.0f ? 256 : (int)(u * 256.0f);
      if (w > fw) fw = w;
    }
    if (fw > 0) {
      skr += ((32u - skr) * (uint32_t)fw + 128u) >> 8;
      skg += ((64u - skg) * (uint32_t)fw + 128u) >> 8;
      skb += ((32u - skb) * (uint32_t)fw + 128u) >> 8;
    }
    s_stats.s_fills++;
  }
  /* Added light: faded by the fog at the triangle's farthest corner. */
  uint32_t akr = 0, akg = 0, akb = 0;
  if (sh->add) {
    float zf = z0 < z1 ? z0 : z1;
    if (z2 < zf) zf = z2;
    const int fw = s_fog_w[zf > 0.0f ? fog_level(zf) : FOG_LEVELS - 1];
    int r, g, b;
    unpack(sh->solid, &r, &g, &b);
    akr = (uint32_t)((r * (256 - fw) + 128) >> 8);
    akg = (uint32_t)((g * (256 - fw) + 128) >> 8);
    akb = (uint32_t)((b * (256 - fw) + 128) >> 8);
    if (!(akr | akg | akb)) return;
    s_stats.s_fills++;
  }

  if (sh->vc) {
    const grows_t t = {{row0 + bias0, row1 + bias1, row2 + bias2},
                       {sA0, sA1, sA2},
                       {sB0, sB1, sB2},
                       px0, span, ry0, ry1, band_y0,
                       zrow, dzdx, dzdy,
                       rb_row, g_row, drb, dg, drb_y, dg_y,
                       sh->fog, sh->fog ? fog_target(X) : 0};
    uint32_t written = 0, covered = 0;
    gouraud_rows(&t, &written, &covered);
    s_stats.pixels_covered += covered;
    s_stats.px_written += written;
    s_stats.px_scanned += covered;
    s_stats.g_fills++;
    return;
  }

  /* Flat: the frame's constants in locals (stores to the band buffers
   * would otherwise make the compiler reload them every pixel). */
  const bool fog = sh->fog;
  const color_t solid = sh->solid;
  fog_mix_t fm = {0};
  color_t c = solid; /* the colour at fog level lvl (fogged) */
  if (fog) {
    fog_mix_init(&fm, solid, fog_target(X));
    c = fog_mix(&fm, s_fog_map[0]);
  }
  int kp = s_fog_keep[0]; /* pixels of 16 the fog level lvl keeps */
  const float *const fog_t = s_fog_t;
  const float depth_scale = s_depth_scale;
  int lvl = 0; /* fog level of the last pixel written (fog_walk) */
  uint32_t fogged = 0, flat_rows = 0, t_written = 0;
  for (int py = ry0; py <= ry1; py++) {
    int32_t w0 = row0 + bias0, w1 = row1 + bias1, w2 = row2 + bias2;
    /* The row's covered pixels are px0 + k0 .. px0 + k1: where all three
     * edge functions are >= 0 (a convex span), found directly instead of
     * stepping across the bounding box. */
    int k0 = 0, k1 = span;
    edge_span_in(w0, sA0, &k0, &k1);
    edge_span_in(w1, sA1, &k0, &k1);
    edge_span_in(w2, sA2, &k0, &k1);
    if (k0 <= k1 && stx) {
      const int off = (py - band_y0) * FB_W, px = px0 + k0, n = k1 - k0 + 1;
      /* u, v at the row's first and last pixel centres. */
      const float oxa = (float)(px * SUBPIX + SUBPIX / 2 - x0);
      const float oxb = oxa + (float)((n - 1) * SUBPIX);
      const float oy = (float)(py * SUBPIX + SUBPIX / 2 - y0);
      const float za = zrow + dzdx * (float)k0, zb = zrow + dzdx * (float)k1;
      const float ia = 1.0f / (za > 1e-6f ? za : 1e-6f);
      const float ib = 1.0f / (zb > 1e-6f ? zb : 1e-6f);
      /* Mip level: the texel density at the row's middle (u, v there
       * and their derivatives across and down: S = u / w is a plane,
       * so du/dx = (dS/dx - u dz/dx) / z, z = 1/w), the larger way. */
      const float zm = 0.5f * (za + zb);
      const float im = 1.0f / (zm > 1e-6f ? zm : 1e-6f);
      const float oxm = 0.5f * (oxa + oxb);
      const float um = (s0 + gsx * oxm + gsy * oy) * im;
      const float vm = (t0 + gtx * oxm + gty * oy) * im;
      const float dux = (gsx * (float)SUBPIX - um * dzdx) * im;
      const float dvx = (gtx * (float)SUBPIX - vm * dzdx) * im;
      const float duy = (gsy * (float)SUBPIX - um * dzdy) * im;
      const float dvy = (gty * (float)SUBPIX - vm * dzdy) * im;
      const float rx = dux * dux + dvx * dvx, ry = duy * duy + dvy * dvy;
      const int lvl = mip_level(rx > ry ? rx : ry, py, stx->nlev);
      unsigned lw = stx->wlog2 - (unsigned)lvl, lh = stx->hlog2 - (unsigned)lvl;
      if (lvl > 0 && lvl == stx->nlev - 1) lw = lh = 1; /* 2x2: the average */
      const unsigned nb = stx->wlog2 + stx->hlog2 + 1u;
      const uint8_t *texels =
          stx->texels + ((1u << nb) - (1u << (nb - 2u * (unsigned)lvl))) / 3u;
      const float one = k_uv_one[lvl];
      const float ua = (s0 + gsx * oxa + gsy * oy) * ia * one;
      const float va = (t0 + gtx * oxa + gty * oy) * ia * one;
      const float ub = (s0 + gsx * oxb + gsy * oy) * ib * one;
      const float vb = (t0 + gtx * oxb + gty * oy) * ib * one;
      const float kn = n > 1 ? 1.0f / (float)(n - 1) : 0.0f;
      const int32_t iu = (int32_t)floorf(ua + 0.5f), iv = (int32_t)floorf(va + 0.5f);
      const int32_t du = (int32_t)floorf((ub - ua) * kn + 0.5f);
      const int32_t dv = (int32_t)floorf((vb - va) * kn + 0.5f);
      t_written += tex_row(&s_band_z[off + px], &s_band_px[off + px], n, za,
                           dzdx, (uint32_t)iu, (uint32_t)du, (uint32_t)iv,
                           (uint32_t)dv, texels, tpal, lw, lh);
      s_stats.t_level_sum += (uint32_t)lvl;
      s_stats.t_rows++;
      s_stats.t_scanned += (uint32_t)n;
      covered += (uint32_t)n;
      scanned += (uint32_t)n;
    } else if (k0 <= k1 && sh->add) {
      const int off = (py - band_y0) * FB_W, px = px0 + k0, n = k1 - k0 + 1;
      s_stats.s_written += add_row(&s_band_z[off + px], &s_band_px[off + px],
                                   n, zrow + dzdx * (float)k0, dzdx, akr, akg,
                                   akb);
      s_stats.s_rows++;
      s_stats.s_scanned += (uint32_t)n;
    } else if (k0 <= k1 && sh->shade) {
      const int off = (py - band_y0) * FB_W, px = px0 + k0, n = k1 - k0 + 1;
      s_stats.s_written += shade_row(&s_band_z[off + px], &s_band_px[off + px],
                                     n, zrow + dzdx * (float)k0, dzdx, dbias,
                                     skr, skg, skb);
      s_stats.s_rows++;
      s_stats.s_scanned += (uint32_t)n;
    } else if (k0 <= k1 && dec) {
      uint16_t *zline = &s_band_z[(py - band_y0) * FB_W];
      color_t *line = &s_band_px[(py - band_y0) * FB_W];
      const int px = px0 + k0;
      const float ox = (float)(px * SUBPIX + SUBPIX / 2 - x0);
      const float oy = (float)(py * SUBPIX + SUBPIX / 2 - y0);
      const float one = (float)(1 << UV_FRAC);
      const int32_t u = (int32_t)floorf((u0 + gux * ox + guy * oy) * one + 0.5f);
      const int32_t v = (int32_t)floorf((v0 + gvx * ox + gvy * oy) * one + 0.5f);
      /* v masked to its 16 bits (a surface's coordinates can pass them:
       * the field wraps at 2^(16 - UV_FRAC) texels, a whole number of
       * textures). */
      const uint32_t uv = ((uint32_t)u << 16) + ((uint32_t)v & 0xFFFFu);
      const int n = k1 - k0 + 1;
      const float z = zrow + dzdx * (float)k0;
      if (dec->darken == 3) {
        const uint32_t w = decal_row_shade(zline + px, line + px, n, z, dzdx,
                                           uv, duv, dec, dbias);
        s_stats.d_written += w;
        s_stats.d_darkened += w;
      } else if (dec->darken == 2) {
        s_stats.d_written += decal_row_reflect(zline + px, line + px, n, z,
                                               dzdx, uv, duv, dec, dbias, px,
                                               py);
      } else if (dec->darken) {
        const uint32_t w = decal_row_darken(zline + px, line + px, n, z, dzdx,
                                            uv, duv, dec, dbias);
        s_stats.d_written += w;
        s_stats.d_darkened += w;
      } else {
        s_stats.d_written += decal_row_paint(zline + px, line + px, n, z,
                                             dzdx, uv, duv, dec, dbias);
      }
      s_stats.d_rows++;
      s_stats.d_scanned += (uint32_t)n;
    } else if (k0 <= k1) {
      uint16_t *zline = &s_band_z[(py - band_y0) * FB_W];
      color_t *line = &s_band_px[(py - band_y0) * FB_W];
      float z = zrow + dzdx * (float)k0;
      if (sh->dithered) {
        written += flat_row_dither(zline, line, px0 + k0, px0 + k1, py, z,
                                   dzdx, sh, fog ? &fm : NULL, &lvl, &c, &kp,
                                   &fogged);
      } else if (fog) {
        const uint8_t *bay = bayer_row(py);
        /* The current level's bounds in registers: a pixel in the same
         * level (most) costs two compares. */
        float t_hi = fog_t[lvl], t_lo = fog_t[lvl + 1];
        for (int px = px0 + k0; px <= px0 + k1; px++) {
          const float zc = z < zmax ? z : zmax;
          int d = (int)(zc * depth_scale);
          if (d < 1) d = 1;
          if (d > zline[px]) {
            if (zc <= t_lo || zc > t_hi) {
              lvl = fog_walk(fog_t, zc, lvl);
              s_stats.fog_changes++;
              t_hi = fog_t[lvl];
              t_lo = fog_t[lvl + 1];
              c = fog_mix(&fm, s_fog_map[lvl]);
              kp = s_fog_keep[lvl];
            }
            /* the fog's end (fog_gap): dithered out */
            if (kp >= R_DITHER_ALL || bay[px & 3] < kp) {
              zline[px] = (uint16_t)d;
              written++;
              line[px] = zc > 0.0f ? c : solid;
              fogged++;
            }
          }
          z += dzdx;
        }
      } else {
        for (int px = px0 + k0; px <= px0 + k1; px++) {
          const float zc = z < zmax ? z : zmax;
          int d = (int)(zc * depth_scale);
          if (d < 1) d = 1;
          if (d > zline[px]) {
            zline[px] = (uint16_t)d;
            written++;
            line[px] = solid;
          }
          z += dzdx;
        }
      }
      covered += (uint32_t)(k1 - k0 + 1);
      scanned += (uint32_t)(k1 - k0 + 1);
      flat_rows++;
    }
    row0 += sB0;
    row1 += sB1;
    row2 += sB2;
    zrow += dzdy;
  }
  s_stats.pixels_covered += covered;
  s_stats.px_written += written + t_written;
  s_stats.t_written += t_written;
  s_stats.px_scanned += scanned;
  s_stats.px_fog += fogged;
  s_stats.rows += flat_rows;
}

static int32_t snap(float v) { return (int32_t)floorf(v * SUBPIX + 0.5f); }

/* Set while r_draw queues a shadow overlay's triangles (and with
 * s_queue_add, r_draw_glow's). */
static bool s_queue_shade, s_queue_add, s_queue_near;

static void sky_begin(void);
static void flares_band(int y0, int y1);
/* Lens flares (r_flare) for this frame, added after everything else. */
typedef struct {
  int16_t x, y, r;
  color_t add;
} flare_t;
static flare_t s_flares[R_MAX_FLARES];
static int s_n_flares;
/* The sun's disc seen this frame: of s_sun_samples points (its middle
 * and 4 round its rim) s_sun_seen were sky; r_sun_visible: the last
 * whole frame's share. */
static int s_sun_seen, s_sun_samples;
static float s_sun_vis_last;

static void sun_sample_band(int y0, int y1);
static color_t mix565(color_t a, color_t b, int w /* 0..256 */);

/* Queue a screen triangle for r_render. Triangles that would fill nothing
 * (zero area, off screen) are not queued. tex: a textured one, col[0] its
 * index in s_ttris (else its kind is from its colours). Returns whether
 * it was queued. */
static bool queue_triangle_k(const int32_t X[3], const int32_t Y[3],
                             const float iw[3], const color_t col[3],
                             bool fog, bool tex) {
  int64_t area = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0]) -
                 (int64_t)(Y[1] - Y[0]) * (X[2] - X[0]);
  int px0, px1, py0, py1;
  if (area == 0 || !pixel_bounds(X, Y, &px0, &px1, &py0, &py1)) return false;
  if (s_n_tris >= R_MAX_TRIS) {
    s_stats.tris_dropped++;
    return false;
  }
  stri_t *t = &s_tris[s_n_tris];
  for (int i = 0; i < 3; i++) {
    t->x[i] = (int16_t)X[i];
    t->y[i] = (int16_t)Y[i];
    t->iw[i] = iw[i];
  }
  t->color[0] = col[0];
  t->color[1] = col[1];
  t->color[2] = col[2];
  /* bit 0: fogged; bit 1: a near shadow overlay (shade_t.near); bits
   * 2-7: r_set_dither's (DITHER_NONE: none) */
  t->fog = (uint8_t)(fog | (s_queue_shade && s_queue_near ? 2 : 0) |
                     (s_dither << 2));
  if (tex) {
    t->kind = TK_TEX;
  } else if (s_queue_shade) {
    t->kind = s_queue_add ? TK_ADD : TK_SHADE;
    s_stats.s_queued++;
  } else {
    t->kind = col[0] != col[1] || col[0] != col[2] ? TK_GOURAUD : TK_FLAT;
    if (t->kind == TK_GOURAUD) s_stats.g_queued++;
  }
  s_tri_y0[s_n_tris] = (uint8_t)py0;
  s_n_tris++;
  s_stats.tris_queued++;
  return true;
}

static void queue_triangle(const int32_t X[3], const int32_t Y[3],
                           const float iw[3], const color_t col[3], bool fog) {
  queue_triangle_k(X, Y, iw, col, fog, false);
}

/* -------------------------------------------------------------- clipping */

#define MAX_POLY 12 /* 5 (a slab of a triangle) + one per clip plane */

/* Clip a convex polygon against one plane. The crossing point is always
 * interpolated from the inside vertex to the outside one, so two triangles
 * sharing an edge get bit-identical crossing points. */
static int clip_poly(const vec4_t *in, int n, vec4_t *out, int bit) {
  int m = 0;
  for (int i = 0; i < n; i++) {
    const vec4_t *a = &in[(i + n - 1) % n]; /* previous */
    const vec4_t *b = &in[i];               /* current */
    float da = plane_dist(a, bit), db = plane_dist(b, bit);
    bool ain = da >= 0.0f, bin = db >= 0.0f;
    if (ain != bin) {
      const vec4_t *p = ain ? a : b, *q = ain ? b : a; /* inside, outside */
      float dp = ain ? da : db, dq = ain ? db : da;
      float t = dp / (dp - dq);
      vec4_t v = {p->x + (q->x - p->x) * t, p->y + (q->y - p->y) * t,
                  p->z + (q->z - p->z) * t, p->w + (q->w - p->w) * t};
      out[m++] = v;
    }
    if (bin) out[m++] = *b;
  }
  return m;
}

/* clip_poly for a Gouraud triangle: the same positions, plus colour
 * channels (r, g, b as floats) interpolated alongside. */
static int clip_poly_rgb(const vec4_t *in, const float (*cin)[3], int n,
                         vec4_t *out, float (*cout)[3], int bit) {
  int m = 0;
  for (int i = 0; i < n; i++) {
    int ia = (i + n - 1) % n;
    const vec4_t *a = &in[ia], *b = &in[i];
    float da = plane_dist(a, bit), db = plane_dist(b, bit);
    bool ain = da >= 0.0f, bin = db >= 0.0f;
    if (ain != bin) {
      const vec4_t *p = ain ? a : b, *q = ain ? b : a;
      const float *cp = cin[ain ? ia : i], *cq = cin[ain ? i : ia];
      float dp = ain ? da : db, dq = ain ? db : da;
      float t = dp / (dp - dq);
      vec4_t v = {p->x + (q->x - p->x) * t, p->y + (q->y - p->y) * t,
                  p->z + (q->z - p->z) * t, p->w + (q->w - p->w) * t};
      for (int k = 0; k < 3; k++) cout[m][k] = cp[k] + (cq[k] - cp[k]) * t;
      out[m++] = v;
    }
    if (bin) {
      for (int k = 0; k < 3; k++) cout[m][k] = cin[i][k];
      out[m++] = *b;
    }
  }
  return m;
}

static color_t pack_rgb(const float c[3]) {
  int r = (int)(c[0] + 0.5f), g = (int)(c[1] + 0.5f), b = (int)(c[2] + 0.5f);
  if (r > 31) r = 31;
  if (g > 63) g = 63;
  if (b > 31) b = 31;
  return (color_t)((r << 11) | (g << 5) | b);
}

/* Clip, project and fill one triangle (clip-space corners v0..v2 with
 * their outcodes) with lit corner colours lit[3] (all equal: flat).
 * Returns true if anything reached the fill stage. */
static bool draw_clipped_v(const vec4_t *v0, const vec4_t *v1,
                           const vec4_t *v2, uint8_t c0, uint8_t c1,
                           uint8_t c2, const color_t lit[3]) {
  if (c0 & c1 & c2) return false; /* all outside one plane */

  vec4_t buf_a[MAX_POLY], buf_b[MAX_POLY];
  vec4_t *poly = buf_a, *tmp = buf_b;
  int n = 3;
  poly[0] = *v0;
  poly[1] = *v1;
  poly[2] = *v2;
  uint8_t any = c0 | c1 | c2;
  bool gouraud = lit[0] != lit[1] || lit[0] != lit[2];
  color_t avg[3];
  if (gouraud) {
    /* Shading LOD: a triangle wholly beyond R_GOURAUD_FAR is drawn flat
     * in its corners' average (it's small on screen there). */
    const float w0 = poly[0].w, w1 = poly[1].w, w2 = poly[2].w;
    const float wmin = w0 < w1 ? (w0 < w2 ? w0 : w2) : (w1 < w2 ? w1 : w2);
    if (wmin > R_GOURAUD_FAR) {
      int r = 0, g = 0, b = 0;
      for (int k = 0; k < 3; k++) {
        int cr, cg, cb;
        unpack(lit[k], &cr, &cg, &cb);
        r += cr;
        g += cg;
        b += cb;
      }
      avg[0] = avg[1] = avg[2] =
          (color_t)((((r + 1) / 3) << 11) | (((g + 1) / 3) << 5) | ((b + 1) / 3));
      lit = avg;
      gouraud = false;
      s_stats.g_far++;
    }
  }
  float cbuf_a[MAX_POLY][3], cbuf_b[MAX_POLY][3];
  float(*cpoly)[3] = cbuf_a, (*ctmp)[3] = cbuf_b;
  if (gouraud) {
    for (int k = 0; k < 3; k++) {
      int r, g, b;
      unpack(lit[k], &r, &g, &b);
      cpoly[k][0] = (float)r;
      cpoly[k][1] = (float)g;
      cpoly[k][2] = (float)b;
    }
  }
  for (int bit = CLIP_NEAR; bit <= CLIP_TOP && n >= 3; bit <<= 1) {
    if (!(any & bit)) continue;
    if (gouraud) {
      n = clip_poly_rgb(poly, (const float(*)[3])cpoly, n, tmp, ctmp, bit);
      float(*ct)[3] = cpoly;
      cpoly = ctmp;
      ctmp = ct;
    } else {
      n = clip_poly(poly, n, tmp, bit);
    }
    vec4_t *t = poly;
    poly = tmp;
    tmp = t;
  }
  if (n < 3) return false;
  /* Corner colours of the clipped polygon (clipped corners are new). */
  color_t PC[MAX_POLY];
  for (int i = 0; i < n; i++)
    PC[i] = !gouraud ? lit[0] : (any ? pack_rgb(cpoly[i]) : lit[i]);

  int32_t X[MAX_POLY], Y[MAX_POLY];
  float IW[MAX_POLY];
  float wmax = 0.0f;
  for (int i = 0; i < n; i++) {
    float w = poly[i].w;
    if (w < s_cam.near) w = s_cam.near; /* rounding at the near plane */
    float iw = 1.0f / w;
    X[i] = snap((poly[i].x * iw + 1.0f) * (0.5f * FB_W));
    Y[i] = snap((1.0f - poly[i].y * iw) * (0.5f * FB_H));
    IW[i] = iw;
    if (w > wmax) wmax = w;
  }

  bool fog = wmax > s_cam.fog_start;

  /* Fan out from vertex 0. Front faces are counter-clockwise in the world and
   * stay so here; fill_triangle accepts either winding. */
  for (int i = 1; i + 1 < n; i++) {
    int32_t tx[3] = {X[0], X[i], X[i + 1]};
    int32_t ty[3] = {Y[0], Y[i], Y[i + 1]};
    float tz[3] = {IW[0], IW[i], IW[i + 1]};
    color_t tc[3] = {PC[0], PC[i], PC[i + 1]};
    queue_triangle(tx, ty, tz, tc, fog);
  }
  return true;
}

static bool draw_clipped(const uint16_t idx[3], const color_t lit[3]) {
  return draw_clipped_v(&s_clip[idx[0]], &s_clip[idx[1]], &s_clip[idx[2]],
                        s_outcode[idx[0]], s_outcode[idx[1]],
                        s_outcode[idx[2]], lit);
}

/* ------------------------------------------------------ textured surfaces */

/* A clip-space corner with its texture coordinates (texels). */
typedef struct {
  vec4_t p;
  float u, v;
} tvert_t;

/* The cut planes: view depths tex_far / R_TEX_SLAB^k down to the near
 * plane, nearest first (r_begin). */
#define TEX_PLANES_MAX 24
static float s_tex_planes[TEX_PLANES_MAX];
static int s_n_tex_planes;

/* A fixed order of clip-space points, so both triangles sharing an edge
 * work its cut out from the same end (bit-identical points). */
static bool v4_less(const vec4_t *a, const vec4_t *b) {
  if (a->w != b->w) return a->w < b->w;
  if (a->x != b->x) return a->x < b->x;
  if (a->y != b->y) return a->y < b->y;
  return a->z < b->z;
}

/* Where edge a-b crosses the plane w = wk (its ends on either side). */
static tvert_t slab_cross(const tvert_t *a, const tvert_t *b, float wk) {
  const tvert_t *p = a, *q = b;
  if (v4_less(&b->p, &a->p)) {
    p = b;
    q = a;
  }
  const float t = (wk - p->p.w) / (q->p.w - p->p.w);
  tvert_t m;
  m.p.x = p->p.x + (q->p.x - p->p.x) * t;
  m.p.y = p->p.y + (q->p.y - p->p.y) * t;
  m.p.z = p->p.z + (q->p.z - p->p.z) * t;
  m.p.w = p->p.w + (q->p.w - p->p.w) * t;
  m.u = p->u + (q->u - p->u) * t;
  m.v = p->v + (q->v - p->v) * t;
  return m;
}

/* A convex piece (n corners) of a textured triangle: clip, project and
 * queue its screen triangles, textured (coordinates moved by whole
 * textures to start near 0, in 1/UVT_ONE texel; flat in `flat` once the
 * side array is full) if `tex`, else flat. */
static void draw_piece(const tvert_t *v, int n, bool textured, uint8_t tex,
                       uint8_t shade, color_t flat) {
  uint8_t all = 0xFF, any = 0;
  vec4_t buf_a[MAX_POLY], buf_b[MAX_POLY];
  float uv_a[MAX_POLY][3], uv_b[MAX_POLY][3];
  vec4_t *poly = buf_a, *tmp = buf_b;
  float(*uv)[3] = uv_a, (*uvt)[3] = uv_b;
  for (int i = 0; i < n; i++) {
    const uint8_t oc = outcode(&v[i].p);
    all &= oc;
    any |= oc;
    poly[i] = v[i].p;
    uv[i][0] = v[i].u;
    uv[i][1] = v[i].v;
    uv[i][2] = 0.0f;
  }
  if (all) return;
  for (int bit = CLIP_NEAR; bit <= CLIP_TOP && n >= 3; bit <<= 1) {
    if (!(any & bit)) continue;
    n = clip_poly_rgb(poly, (const float(*)[3])uv, n, tmp, uvt, bit);
    vec4_t *t = poly;
    poly = tmp;
    tmp = t;
    float(*ut)[3] = uv;
    uv = uvt;
    uvt = ut;
  }
  if (n < 3) return;
  int32_t X[MAX_POLY], Y[MAX_POLY];
  float IW[MAX_POLY];
  for (int i = 0; i < n; i++) {
    float w = poly[i].w;
    if (w < s_cam.near) w = s_cam.near;
    const float iw = 1.0f / w;
    X[i] = snap((poly[i].x * iw + 1.0f) * (0.5f * FB_W));
    Y[i] = snap((1.0f - poly[i].y * iw) * (0.5f * FB_H));
    IW[i] = iw;
  }
  const float size_u = (float)(1 << s_surftex[tex].wlog2),
              size_v = (float)(1 << s_surftex[tex].hlog2);
  const color_t flat3[3] = {flat, flat, flat};
  bool fog = false;
  if (!textured)
    for (int i = 0; i < n; i++) fog = fog || poly[i].w > s_cam.fog_start;
  for (int i = 1; i + 1 < n; i++) {
    const int k[3] = {0, i, i + 1};
    int32_t tx[3] = {X[0], X[i], X[i + 1]}, ty[3] = {Y[0], Y[i], Y[i + 1]};
    float tz[3] = {IW[0], IW[i], IW[i + 1]};
    if (!textured) {
      queue_triangle(tx, ty, tz, flat3, fog);
      continue;
    }
    if (s_n_ttris >= R_MAX_TEX_TRIS) {
      s_stats.t_flat++;
      queue_triangle(tx, ty, tz, flat3, false);
      continue;
    }
    float umin = uv[0][0], vmin = uv[0][1];
    for (int j = 1; j < 3; j++) {
      if (uv[k[j]][0] < umin) umin = uv[k[j]][0];
      if (uv[k[j]][1] < vmin) vmin = uv[k[j]][1];
    }
    const float su = floorf(umin / size_u) * size_u,
                sv = floorf(vmin / size_v) * size_v;
    ttri_t *tt = &s_ttris[s_n_ttris];
    bool fits = true;
    for (int j = 0; j < 3; j++) {
      const float fu = (uv[k[j]][0] - su) * UVT_ONE + 0.5f;
      const float fv = (uv[k[j]][1] - sv) * UVT_ONE + 0.5f;
      if (!(fu < 32767.0f && fv < 32767.0f)) fits = false;
      tt->u[j] = (int16_t)(fits ? fu : 0.0f);
      tt->v[j] = (int16_t)(fits ? fv : 0.0f);
    }
    if (!fits) { /* far too many texels across: flat */
      s_stats.t_flat++;
      queue_triangle(tx, ty, tz, flat3, false);
      continue;
    }
    tt->tex = tex;
    tt->shade = shade;
    const color_t idx[3] = {(color_t)s_n_ttris, flat, flat};
    if (queue_triangle_k(tx, ty, tz, idx, false, true)) {
      s_n_ttris++;
      s_stats.t_queued++;
    }
  }
}

/* A textured triangle (clip-space corners and texture coordinates) with
 * some part nearer than tex_far, cut by every plane w = s_tex_planes[k]
 * it crosses into slabs of even depth ratio (on the ground: bands across
 * the screen, so hardly more rows), each drawn as a convex piece:
 * textured if it's nearer than tex_far, else flat. Every textured
 * triangle is cut by the same planes, at points worked out alike
 * (slab_cross), so neighbours meet without cracks. */
static void draw_textured(const tvert_t tri[3], uint8_t tex, uint8_t shade,
                          color_t flat) {
  tvert_t rest_a[MAX_POLY], rest_b[MAX_POLY], lo[MAX_POLY];
  tvert_t *rest = rest_a, *next = rest_b;
  int n = 3;
  float wmin = tri[0].p.w, wmax = wmin;
  for (int i = 0; i < 3; i++) {
    rest[i] = tri[i];
    if (tri[i].p.w < wmin) wmin = tri[i].p.w;
    if (tri[i].p.w > wmax) wmax = tri[i].p.w;
  }
  s_stats.t_src++;
  /* Planes run from tex_far (k = 0) nearer; take the far side off at
   * each, nearest first, so `rest` is what's beyond. */
  int k = s_n_tex_planes - 1;
  while (k >= 0 && s_tex_planes[k] <= wmin) k--;
  bool cut_room = s_n_tris + 64 < R_MAX_TRIS;
  for (; k >= 0 && n >= 3; k--) {
    const float wk = s_tex_planes[k];
    if (wk >= wmax) break;
    if (!cut_room && k > 0) continue; /* queue nearly full: tex_far only */
    int nl = 0, nn = 0;
    for (int i = 0; i < n; i++) {
      const tvert_t *a = &rest[(i + n - 1) % n], *b = &rest[i];
      const float da = a->p.w - wk, db = b->p.w - wk;
      if ((da < 0.0f && db > 0.0f) || (da > 0.0f && db < 0.0f)) {
        const tvert_t m = slab_cross(a, b, wk);
        lo[nl++] = m;
        next[nn++] = m;
      }
      if (db <= 0.0f) lo[nl++] = *b;
      if (db >= 0.0f) next[nn++] = *b;
    }
    if (nl >= 3) {
      s_stats.t_pieces++;
      draw_piece(lo, nl, true, tex, shade, flat);
    }
    tvert_t *t = rest;
    rest = next;
    next = t;
    n = nn;
  }
  if (n >= 3) {
    s_stats.t_pieces++;
    /* What's left: nearer than tex_far if no plane was left to cut. */
    float wm = rest[0].p.w;
    for (int i = 1; i < n; i++)
      if (rest[i].p.w > wm) wm = rest[i].p.w;
    draw_piece(rest, n, wm <= s_tex_far * 1.0001f, tex, shade, flat);
  }
}

/* ------------------------------------------------------------ public API */

void r_begin(const r_camera_t *cam) {
  s_begun = true;
  s_cam = *cam;
  s_n_flares = 0;
  s_sun_seen = 0;
  s_sun_samples = 0;
  s_n_tris = 0;
  s_n_decals = 0;
  s_n_dtris = 0;
  s_n_ttris = 0;
  memset(&s_stats, 0, sizeof s_stats);
  s_light_vis = 1.0f;
  s_tex_far = s_n_surftex > 0 && cam->tex_far > 0.0f
                  ? (cam->tex_far < cam->fog_start ? cam->tex_far
                                                   : cam->fog_start)
                  : 0.0f;
  s_lod_dither = cam->tex_dither != 0;
  s_lod_bias2 = 2.0f * cam->tex_lod_bias + (s_lod_dither ? 0.0f : 1.0f);
  s_n_tex_planes = 0;
  for (float w = s_tex_far; w > cam->near && s_n_tex_planes < TEX_PLANES_MAX;
       w /= s_tex_slab)
    s_tex_planes[s_n_tex_planes++] = w;

  const float aspect = (float)FB_W / (float)FB_H;
  float fovy = DEG2RAD(cam->fovy_deg);
  s_rolled = cam->up.x != 0.0f || cam->up.z != 0.0f || cam->up.y < 0.0f;
  s_view = m4_look_at(cam->eye, cam->target,
                      s_rolled ? cam->up : v3(0.0f, 1.0f, 0.0f));
  mat4_t proj = m4_perspective(fovy, aspect, cam->near, cam->fog_end);
  s_vp = m4_mul(&proj, &s_view);
  s_tan_y = m_sinf(fovy * 0.5f) / m_cosf(fovy * 0.5f);
  s_tan_x = s_tan_y * aspect;
  s_side_nx = m_sqrtf(1.0f + s_tan_x * s_tan_x);
  s_side_ny = m_sqrtf(1.0f + s_tan_y * s_tan_y);
  s_to_light = v3_scale(v3_normalize(cam->light_dir), -1.0f);
  s_depth_scale = 65535.0f * cam->near;
  s_zmax = 1.0f / cam->near;
  s_fog_k = (float)FOG_LEVELS / (cam->fog_end - cam->fog_start);
  s_dither = DITHER_NONE;
  s_dither_phase = cam->dither_phase;
  s_sky = NULL;
  {
    /* Without a gap, level i blends i / 31 of the way to the sky. With
     * one, the levels before the last R_FOG_DITHER_LEVELS climb to
     * (1 - gap) of the way, then hold while the pixels dither out: 12,
     * 8, 4, 0 of 16 kept for 4 levels. */
    const float gap = cam->fog_gap > 0.0f ? cam->fog_gap : 0.0f;
    const int last = FOG_LEVELS - 1 - R_FOG_DITHER_LEVELS; /* top blend */
    for (int i = 0; i < FOG_LEVELS; i++) {
      if (gap <= 0.0f) {
        s_fog_map[i] = (uint8_t)i;
        s_fog_keep[i] = R_DITHER_ALL;
        continue;
      }
      const float f = (i < last ? (float)i / (float)last : 1.0f) * (1.0f - gap);
      s_fog_map[i] = (uint8_t)(f * (float)(FOG_LEVELS - 1) + 0.5f);
      const int k = i - last; /* 1 .. R_FOG_DITHER_LEVELS past it */
      s_fog_keep[i] = (uint8_t)(k <= 0 ? R_DITHER_ALL
                                       : R_DITHER_ALL * (R_FOG_DITHER_LEVELS - k) /
                                             R_FOG_DITHER_LEVELS);
    }
  }
  for (int i = 0; i < FOG_LEVELS; i++) {
    const int m = s_fog_map[i];
    s_fog_w[i] = (uint16_t)((m * 256 + (FOG_LEVELS - 1) / 2) / (FOG_LEVELS - 1));
  }
  unpack(cam->sky, &s_sky_r, &s_sky_g, &s_sky_b);
  fog_thresholds();
  /* No light colours given (zero): white light. */
  bool none = true;
  for (int c = 0; c < 3; c++)
    if (s_cam.amb_rgb[c] != 0.0f || s_cam.sun_rgb[c] != 0.0f) none = false;
  if (none)
    for (int c = 0; c < 3; c++) s_cam.amb_rgb[c] = s_cam.sun_rgb[c] = 1.0f;
  sky_begin();
}

/* True if the bounding sphere (world space) can't be seen. */
static bool sphere_outside(vec3_t center, float r) {
  vec4_t c = m4_mul_point(&s_view, center);
  float depth = -c.z;
  if (depth + r < s_cam.near || depth - r > s_cam.fog_end) return true;
  const float nx = s_side_nx, ny = s_side_ny;
  if ((c.x - s_tan_x * depth) / nx > r) return true;
  if ((-c.x - s_tan_x * depth) / nx > r) return true;
  if ((c.y - s_tan_y * depth) / ny > r) return true;
  if ((-c.y - s_tan_y * depth) / ny > r) return true;
  return false;
}

void r_set_light_vis(float vis) { s_light_vis = vis; }

void r_scale_light(float ka, float ks) {
  for (int c = 0; c < 3; c++) {
    s_cam.amb_rgb[c] *= ka;
    s_cam.sun_rgb[c] *= ks;
  }
}

/* ------------------------------------------------------------------- sky */

#define SKY_TOP_SIN 0.55f /* the gradient reaches sky_top this high up */

/* This frame's sky: the camera's forward and up (world y parts), the sun
 * on screen. */
static float s_fwd_y, s_up_y, s_right_y;
static bool s_sky_flat, s_sun_on;
static float s_sun_x, s_sun_y;

static bool s_glint_on;
static float s_glint_x, s_glint_y;

/* What a flat puddle at screen (px, py) mirrors: the sky at the row's
 * view elevation turned upward (the haze by px), over dark water by a
 * Fresnel term (more sky at a glancing view); and the sun's mirror image
 * on that row: its middle *gx and squared half-width *gr2 (0: none). */
static color_t sky_reflect(int px, int py, float *gx, float *gr2) {
  const float v = (1.0f - 2.0f * ((float)py + 0.5f) / (float)FB_H) * s_tan_y;
  const float e = (s_fwd_y + v * s_up_y) / m_sqrtf(1.0f + v * v);
  const float ae = e < 0.0f ? -e : e; /* the mirrored ray's elevation */
  float t = ae * (1.0f / SKY_TOP_SIN);
  if (t > 1.0f) t = 1.0f;
  t = t * (2.0f - t);
  int i = px / FOG_SEG_W;
  i = i < 0 ? 0 : i >= FOG_SEGS ? FOG_SEGS - 1 : i;
  const color_t sky = mix565(s_fog_seg[i], s_cam.sky_top, (int)(t * 256.0f));
  float g = 1.0f - ae;
  g = g * g;
  g = g * g; /* (1 - |e|)^4 */
  const float f = R_PUDDLE_F0 + (1.0f - R_PUDDLE_F0) * g;
  const color_t c = mix565(s_cam.puddle_water, sky, (int)(f * 256.0f));
  *gr2 = 0.0f;
  if (s_glint_on) {
    const float dy = (float)py + 0.5f - s_glint_y, R = s_cam.sun_disc_px * 1.6f;
    if (dy * dy < R * R) {
      *gx = s_glint_x;
      *gr2 = R * R - dy * dy;
    }
  }
  return c;
}

static void sky_begin(void) {
  /* s_view's rows are the camera's right, up and back in world space. */
  s_up_y = s_view.m[1][1];
  s_fwd_y = -s_view.m[2][1];
  s_right_y = s_view.m[0][1];
  s_sky_flat = s_cam.sky_top == s_cam.sky;
  s_sun_on = false;
  s_glint_on = false;
  s_fog_hazy = false;
  for (int i = 0; i < FOG_SEGS; i++) s_fog_seg[i] = s_cam.sky;
  if (s_sky_flat) return;
  const vec3_t d = s_to_light;
  const float vx = s_view.m[0][0] * d.x + s_view.m[0][1] * d.y + s_view.m[0][2] * d.z;
  const float vy = s_view.m[1][0] * d.x + s_view.m[1][1] * d.y + s_view.m[1][2] * d.z;
  const float vz = s_view.m[2][0] * d.x + s_view.m[2][1] * d.y + s_view.m[2][2] * d.z;
  /* Haze: per column, the cosine c between the sun and the column's ray
   * (both flattened onto the camera's horizontal plane), toward the
   * sun's colour by sun_haze_k c^6 (narrow: the sun's quarter). */
  const float sl = m_sqrtf(vx * vx + vz * vz);
  if (s_cam.sun_haze_k > 0.0f && sl > 1e-3f && !s_rolled) {
    for (int i = 0; i < FOG_SEGS; i++) {
      const float rx = (2.0f * ((float)i + 0.5f) / (float)FOG_SEGS - 1.0f) * s_tan_x;
      float c = (rx * vx - vz) / (sl * m_sqrtf(1.0f + rx * rx));
      if (c <= 0.0f) continue;
      c *= c;
      const int w = (int)(s_cam.sun_haze_k * c * c * c * 256.0f + 0.5f);
      if (w <= 0) continue;
      s_fog_seg[i] = mix565(s_cam.sky, s_cam.sun_haze, w);
      if (s_fog_seg[i] != s_cam.sky) s_fog_hazy = true;
    }
  }
  /* The sun mirrored in flat water: the same, below the horizon. */
  {
    const float my = -(s_view.m[1][0] * d.x - s_view.m[1][1] * d.y + s_view.m[1][2] * d.z);
    const float mx = s_view.m[0][0] * d.x - s_view.m[0][1] * d.y + s_view.m[0][2] * d.z;
    const float mz = s_view.m[2][0] * d.x - s_view.m[2][1] * d.y + s_view.m[2][2] * d.z;
    if (mz < -0.05f) {
      s_glint_x = (mx / -mz / s_tan_x + 1.0f) * (0.5f * FB_W);
      s_glint_y = (1.0f + my / -mz / s_tan_y) * (0.5f * FB_H);
      s_glint_on = true;
    }
  }
  if (vz >= -0.05f) return; /* behind */
  s_sun_x = (vx / -vz / s_tan_x + 1.0f) * (0.5f * FB_W);
  s_sun_y = (1.0f - vy / -vz / s_tan_y) * (0.5f * FB_H);
  s_sun_on = true;
}

static color_t mix565(color_t a, color_t b, int w /* 0..256 */) {
  int ar, ag, ab, br, bg, bb;
  unpack(a, &ar, &ag, &ab);
  unpack(b, &br, &bg, &bb);
  ar += ((br - ar) * w + 128) >> 8;
  ag += ((bg - ag) * w + 128) >> 8;
  ab += ((bb - ab) * w + 128) >> 8;
  return (color_t)((ar << 11) | (ag << 5) | ab);
}

/* How far row y's sky is from the horizon colour to the top's, 0..256. */
static int sky_row_w(int y) {
  if (s_sky_flat) return 0;
  /* The ray through the row's middle: forward + v tan_y up, |.| =
   * sqrt(1 + (v tan_y)^2). */
  const float v = (1.0f - 2.0f * ((float)y + 0.5f) / (float)FB_H) * s_tan_y;
  const float e = (s_fwd_y + v * s_up_y) / m_sqrtf(1.0f + v * v);
  float t = e * (1.0f / SKY_TOP_SIN);
  if (t <= 0.0f) return 0;
  if (t > 1.0f) t = 1.0f;
  t = t * (2.0f - t); /* eased: leaves the horizon quickly */
  return (int)(t * 256.0f + 0.5f);
}

/* Rolled: the gradient's weight at screen column h (-1 .. 1) of row y. */
static int sky_w_at(int y, float h) {
  const float v = (1.0f - 2.0f * ((float)y + 0.5f) / (float)FB_H) * s_tan_y;
  const float u = h * s_tan_x;
  const float e = (s_fwd_y + v * s_up_y + u * s_right_y) /
                  m_sqrtf(1.0f + v * v + u * u);
  float t = e * (1.0f / SKY_TOP_SIN);
  if (t <= 0.0f) return 0;
  if (t > 1.0f) t = 1.0f;
  t = t * (2.0f - t);
  return (int)(t * 256.0f + 0.5f);
}

/* Rolled: row y's gradient, from its weight at 8 columns, linear between
 * them. */
static void sky_row_rolled(color_t *row, int y) {
  enum { STEP = FB_W / 8 };
  int w0 = sky_w_at(y, -1.0f + 1.0f / (float)FB_W);
  for (int i = 0; i < 8; i++) {
    const int x0 = i * STEP;
    const int w1 = sky_w_at(y, -1.0f + 2.0f * ((float)(x0 + STEP) + 0.5f) / (float)FB_W);
    if (s_sky_flat || w0 == w1) {
      const color_t c = mix565(s_cam.sky, s_cam.sky_top, w0);
      for (int x = 0; x < STEP; x++) row[x0 + x] = c;
    } else {
      for (int x = 0; x < STEP; x++)
        row[x0 + x] = mix565(s_cam.sky, s_cam.sky_top, w0 + (w1 - w0) * x / STEP);
    }
    w0 = w1;
  }
}

color_t r_sky_row(int y) {
  return mix565(s_cam.sky, s_cam.sky_top, sky_row_w(y));
}

color_t r_sky_at(int x, int y) {
  int i = x / FOG_SEG_W;
  i = i < 0 ? 0 : i >= FOG_SEGS ? FOG_SEGS - 1 : i;
  return mix565(s_fog_seg[i], s_cam.sky_top, sky_row_w(y));
}

color_t r_fog_at(int x) {
  const int f = x - FOG_SEG_W / 2; /* from the first column's middle */
  if (f <= 0) return s_fog_seg[0];
  const int i = f / FOG_SEG_W;
  if (i >= FOG_SEGS - 1) return s_fog_seg[FOG_SEGS - 1];
  return mix565(s_fog_seg[i], s_fog_seg[i + 1],
                (f - i * FOG_SEG_W) * 256 / FOG_SEG_W);
}

void r_flare(float x, float y, float r, color_t add) {
  if (s_n_flares >= R_MAX_FLARES || r < 1.0f || !add) return;
  if (x + r < 0.0f || x - r >= FB_W || y + r < 0.0f || y - r >= FB_H) return;
  flare_t *f = &s_flares[s_n_flares++];
  f->x = (int16_t)x;
  f->y = (int16_t)y;
  f->r = (int16_t)(r + 0.5f);
  f->add = add;
}

/* Each flare on rows y0 .. y1: its light added, saturating, the inner
 * half at full strength and the outer half at half. */
static void flares_band(int y0, int y1) {
  for (int i = 0; i < s_n_flares; i++) {
    const flare_t *f = &s_flares[i];
    int r0 = f->y - f->r, r1 = f->y + f->r;
    if (r0 < y0) r0 = y0;
    if (r1 > y1) r1 = y1;
    int ar, ag, ab;
    unpack(f->add, &ar, &ag, &ab);
    const int R2 = f->r * f->r, H2 = R2 / 4;
    for (int y = r0; y <= r1; y++) {
      const int dy = y - f->y;
      if (dy * dy > R2) continue;
      const int hw = (int)m_sqrtf((float)(R2 - dy * dy));
      int x0 = f->x - hw, x1 = f->x + hw;
      if (x0 < 0) x0 = 0;
      if (x1 > FB_W - 1) x1 = FB_W - 1;
      color_t *row = &s_band_px[(y - y0) * FB_W];
      for (int x = x0; x <= x1; x++) {
        const int dx = x - f->x;
        const int sh = dx * dx + dy * dy <= H2 ? 0 : 1;
        const uint32_t c = row[x];
        uint32_t r = (c >> 11) + (uint32_t)(ar >> sh),
                 g = ((c >> 5) & 63u) + (uint32_t)(ag >> sh),
                 b = (c & 31u) + (uint32_t)(ab >> sh);
        row[x] = (color_t)(((r > 31u ? 31u : r) << 11) |
                           ((g > 63u ? 63u : g) << 5) | (b > 31u ? 31u : b));
      }
      s_stats.s_rows++;
      s_stats.s_written += (uint32_t)(x1 - x0 + 1);
    }
  }
}

/* The sun's disc against what's drawn in rows y0 .. y1 (z 0: sky). */
static void sun_sample_band(int y0, int y1) {
  const float R = s_cam.sun_disc_px;
  static const float k_off[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  for (int i = 0; s_sun_on && i < 5; i++) {
    const int x = (int)(s_sun_x + k_off[i][0] * R),
              y = (int)(s_sun_y + k_off[i][1] * R);
    if (y < y0 || y > y1) continue;
    s_sun_samples++;
    if (x < 0 || x >= FB_W) continue; /* off screen: counts as hidden */
    s_sun_seen += s_band_z[(y - y0) * FB_W + x] == 0 &&
                  !(s_sky && (y >= s_sky->top[x] || y >= s_sky->top2[x]));
  }
  if (y1 == FB_H - 1)
    s_sun_vis_last = s_sun_samples ? (float)s_sun_seen / 5.0f : 0.0f;
}

float r_sun_visible(void) { return s_sun_vis_last; }

bool r_sun_screen(float *sx, float *sy) {
  *sx = s_sun_x;
  *sy = s_sun_y;
  return s_sun_on;
}

/* The skyline (r_set_skyline) over row y of the band: below each
 * column's top rows, its layers' colours. */
static int s_sky_min, s_sky_max; /* the skyline's rows: from its highest
                                    top, and where every column is ground */
static void skyline_row(color_t *row, int y) {
  const r_skyline_t *sl = s_sky;
  if (y >= s_sky_max) {
    memcpy(row, sl->col3, sizeof sl->col3);
    return;
  }
  s_stats.sky_line_px += FB_W;
  for (int x = 0; x < FB_W; x++) {
    if (y >= sl->base[x]) row[x] = sl->col3[x];
    else if (y >= sl->top[x]) row[x] = sl->col[x];
    else if (y >= sl->top2[x]) row[x] = sl->col2[x];
  }
}

/* Clears a band's colour rows y0 .. y0 + rows - 1 to the sky. */
static void sky_clear(int y0, int rows) {
  if (s_sky && y0 == 0) { /* once a frame: the skyline's extent */
    s_sky_min = FB_H;
    s_sky_max = 0;
    for (int x = 0; x < FB_W; x++) {
      const int t = s_sky->top[x], t2 = s_sky->top2[x], b = s_sky->base[x];
      const int lo = t < t2 ? t : t2;
      if (lo < s_sky_min) s_sky_min = lo;
      if (b > s_sky_max) s_sky_max = b;
    }
  }
  for (int r = 0; r < rows; r++) {
    const int y = y0 + r;
    color_t *row = &s_band_px[r * FB_W];
    if (s_sky && y >= s_sky_max) { /* all skyline: no sky to work out */
      skyline_row(row, y);
      continue;
    }
    const int w = s_rolled ? 0 : sky_row_w(y);
    if (s_rolled) {
      sky_row_rolled(row, y);
    } else if (s_fog_hazy && w < 256) {
      /* Linear between the columns' middles (8.8 fixed point per
       * channel), flat past the first and last; a plain fill where
       * neighbours agree. */
      color_t prev = mix565(s_fog_seg[0], s_cam.sky_top, w);
      for (int x = 0; x < FOG_SEG_W / 2; x++) row[x] = prev;
      for (int i = 0; i < FOG_SEGS - 1; i++) {
        const color_t next = mix565(s_fog_seg[i + 1], s_cam.sky_top, w);
        color_t *p = &row[i * FOG_SEG_W + FOG_SEG_W / 2];
        if (next == prev) {
          for (int x = 0; x < FOG_SEG_W; x++) p[x] = prev;
        } else {
          int r0, g0, b0, r1, g1, b1;
          unpack(prev, &r0, &g0, &b0);
          unpack(next, &r1, &g1, &b1);
          /* in steps of 2 px (from the step's middle) */
          const int dr = ((r1 - r0) << 9) / FOG_SEG_W,
                    dg = ((g1 - g0) << 9) / FOG_SEG_W,
                    db = ((b1 - b0) << 9) / FOG_SEG_W;
          int r = (r0 << 8) + dr / 4, g = (g0 << 8) + dg / 4, b = (b0 << 8) + db / 4;
          for (int x = 0; x < FOG_SEG_W; x += 2, r += dr, g += dg, b += db)
            p[x] = p[x + 1] =
                (color_t)((((r + 128) >> 8) << 11) | (((g + 128) >> 8) << 5) |
                          ((b + 128) >> 8));
          s_stats.sky_haze_px += FOG_SEG_W / 2;
        }
        prev = next;
      }
      for (int x = FB_W - FOG_SEG_W / 2; x < FB_W; x++) row[x] = prev;
    } else {
      const color_t c = mix565(s_cam.sky, s_cam.sky_top, w);
      for (int x = 0; x < FB_W; x++) row[x] = c;
    }
    if (!s_sun_on) {
      if (s_sky && y >= s_sky_min) skyline_row(row, y);
      continue;
    }
    /* The sun's glow and disc on this row. */
    const float dy = (float)y + 0.5f - s_sun_y, R = s_cam.sun_glow_px;
    if (dy * dy >= R * R) {
      if (s_sky && y >= s_sky_min) skyline_row(row, y);
      continue;
    }
    const float hw = m_sqrtf(R * R - dy * dy);
    int x0 = (int)(s_sun_x - hw), x1 = (int)(s_sun_x + hw);
    if (x0 < 0) x0 = 0;
    if (x1 > FB_W - 1) x1 = FB_W - 1;
    if (x0 > x1) {
      if (s_sky && y >= s_sky_min) skyline_row(row, y);
      continue;
    }
    const float rd2 = s_cam.sun_disc_px * s_cam.sun_disc_px;
    for (int x = x0; x <= x1; x++) {
      const float dx = (float)x + 0.5f - s_sun_x, d2 = dx * dx + dy * dy;
      if (d2 <= rd2) {
        row[x] = s_cam.sun_disc;
      } else if (d2 < R * R) {
        const float k = 1.0f - m_sqrtf(d2) / R;
        row[x] = mix565(row[x], s_cam.sun_glow, (int)(k * k * 256.0f));
      }
    }
    s_stats.sky_sun_px += (uint32_t)(x1 - x0 + 1);
    if (s_sky && y >= s_sky_min) skyline_row(row, y);
  }
}

void r_debug_tex_slab(float ratio) { s_tex_slab = ratio; }
void r_debug_tex_mark(bool on) { s_tex_mark = on; }

void r_set_surface_textures(const r_surftex_t *tex, int n) {
  s_surftex = tex;
  s_n_surftex = tex ? n : 0;
}

void r_set_skyline(const r_skyline_t *sl) { s_sky = s_rolled ? NULL : sl; }
bool r_rolled(void) { return s_rolled; }

void r_set_dither(int keep, bool flip) {
  if (keep < 0) keep = 0;
  if (keep > R_DITHER_ALL) keep = R_DITHER_ALL;
  s_dither = (uint8_t)(keep == R_DITHER_ALL && !flip ? DITHER_NONE
                                                      : keep | (flip ? 32 : 0));
}

bool r_sphere_visible(vec3_t center, float radius) {
  return s_begun && !sphere_outside(center, radius);
}

bool r_sphere_past_haze(vec3_t center, float radius, bool any) {
  if (!s_begun || s_cam.fog_gap <= 0.0f) return false;
  const float depth = -m4_mul_point(&s_view, center).z;
  const float from = s_cam.fog_start + (s_cam.fog_end - s_cam.fog_start) *
                                           (float)(FOG_LEVELS - R_FOG_DITHER_LEVELS) /
                                           (float)FOG_LEVELS;
  return (any ? depth + radius : depth - radius) > from;
}

void r_draw(const mesh_t *mesh, const mat4_t *model) {
  r_draw_night(mesh, model, NULL);
}

void r_draw_night(const mesh_t *mesh, const mat4_t *model,
                  const mesh_night_t *night) {
  if (!s_begun || mesh->n_verts > R_MAX_VERTS) return;
  if (!mesh->prelit) night = NULL;
  const color_t *tcol = night ? night->col : NULL;
  const color_t *vcol = night ? night->vcol : mesh->vcol;
  const uint8_t *nshade = night ? night->shade : NULL;
  vec4_t cw = m4_mul_point(model, mesh->center);
  if (sphere_outside(v3(cw.x, cw.y, cw.z), mesh->radius)) return;
  s_stats.meshes++;
  s_stats.verts += mesh->n_verts;
  s_stats.tris_tested += mesh->n_tris;

  /* Model -> world first, then world -> clip with the shared VP matrix, so
   * a world position gives the same clip coordinates whichever instance it
   * belongs to (adjacent ground tiles then meet without cracks). */
  for (int i = 0; i < mesh->n_verts; i++) {
    vec4_t w = m4_mul_point(model, mesh->verts[i]);
    s_clip[i] = m4_mul_point(&s_vp, v3(w.x, w.y, w.z));
    s_outcode[i] = outcode(&s_clip[i]);
  }

  /* Camera and light in model space, for culling and lighting. */
  vec3_t eye = m4_rigid_inverse_point(model, s_cam.eye);
  vec3_t light = m4_mul_dir_transposed(model, s_to_light);

  /* Textured triangles are looked at only if some corner is nearer than
   * tex_far. */
  const uint8_t *tmat = s_tex_far > 0.0f && mesh->uv ? mesh->tmat : NULL;
  /* Dithered (r_set_dither): flat, untextured. */
  const bool dithered = s_dither != DITHER_NONE;
  if (dithered) {
    tmat = NULL;
    vcol = NULL;
  }

  for (int t = 0; t < mesh->n_tris; t++) {
    const mesh_tri_t *tri = &mesh->tris[t];
    vec3_t a = mesh->verts[tri->v[0]], b = mesh->verts[tri->v[1]],
           c = mesh->verts[tri->v[2]];
    vec3_t n = v3_cross(v3_sub(b, a), v3_sub(c, a));
    if (v3_dot(n, v3_sub(eye, a)) <= 0.0f) continue; /* back face */
    if (tmat && tmat[2 * t] < s_n_surftex) {
      const uint16_t *vi = tri->v;
      const float w0 = s_clip[vi[0]].w, w1 = s_clip[vi[1]].w,
                  w2 = s_clip[vi[2]].w;
      const float wmin = w0 < w1 ? (w0 < w2 ? w0 : w2) : (w1 < w2 ? w1 : w2);
      if (wmin < s_tex_far && !(s_outcode[vi[0]] & s_outcode[vi[1]] &
                                s_outcode[vi[2]])) {
        int shade = nshade ? nshade[t] : tmat[2 * t + 1];
        color_t flat = tcol ? tcol[t] : tri->color;
        if (!mesh->prelit) {
          /* Lit here: the baked level (occlusion) times the light. */
          n = v3_normalize(n);
          float f3[3];
          const float f = light_rgb(v3_dot(n, light) * s_light_vis, f3);
          const float k = (R_TEX_SHADE0 + R_TEX_SHADE_STEP * (float)shade) * f;
          shade = (int)((k - R_TEX_SHADE0) * (1.0f / R_TEX_SHADE_STEP) + 0.5f);
          if (shade < 0) shade = 0;
          if (shade > R_TEX_SHADES - 1) shade = R_TEX_SHADES - 1;
          flat = lit_color3(tri->color, f3);
          s_stats.tris_lit++;
        }
        const int16_t *uv = &mesh->uv[6 * t];
        tvert_t tv[3];
        for (int k = 0; k < 3; k++) {
          tv[k].p = s_clip[vi[k]];
          tv[k].u = (float)uv[2 * k] * (1.0f / R_MESH_UV_ONE);
          tv[k].v = (float)uv[2 * k + 1] * (1.0f / R_MESH_UV_ONE);
        }
        draw_textured(tv, tmat[2 * t], (uint8_t)shade, flat);
        s_stats.tris_drawn++;
        continue;
      }
    }
    color_t lit[3];
    if (mesh->prelit == MESH_SHADE) {
      lit[0] = lit[1] = lit[2] = tri->color;
      s_queue_shade = true;
      if (draw_clipped(tri->v, lit)) s_stats.tris_drawn++;
      s_queue_shade = false;
      continue;
    }
    if (mesh->prelit) {
      if (vcol) {
        lit[0] = vcol[3 * t];
        lit[1] = vcol[3 * t + 1];
        lit[2] = vcol[3 * t + 2];
      } else {
        lit[0] = lit[1] = lit[2] = tcol ? tcol[t] : tri->color;
      }
      if (draw_clipped(tri->v, lit)) s_stats.tris_drawn++;
      continue;
    }
    s_stats.tris_lit++;
    n = v3_normalize(n);
    float f3[3];
    light_rgb(v3_dot(n, light) * s_light_vis, f3);
    if (mesh->vcol && !dithered) {
      const color_t *vc = &mesh->vcol[3 * t];
      lit[0] = lit_color3(vc[0], f3);
      lit[1] = vc[1] == vc[0] ? lit[0] : lit_color3(vc[1], f3);
      lit[2] = vc[2] == vc[0] ? lit[0] : vc[2] == vc[1] ? lit[1]
                                                        : lit_color3(vc[2], f3);
    } else {
      lit[0] = lit[1] = lit[2] = lit_color3(tri->color, f3);
    }
    if (draw_clipped(tri->v, lit)) s_stats.tris_drawn++;
  }
}

/* r_draw_shadow's outline: the 2D convex hull of the projected corners
 * (3D in s_clip[i], plane coordinates in a[i], b[i]) as a fan of shadow
 * overlay triangles of factor k. */
static void shadow_fan(int n, const float *a, const float *b, color_t k) {
  /* Sorted by a then b. */
  uint8_t ord[R_MAX_VERTS];
  for (int i = 0; i < n; i++) {
    int j = i;
    for (; j > 0; j--) {
      const int o = ord[j - 1];
      if (a[o] < a[i] || (a[o] == a[i] && b[o] <= b[i])) break;
      ord[j] = ord[j - 1];
    }
    ord[j] = (uint8_t)i;
  }
  /* Monotone chain: lower hull then upper, as indices. */
  uint8_t hull[2 * R_MAX_VERTS];
  int m = 0;
  for (int pass = 0; pass < 2; pass++) {
    const int base = m;
    for (int q = 0; q < n; q++) {
      const int i = ord[pass ? n - 1 - q : q];
      while (m >= base + 2) {
        const int h0 = hull[m - 2], h1 = hull[m - 1];
        const float cr = (a[h1] - a[h0]) * (b[i] - b[h0]) -
                         (b[h1] - b[h0]) * (a[i] - a[h0]);
        if (cr > 0.0f) break;
        m--;
      }
      hull[m++] = (uint8_t)i;
    }
    m--; /* the last point starts the other chain */
  }
  if (m < 3) return;
  /* A fan from the first corner, into clip space per triangle. */
  const color_t lit[3] = {k, k, k};
  const vec4_t *p0 = &s_clip[hull[0]];
  const vec4_t c0 = m4_mul_point(&s_vp, v3(p0->x, p0->y, p0->z));
  const uint8_t o0 = outcode(&c0);
  vec4_t prev;
  uint8_t oprev = 0;
  s_queue_shade = s_queue_near = true;
  for (int t = 1; t < m; t++) {
    const vec4_t *p = &s_clip[hull[t]];
    const vec4_t c = m4_mul_point(&s_vp, v3(p->x, p->y, p->z));
    const uint8_t oc = outcode(&c);
    if (t >= 2) {
      s_stats.tris_tested++;
      if (draw_clipped_v(&c0, &prev, &c, o0, oprev, oc, lit))
        s_stats.tris_drawn++;
    }
    prev = c;
    oprev = oc;
  }
  s_queue_shade = s_queue_near = false;
}

void r_draw_shadow(const mesh_t *mesh, const mat4_t *model, float ground_y,
                   color_t k) {
  if (!s_begun || mesh->n_verts > R_MAX_VERTS || mesh->n_verts < 3) return;
  const vec3_t L = s_to_light;
  if (L.y < 0.05f) return;
  const float sx = L.x / L.y, sz = L.z / L.y;
  /* The projected bounding sphere: stretched by up to 1 / L.y. */
  const vec4_t cw = m4_mul_point(model, mesh->center);
  const float ch = cw.y - ground_y;
  if (sphere_outside(v3(cw.x - sx * ch, ground_y, cw.z - sz * ch),
                     mesh->radius / L.y))
    return;
  s_stats.meshes++;
  s_stats.verts += mesh->n_verts;
  const int n = mesh->n_verts;
  float a[R_MAX_VERTS], b[R_MAX_VERTS];
  for (int i = 0; i < n; i++) {
    const vec4_t w = m4_mul_point(model, mesh->verts[i]);
    const float h = w.y - ground_y;
    s_clip[i] = (vec4_t){w.x - sx * h, ground_y, w.z - sz * h, 1.0f};
    a[i] = s_clip[i].x;
    b[i] = s_clip[i].z;
  }
  shadow_fan(n, a, b, k);
}

void r_draw_shadow_on(const mesh_t *mesh, const mat4_t *model, vec3_t nrm,
                      vec3_t at, color_t k) {
  if (!s_begun || mesh->n_verts > R_MAX_VERTS || mesh->n_verts < 3) return;
  const vec3_t L = s_to_light;
  const float nl = v3_dot(nrm, L);
  if (nl < 0.05f) return; /* the surface faces away from the sun */
  const float d = v3_dot(nrm, at), inl = 1.0f / nl;
  /* The projected bounding sphere: stretched by up to 1 / (n.L). */
  const vec4_t cw4 = m4_mul_point(model, mesh->center);
  const vec3_t cw = v3(cw4.x, cw4.y, cw4.z);
  if (sphere_outside(v3_sub(cw, v3_scale(L, (v3_dot(nrm, cw) - d) * inl)),
                     mesh->radius * inl))
    return;
  s_stats.meshes++;
  s_stats.verts += mesh->n_verts;
  /* A basis in the plane, for the hull. */
  vec3_t u = v3_cross(nrm, fabsf(nrm.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0));
  u = v3_normalize(u);
  const vec3_t v = v3_cross(nrm, u);
  const int n = mesh->n_verts;
  float a[R_MAX_VERTS], b[R_MAX_VERTS];
  for (int i = 0; i < n; i++) {
    const vec4_t w4 = m4_mul_point(model, mesh->verts[i]);
    const vec3_t w = v3(w4.x, w4.y, w4.z);
    const vec3_t q = v3_sub(w, v3_scale(L, (v3_dot(nrm, w) - d) * inl));
    s_clip[i] = (vec4_t){q.x, q.y, q.z, 1.0f};
    a[i] = v3_dot(q, u);
    b[i] = v3_dot(q, v);
  }
  shadow_fan(n, a, b, k);
}

void r_draw_glow(const vec3_t *q, int n, color_t add) {
  if (!s_begun || n < 3 || n > 4 || !add) return;
  vec4_t c[4];
  uint8_t o[4];
  for (int i = 0; i < n; i++) {
    c[i] = m4_mul_point(&s_vp, q[i]);
    o[i] = outcode(&c[i]);
  }
  const color_t lit[3] = {add, add, add};
  s_queue_shade = s_queue_add = true;
  for (int i = 1; i + 1 < n; i++) {
    s_stats.tris_tested++;
    if (draw_clipped_v(&c[0], &c[i], &c[i + 1], o[0], o[i], o[i + 1], lit))
      s_stats.tris_drawn++;
  }
  s_queue_shade = s_queue_add = false;
}

void r_draw_decal(const vec3_t corner[4], vec3_t normal,
                  const r_texture_t *tex, const color_t pal[16],
                  float bright) {
  if (!s_begun) return;
  if (v3_dot(normal, v3_sub(s_cam.eye, corner[0])) <= 0.0f) return;
  vec4_t poly_a[MAX_POLY], poly_b[MAX_POLY];
  float uv_a[MAX_POLY][3], uv_b[MAX_POLY][3];
  uint8_t all = 0xFF, any = 0;
  float wsum = 0.0f;
  /* Inset by 1/UV_ONE texel: rounding never steps outside (UV_FRAC). */
  const float t0 = 1.0f / UV_ONE,
              tw = (float)(1 << tex->wlog2) - 1.0f / UV_ONE,
              th = (float)(1 << tex->hlog2) - 1.0f / UV_ONE;
  for (int i = 0; i < 4; i++) {
    poly_a[i] = m4_mul_point(&s_vp, corner[i]);
    uint8_t oc = outcode(&poly_a[i]);
    all &= oc;
    any |= oc;
    wsum += poly_a[i].w;
    uv_a[i][0] = (i == 1 || i == 2) ? tw : t0;
    uv_a[i][1] = (i >= 2) ? th : t0;
    uv_a[i][2] = 0.0f;
  }
  if (all) return;
  /* One fog level for the whole decal, at its centre's depth. */
  int lvl = (int)((wsum * 0.25f - s_cam.fog_start) * s_fog_k);
  if (lvl < 0) lvl = 0;
  if (lvl >= FOG_LEVELS - 1) return; /* all sky */
  if (s_n_decals >= R_MAX_DECALS) {
    s_stats.decals_dropped++;
    return;
  }

  vec4_t *poly = poly_a, *tmp = poly_b;
  float(*uv)[3] = uv_a, (*uvt)[3] = uv_b;
  int n = 4;
  for (int bit = CLIP_NEAR; bit <= CLIP_TOP && n >= 3; bit <<= 1) {
    if (!(any & bit)) continue;
    n = clip_poly_rgb(poly, (const float(*)[3])uv, n, tmp, uvt, bit);
    vec4_t *t = poly;
    poly = tmp;
    tmp = t;
    float(*ut)[3] = uv;
    uv = uvt;
    uvt = ut;
  }
  if (n < 3) return;

  int32_t X[MAX_POLY], Y[MAX_POLY];
  float IW[MAX_POLY];
  for (int i = 0; i < n; i++) {
    float w = poly[i].w;
    if (w < s_cam.near) w = s_cam.near;
    float iw = 1.0f / w;
    X[i] = snap((poly[i].x * iw + 1.0f) * (0.5f * FB_W));
    Y[i] = snap((1.0f - poly[i].y * iw) * (0.5f * FB_H));
    IW[i] = iw;
  }
  const int first = s_n_dtris;
  for (int i = 1; i + 1 < n; i++) {
    const int k[3] = {0, i, i + 1};
    int32_t tx[3] = {X[0], X[i], X[i + 1]}, ty[3] = {Y[0], Y[i], Y[i + 1]};
    int64_t area = (int64_t)(tx[1] - tx[0]) * (ty[2] - ty[0]) -
                   (int64_t)(ty[1] - ty[0]) * (tx[2] - tx[0]);
    int px0, px1, py0, py1;
    if (area == 0 || !pixel_bounds(tx, ty, &px0, &px1, &py0, &py1)) continue;
    if (s_n_dtris >= R_MAX_DECAL_TRIS) {
      s_stats.decals_dropped++;
      break;
    }
    dtri_t *t = &s_dtris[s_n_dtris++];
    for (int j = 0; j < 3; j++) {
      t->x[j] = (int16_t)tx[j];
      t->y[j] = (int16_t)ty[j];
      t->iw[j] = IW[k[j]];
      t->u[j] = (int16_t)(uv[k[j]][0] * UV_ONE + 0.5f);
      t->v[j] = (int16_t)(uv[k[j]][1] * UV_ONE + 0.5f);
    }
    t->decal = s_n_decals;
    t->y0 = (uint8_t)py0;
    t->y1 = (uint8_t)py1;
  }
  if (s_n_dtris == first) return;
  s_stats.d_tris += (uint32_t)(s_n_dtris - first);
  s_stats.d_queued++;

  decal_t *d = &s_decals[s_n_decals++];
  d->texels = tex->texels;
  d->wlog2 = tex->wlog2;
  d->hlog2 = tex->hlog2;
  d->darken = tex->darken;
  const int fw = s_fog_w[lvl];
  if (tex->darken == 3) { /* per-channel factors, faded toward 1 */
    for (int i = 0; i < 16; i++) {
      int r, g, b;
      unpack(pal[i], &r, &g, &b);
      r += ((32 - r) * fw + 128) >> 8;
      g += ((64 - g) * fw + 128) >> 8;
      b += ((32 - b) * fw + 128) >> 8;
      d->lpal[i] = (color_t)(((r > 31 ? 31 : r) << 11) |
                             ((g > 63 ? 63 : g) << 5) | (b > 31 ? 31 : b));
    }
  } else if (tex->darken) { /* factors (reflect too) */
    for (int i = 0; i < 16; i++) {
      int k = pal[i];
      d->lpal[i] = (color_t)(k + (((32 - k) * fw + 128) >> 8));
    }
  } else {
    float f3[3];
    light_rgb(v3_dot(normal, s_to_light) * s_light_vis, f3);
    for (int c = 0; c < 3; c++) f3[c] *= bright;
    for (int i = 0; i < 16; i++) {
      int r, g, b;
      unpack(lit_color3(pal[i], f3), &r, &g, &b);
      r += ((s_sky_r - r) * fw + 128) >> 8;
      g += ((s_sky_g - g) * fw + 128) >> 8;
      b += ((s_sky_b - b) * fw + 128) >> 8;
      d->lpal[i] = (color_t)((r << 11) | (g << 5) | b);
    }
  }
}

void r_render(int band_h, r_emit_fn emit, void *ctx) {
  if (band_h < 1) band_h = 1;
  if (band_h > R_BAND_H_MAX) band_h = R_BAND_H_MAX;
  const int n_bands = (FB_H + band_h - 1) / band_h;
  const int n = s_n_tris;
  uint32_t t0 = platform_perf_micros();

  /* Stable counting sort by first band: s_order[s_band_first[b] ..
   * s_band_first[b + 1]) are the triangles starting in band b, in
   * submission order. */
  memset(s_band_first, 0, sizeof s_band_first);
  for (int t = 0; t < n; t++) s_band_first[s_tri_y0[t] / band_h + 1]++;
  for (int b = 0; b < n_bands; b++) s_band_first[b + 1] += s_band_first[b];
  for (int t = 0; t < n; t++) {
    /* s_band_first[b] is the fill cursor here; restored below. */
    s_order[s_band_first[s_tri_y0[t] / band_h]++] = (uint16_t)t;
  }
  for (int b = n_bands; b > 0; b--) s_band_first[b] = s_band_first[b - 1];
  s_band_first[0] = 0;

  int cur = 0, n_active = 0;
  for (int b = 0; b < n_bands; b++) {
    const int y0 = b * band_h;
    const int y1 = (y0 + band_h < FB_H ? y0 + band_h : FB_H) - 1;

    /* New active list: the old one without triangles that ended above this
     * band, merged with the ones starting here. Both are in submission
     * order, so the result is too, and depth ties resolve exactly as they
     * would drawing the whole screen in one go. */
    const uint16_t *old = s_active[cur];
    uint16_t *act = s_active[cur ^ 1];
    int i = 0, j = s_band_first[b], m = 0;
    const int jend = s_band_first[b + 1];
    for (;;) {
      while (i < n_active && tri_y1(&s_tris[old[i]]) < y0) i++;
      if (i < n_active && (j >= jend || old[i] < s_order[j])) {
        act[m++] = old[i++];
      } else if (j < jend) {
        act[m++] = s_order[j++];
      } else {
        break;
      }
    }
    n_active = m;
    cur ^= 1;

    const int rows = y1 - y0 + 1;
    sky_clear(y0, rows);
    memset(s_band_z, 0, (size_t)rows * FB_W * sizeof s_band_z[0]);

    bool shades = false;
    for (int k = 0; k < n_active; k++) {
      const stri_t *t = &s_tris[act[k]];
      if (t->kind == TK_SHADE || t->kind == TK_ADD) { /* after the decals */
        shades = true;
        continue;
      }
      const int32_t X[3] = {t->x[0], t->x[1], t->x[2]};
      const int32_t Y[3] = {t->y[0], t->y[1], t->y[2]};
      shade_t sh;
      sh.solid = t->color[0];
      sh.vc = t->kind == TK_GOURAUD ? t->color : NULL;
      sh.tt = t->kind == TK_TEX ? &s_ttris[t->color[0]] : NULL;
      sh.fog = (t->fog & 1) != 0;
      const uint8_t dc = (uint8_t)(t->fog >> 2);
      sh.dithered = dc != DITHER_NONE;
      sh.dkeep = dc & 31u;
      sh.dflip = (dc & 32u) != 0;
      sh.dt = NULL;
      sh.shade = false;
      sh.add = false;
      fill_triangle(X, Y, t->iw, &sh, y0, y1);
    }
    /* Decals, over everything in the band. */
    const uint32_t t1 = platform_perf_micros();
    s_stats.us_raster += t1 - t0;
    for (int k = 0; k < s_n_dtris; k++) {
      const dtri_t *t = &s_dtris[k];
      if (t->y1 < y0 || t->y0 > y1) continue;
      const int32_t X[3] = {t->x[0], t->x[1], t->x[2]};
      const int32_t Y[3] = {t->y[0], t->y[1], t->y[2]};
      const shade_t sh = {.dt = t};
      fill_triangle(X, Y, t->iw, &sh, y0, y1);
    }
    /* Shadow overlays, over everything (decals too), in submission
     * order. */
    /* ... then added light. */
    for (int pass = 0; shades && pass < 2; pass++)
      for (int k = 0; k < n_active; k++) {
        const stri_t *t = &s_tris[act[k]];
        if (t->kind != (pass ? TK_ADD : TK_SHADE)) continue;
        const int32_t X[3] = {t->x[0], t->x[1], t->x[2]};
        const int32_t Y[3] = {t->y[0], t->y[1], t->y[2]};
        const shade_t sh = {.solid = t->color[0], .fog = (t->fog & 1) != 0,
                            .shade = !pass, .add = pass != 0,
                            .near = (t->fog & 2) != 0};
        fill_triangle(X, Y, t->iw, &sh, y0, y1);
      }

    flares_band(y0, y1);
    sun_sample_band(y0, y1);

    const uint32_t t2 = platform_perf_micros();
    s_stats.us_decals += t2 - t1;
    surface_t band = {s_band_px, y0, rows, NULL};
    emit(&band, ctx);
    t0 = platform_perf_micros();
  }
}

const r_stats_t *r_stats(void) { return &s_stats; }

bool r_project(vec3_t p, float *sx, float *sy, float *iw) {
  vec4_t c = m4_mul_point(&s_vp, p);
  if (c.w < s_cam.near || c.w > s_cam.fog_end) return false;
  float k = 1.0f / c.w;
  *sx = (c.x * k + 1.0f) * (0.5f * FB_W);
  *sy = (1.0f - c.y * k) * (0.5f * FB_H);
  *iw = k;
  return true;
}

bool r_band_hidden(const surface_t *band, int x, int y, float iw) {
  if (x < 0 || x >= FB_W || y < band->y0 || y >= band->y0 + band->h)
    return false;
  int d = (int)(iw * s_depth_scale);
  return s_band_z[(y - band->y0) * FB_W + x] > d;
}

void r_fill_test_triangle(const float xy[3][2], const float iw[3],
                          color_t color) {
  int32_t X[3], Y[3];
  for (int i = 0; i < 3; i++) {
    X[i] = snap(xy[i][0]);
    Y[i] = snap(xy[i][1]);
  }
  const color_t col[3] = {color, color, color};
  queue_triangle(X, Y, iw, col, false);
}

int r_debug_fog_mismatches(uint32_t seed, int n) {
  int bad = 0;
  uint32_t r = seed;
  int lvl = 0;
  /* Random depths, and runs of neighbouring floats round each threshold. */
  for (int i = 0; i < n; i++) {
    r = r * 1664525u + 1013904223u;
    float zc = (float)(r >> 8) / 16777216.0f * s_zmax;
    if (i & 1) {
      const float t = s_fog_t[1 + (int)((r >> 3) % (FOG_LEVELS - 1))];
      if (t > 0.0f) zc = f_of(bits_of(t) + (r & 7) - 3);
    }
    if (!(zc > 0.0f) || zc > s_zmax) continue;
    lvl = fog_walk(s_fog_t, zc, lvl);
    bad += lvl != fog_level(zc);
  }
  return bad;
}
