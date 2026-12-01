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
 * them), inverse depth per corner, lit colour, and whether it may need fog.
 * 28 bytes. */
typedef struct {
  float iw[3];
  int16_t x[3], y[3];
  color_t color;
  uint8_t fog;
} stri_t;

static stri_t s_tris[R_MAX_TRIS];
static uint8_t s_tri_y0[R_MAX_TRIS], s_tri_y1[R_MAX_TRIS]; /* pixel rows */
static uint16_t s_n_tris;
/* Band sweep: triangle indices sorted by first band, and the active list
 * (triangles touching the current band, in submission order), double
 * buffered for the merge. */
static uint16_t s_order[R_MAX_TRIS];
static uint16_t s_active[2][R_MAX_TRIS];
static uint16_t s_band_first[FB_H + 1];

/* Vertex scratch for the mesh being drawn. */
static vec4_t s_clip[R_MAX_VERTS];
static uint8_t s_outcode[R_MAX_VERTS];

static bool s_begun;
static r_camera_t s_cam;
static mat4_t s_view;
static mat4_t s_vp; /* projection * view */
static vec3_t s_to_light; /* unit vector pointing at the light, world space */
static float s_depth_scale; /* iw -> z-buffer units */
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
  const color_t *pal; /* fog palette, level 0 = solid ... last = sky; NULL:
                         no fog, every pixel is `solid` */
} shade_t;

static void unpack(color_t c, int *r, int *g, int *b) {
  *r = (c >> 11) & 31;
  *g = (c >> 5) & 63;
  *b = c & 31;
}

static color_t lit_color(color_t base, float shade) {
  int r, g, b;
  unpack(base, &r, &g, &b);
  int rr = (int)((float)r * shade + 0.5f);
  int gg = (int)((float)g * shade + 0.5f);
  int bb = (int)((float)b * shade + 0.5f);
  if (rr > 31) rr = 31;
  if (gg > 63) gg = 63;
  if (bb > 31) bb = 31;
  return (color_t)((rr << 11) | (gg << 5) | bb);
}

static void build_fog_palette(color_t solid, color_t pal[FOG_LEVELS]) {
  int r0, g0, b0, r1, g1, b1;
  unpack(solid, &r0, &g0, &b0);
  unpack(s_cam.sky, &r1, &g1, &b1);
  for (int i = 0; i < FOG_LEVELS; i++) {
    /* Rounded integer blend, t = i / (FOG_LEVELS - 1). */
    int d = FOG_LEVELS - 1, h = d / 2;
    int r = r0 + ((r1 - r0) * i + (r1 >= r0 ? h : -h)) / d;
    int g = g0 + ((g1 - g0) * i + (g1 >= g0 ? h : -h)) / d;
    int b = b0 + ((b1 - b0) * i + (b1 >= b0 ? h : -h)) / d;
    pal[i] = (color_t)((r << 11) | (g << 5) | b);
  }
}

/* Fog palettes depend only on the lit colour (and the frame's sky), and a
 * scene has few distinct lit colours, so they are cached per frame instead
 * of rebuilt for every triangle in every band. Direct-mapped. */
#define PAL_CACHE 16
static struct {
  uint32_t frame; /* entry valid when == s_frame */
  color_t key;
  color_t pal[FOG_LEVELS];
} s_pal_cache[PAL_CACHE];
static uint32_t s_frame;

static const color_t *fog_palette(color_t solid) {
  unsigned slot = (solid ^ (solid >> 5) ^ (solid >> 11)) % PAL_CACHE;
  if (s_pal_cache[slot].frame != s_frame || s_pal_cache[slot].key != solid) {
    s_pal_cache[slot].frame = s_frame;
    s_pal_cache[slot].key = solid;
    build_fog_palette(solid, s_pal_cache[slot].pal);
  }
  return s_pal_cache[slot].pal;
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

/* Narrows [*k0, *k1] to the steps k where an edge function, w at k = 0
 * and changing by a per step, is >= 0. */
static void edge_span(int32_t w, int32_t a, int *k0, int *k1) {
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
  for (int py = ry0; py <= ry1; py++) {
    int32_t w0 = row0 + bias0, w1 = row1 + bias1, w2 = row2 + bias2;
    /* The row's covered pixels are px0 + k0 .. px0 + k1: where all three
     * edge functions are >= 0 (a convex span), found directly instead of
     * stepping across the bounding box. */
    int k0 = 0, k1 = span;
    edge_span(w0, sA0, &k0, &k1);
    edge_span(w1, sA1, &k0, &k1);
    edge_span(w2, sA2, &k0, &k1);
    if (k0 <= k1) {
      uint16_t *zline = &s_band_z[(py - band_y0) * FB_W];
      color_t *line = &s_band_px[(py - band_y0) * FB_W];
      float z = zrow + dzdx * (float)k0;
      for (int px = px0 + k0; px <= px0 + k1; px++) {
        float zc = z < zmax ? z : zmax;
        int d = (int)(zc * s_depth_scale);
        if (d < 1) d = 1;
        if (d > zline[px]) {
          zline[px] = (uint16_t)d;
          written++;
          color_t c = sh->solid;
          if (sh->pal && zc > 0.0f) {
            int lvl = (int)((1.0f / zc - s_cam.fog_start) * s_fog_k);
            if (lvl > 0) c = sh->pal[lvl < FOG_LEVELS ? lvl : FOG_LEVELS - 1];
          }
          line[px] = c;
        }
        z += dzdx;
      }
      covered += (uint32_t)(k1 - k0 + 1);
      scanned += (uint32_t)(k1 - k0 + 1);
    }
    row0 += sB0;
    row1 += sB1;
    row2 += sB2;
    zrow += dzdy;
  }
  s_stats.pixels_covered += covered;
  s_stats.px_written += written;
  s_stats.px_scanned += scanned;
}

static int32_t snap(float v) { return (int32_t)floorf(v * SUBPIX + 0.5f); }

/* Queue a screen triangle for r_render. Triangles that would fill nothing
 * (zero area, off screen) are not queued. */
static void queue_triangle(const int32_t X[3], const int32_t Y[3],
                           const float iw[3], color_t color, bool fog) {
  int64_t area = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0]) -
                 (int64_t)(Y[1] - Y[0]) * (X[2] - X[0]);
  int px0, px1, py0, py1;
  if (area == 0 || !pixel_bounds(X, Y, &px0, &px1, &py0, &py1)) return;
  if (s_n_tris >= R_MAX_TRIS) {
    s_stats.tris_dropped++;
    return;
  }
  stri_t *t = &s_tris[s_n_tris];
  for (int i = 0; i < 3; i++) {
    t->x[i] = (int16_t)X[i];
    t->y[i] = (int16_t)Y[i];
    t->iw[i] = iw[i];
  }
  t->color = color;
  t->fog = fog;
  s_tri_y0[s_n_tris] = (uint8_t)py0;
  s_tri_y1[s_n_tris] = (uint8_t)py1;
  s_n_tris++;
  s_stats.tris_queued++;
}

/* -------------------------------------------------------------- clipping */

#define MAX_POLY 9 /* 3 + one extra vertex per clip plane */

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

/* Clip, project and fill one triangle. Returns true if anything reached the
 * fill stage. */
static bool draw_clipped(const uint16_t idx[3], color_t lit) {
  uint8_t c0 = s_outcode[idx[0]], c1 = s_outcode[idx[1]],
          c2 = s_outcode[idx[2]];
  if (c0 & c1 & c2) return false; /* all outside one plane */

  vec4_t buf_a[MAX_POLY], buf_b[MAX_POLY];
  vec4_t *poly = buf_a, *tmp = buf_b;
  int n = 3;
  poly[0] = s_clip[idx[0]];
  poly[1] = s_clip[idx[1]];
  poly[2] = s_clip[idx[2]];
  uint8_t any = c0 | c1 | c2;
  for (int bit = CLIP_NEAR; bit <= CLIP_TOP && n >= 3; bit <<= 1) {
    if (!(any & bit)) continue;
    n = clip_poly(poly, n, tmp, bit);
    vec4_t *t = poly;
    poly = tmp;
    tmp = t;
  }
  if (n < 3) return false;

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
    queue_triangle(tx, ty, tz, lit, fog);
  }
  return true;
}

/* ------------------------------------------------------------ public API */

void r_begin(const r_camera_t *cam) {
  s_begun = true;
  s_cam = *cam;
  s_n_tris = 0;
  s_frame++; /* invalidates cached fog palettes (the sky may change) */
  if (s_frame == 0) s_frame = 1; /* 0 marks never-used cache entries */
  memset(&s_stats, 0, sizeof s_stats);

  const float aspect = (float)FB_W / (float)FB_H;
  float fovy = DEG2RAD(cam->fovy_deg);
  s_view = m4_look_at(cam->eye, cam->target, v3(0.0f, 1.0f, 0.0f));
  mat4_t proj = m4_perspective(fovy, aspect, cam->near, cam->fog_end);
  s_vp = m4_mul(&proj, &s_view);
  s_tan_y = m_sinf(fovy * 0.5f) / m_cosf(fovy * 0.5f);
  s_tan_x = s_tan_y * aspect;
  s_side_nx = m_sqrtf(1.0f + s_tan_x * s_tan_x);
  s_side_ny = m_sqrtf(1.0f + s_tan_y * s_tan_y);
  s_to_light = v3_scale(v3_normalize(cam->light_dir), -1.0f);
  s_depth_scale = 65535.0f * cam->near;
  s_fog_k = (float)FOG_LEVELS / (cam->fog_end - cam->fog_start);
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

bool r_sphere_visible(vec3_t center, float radius) {
  return s_begun && !sphere_outside(center, radius);
}

void r_draw(const mesh_t *mesh, const mat4_t *model) {
  if (!s_begun || mesh->n_verts > R_MAX_VERTS) return;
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
  float diffuse = 1.0f - s_cam.ambient;

  for (int t = 0; t < mesh->n_tris; t++) {
    const mesh_tri_t *tri = &mesh->tris[t];
    vec3_t a = mesh->verts[tri->v[0]], b = mesh->verts[tri->v[1]],
           c = mesh->verts[tri->v[2]];
    vec3_t n = v3_cross(v3_sub(b, a), v3_sub(c, a));
    if (v3_dot(n, v3_sub(eye, a)) <= 0.0f) continue; /* back face */
    n = v3_normalize(n);
    float l = v3_dot(n, light);
    float shade = s_cam.ambient + diffuse * (l > 0.0f ? l : 0.0f);
    if (draw_clipped(tri->v, lit_color(tri->color, shade)))
      s_stats.tris_drawn++;
  }
}

void r_render(int band_h, r_emit_fn emit, void *ctx) {
  if (band_h < 1) band_h = 1;
  if (band_h > R_BAND_H_MAX) band_h = R_BAND_H_MAX;
  const int n_bands = (FB_H + band_h - 1) / band_h;
  const int n = s_n_tris;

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
      while (i < n_active && s_tri_y1[old[i]] < y0) i++;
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
    for (int k = 0; k < rows * FB_W; k++) s_band_px[k] = s_cam.sky;
    memset(s_band_z, 0, (size_t)rows * FB_W * sizeof s_band_z[0]);

    for (int k = 0; k < n_active; k++) {
      const stri_t *t = &s_tris[act[k]];
      const int32_t X[3] = {t->x[0], t->x[1], t->x[2]};
      const int32_t Y[3] = {t->y[0], t->y[1], t->y[2]};
      shade_t sh;
      sh.solid = t->color;
      sh.pal = t->fog ? fog_palette(t->color) : NULL;
      fill_triangle(X, Y, t->iw, &sh, y0, y1);
    }

    surface_t band = {s_band_px, y0, rows};
    emit(&band, ctx);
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
  queue_triangle(X, Y, iw, color, false);
}
