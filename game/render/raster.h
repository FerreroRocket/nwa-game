/* Software 3D rasterizer for the FB_W x FB_H RGB565 screen, drawn in bands.
 *
 * Per frame:
 *   r_begin(&camera);              starts an empty triangle list
 *   r_draw(&mesh, &model);         any number of times: transform, cull,
 *                                  clip and project now, queue the triangles
 *   r_render(band_h, emit, ctx);   rasterise band by band, top to bottom;
 *                                  emit() gets each finished band
 *   r_stats()                      triangles drawn this frame
 *
 * There is no full-screen framebuffer or z-buffer: each band of band_h rows
 * is cleared to the sky colour, filled into a band-sized colour buffer and
 * z-buffer, and handed to emit() (which overlays and pushes it) before the
 * next band reuses the buffers. The image does not depend on band_h.
 *
 * Pipeline for each instance: bounding-sphere cull -> per-triangle back-face
 * cull (in model space) -> model -> world -> clip -> clip against the near
 * plane, the far plane (= fog end) and a guard band at the sides -> snap to
 * 1/16 pixel -> queue. Queued triangles are bucketed by the first band they
 * touch (a stable counting sort) and drawn in submission order within each
 * band, filled with the top-left rule into the 16-bit z-buffer.
 *
 * Shading is per face: base colour * (ambient * amb_rgb + (1 - ambient) *
 * sun_rgb * max(0, n.L)) per channel with one directional light, then
 * per-pixel depth fog that blends into the sky colour. A mesh with per-corner base colours (mesh_t.vcol) has each corner
 * lit with its face's shade and the colours interpolated across the
 * triangle (Gouraud: exact per row; along a row the colour and its fog are
 * worked out per 4-pixel span, aligned to screen x, and held across it).
 * Triangles whose lit corners are equal take the flat path, unchanged.
 *
 * Decals (r_draw_decal) are textured quads lying on a surface drawn
 * earlier: posters, graffiti, stains. They go in their own small queue and
 * are filled after each band's triangles, with affine texture coordinates,
 * a depth test against what's there (a slope-scaled bias lets the surface
 * they lie on pass) and no depth write. One fog level per decal.
 *
 * Textured surfaces (mesh_t.tmat, uv): a triangle with a texture whose
 * nearest corner is nearer than r_camera_t.tex_far is drawn textured:
 * affine texture coordinates (as the decals) and the texture's palette at
 * the triangle's shade level (pre-darkened, r_set_surface_textures): a
 * texel fetch and a palette load a pixel. Each row picks one mip level
 * of the texture from its texel density (r_camera_t.tex_lod_bias,
 * tex_dither). Textured pieces are never
 * fogged (tex_far is held to fog_start). Before clipping, such a triangle
 * is cut up in clip space to limit the affine warp: by the planes of view
 * depth tex_far / R_TEX_SLAB^k it crosses, into slabs whose far side is
 * at most R_TEX_SLAB times their near side (the warp grows with that
 * ratio). On the ground the slabs are bands across the screen, so they
 * add few rows. Every triangle is cut by the same planes, so neighbours
 * meet without cracks. Pieces beyond tex_far take the triangle's flat
 * colour.
 *
 * Model matrices must be rigid (rotation + translation, no scale): culling
 * and lighting use the transpose of the rotation as its inverse. */
#ifndef RENDER_RASTER_H
#define RENDER_RASTER_H

#include <stdint.h>

#include "../../platform/platform.h"
#include "math3d.h"
#include "mesh.h"
#include "surface.h"

/* Largest mesh (vertex count) r_draw accepts; bigger meshes are skipped. */
#define R_MAX_VERTS 64

/* Screen triangles queued per frame (after clipping and fanning); more are
 * dropped and counted in r_stats()->tris_dropped. 32 B each + 8 B of row
 * bounds, sort and band lists: 40 B a slot, ~55 KB for 1408. The city's
 * fly-through peaks at ~990 (mega area), the challenge riders (tests) at
 * ~960;
 * make bench fails above R_TRIS_HEADROOM of the cap, to keep room for
 * views the fly path misses. */
#ifndef R_MAX_TRIS
#define R_MAX_TRIS 1408
#endif
#define R_TRIS_HEADROOM 0.75f

/* Shading LOD: a Gouraud triangle (mesh_t.vcol) whose nearest corner is
 * beyond this view depth (m) is drawn flat in its corners' average
 * colour: there it's a few pixels across, and the per-row and per-span
 * work of Gouraud buys nothing visible. */
#ifndef R_GOURAUD_FAR
#define R_GOURAUD_FAR 16.0f
#endif

/* Tallest band r_render accepts; sizes the band colour and z buffers
 * (FB_W * 4 B per row). */
#ifndef R_BAND_H_MAX
#define R_BAND_H_MAX 15
#endif

/* Decals queued per frame (quads past the culling) and their screen
 * triangles; more are dropped (r_stats()->decals_dropped). The city's
 * fly-through peaks at 34 decals, 67 triangles (2026-12-04; 160 then,
 * cut for the skyline's RAM). */
#ifndef R_MAX_DECALS
#define R_MAX_DECALS 64
#endif
#define R_MAX_DECAL_TRIS 120

/* Surface textures (mesh_t.tmat): shade levels per texture, the side
 * array of textured screen triangles (their texture coordinates; when it's
 * full the rest are drawn flat), subdivision. */
#define R_TEX_NONE 0xFF
#define R_TEX_SHADES 16
#define R_MESH_UV_ONE 8 /* mesh_t.uv units per texel */
/* Shade level k is R_TEX_SHADE0 + k R_TEX_SHADE_STEP times the texture's
 * colours (tools/gen-textures.py SHADE0, SHADE_STEP). */
#define R_TEX_SHADE0 0.2f
#define R_TEX_SHADE_STEP 0.06f
#ifndef R_MAX_TEX_TRIS
#define R_MAX_TEX_TRIS 384
#endif
#ifndef R_TEX_SLAB
#define R_TEX_SLAB 3.0f
#endif

/* A surface texture: 2^wlog2 x 2^hlog2 texels (each side 4 .. 128), 4
 * bits a texel as r_texture_t, then its mip levels (nlev levels in all,
 * R_TEX_LEVELS at most): each halves the one before, down to a smaller
 * side of 4; when nlev > 1 the last is 2x2, the average colour. Level k
 * starts at byte ((2 << n) - (2 << (n - 2k))) / 3, n = wlog2 + hlog2.
 * pals: R_TEX_SHADES palettes of 16 RGB565 colours, darkest first. */
#define R_TEX_LEVELS 6
#define R_PUDDLE_F0 0.3f /* puddles: sky's share looking straight down */
typedef struct {
  const uint8_t *texels;
  const color_t *pals;
  uint8_t wlog2, hlog2, nlev;
} r_surftex_t;

/* A decal texture: 2^wlog2 x 2^hlog2 texels (each side 8 .. 32), 4 bits a
 * texel, two to a byte (the left one in the low nibble), rows of w/2
 * bytes, top row first. Texel index 0 is transparent. */
typedef struct {
  const uint8_t *texels;
  uint8_t wlog2, hlog2;
  /* 0 (paint): palette entries are RGB565 colours, lit like a surface.
   * 1 (darken): entries are factors k = 0 .. 32 that multiply the colour
   * already drawn by k / 32 (stains and marks suit any surface).
   * 2 (reflect, puddles on flat ground): entries are factors too; 1..3
   * darken (a wet rim), 4..15 paint the sky mirrored at that pixel's row
   * over dark water (r_camera_t puddle_water, a Fresnel mix,
   * R_PUDDLE_F0 looking straight down) and the sun's glint, times k / 32.
   * No scene is mirrored.
   * 3 (shade: shadow decals): entries are RGB565 factors per channel
   * (r / 32, g / 64, b / 32; 31, 63, 31 is about none) as a shadow
   * overlay's (mesh.h MESH_SHADE), only on the surface the decal lies on
   * (within the slack either way), each pixel darkened once (z marked:
   * overlays and other shade decals leave it). */
  uint8_t darken;
} r_texture_t;

typedef struct {
  vec3_t eye;
  vec3_t target;
  /* The camera's up (need not be square to the view): (0, 0, 0) is the
   * world's up. Rolled (anything else), the sky is the plain gradient,
   * tilted with the view: no skyline, no haze. */
  vec3_t up;
  float fovy_deg;
  float near;
  float fog_start; /* fog starts at this view depth ... */
  float fog_end;   /* ... and is solid sky here; also the far plane */
  vec3_t light_dir; /* direction the light travels (need not be unit) */
  float ambient;    /* 0..1 */
  /* Per channel (r, g, b): a face's colour is its base times ambient *
   * amb_rgb + (1 - ambient) * sun_rgb * max(0, n.L) (tuning.h SUN_*). */
  float amb_rgb[3], sun_rgb[3];
  color_t sky; /* at the horizon; the fog's colour */
  /* The sky: a gradient by the view ray's height, from `sky` at the
   * horizon to sky_top SKY_TOP_SIN up (straight rows, by the screen's
   * middle column), and the sun (towards -light_dir) as a disc of
   * sun_disc_px radius in sun_disc over a glow of sun_glow fading out to
   * sun_glow_px. sky_top == sky: one colour, no sun. */
  color_t sky_top, sun_disc, sun_glow;
  float sun_disc_px, sun_glow_px;
  /* Haze: the fog and the horizon go toward sun_haze looking toward the
   * sun, by up to sun_haze_k (0: none) at the sun's bearing. */
  color_t sun_haze;
  float sun_haze_k;
  color_t puddle_water; /* puddles (reflect decals) looked straight into */
  float shade_far; /* shadow overlays (MESH_SHADE) fade out over the last
                      third of this view depth; 0: no fading */
  float tex_far; /* textured surfaces nearer than this view depth (held
                    to fog_start); 0: none */
  /* Mip level of a textured row: log2 of its texel density (texels per
   * pixel, the larger of across and down, at the row's middle) plus
   * tex_lod_bias (> 0: blurrier), rounded; with tex_dither, rounded by
   * a 4-row ordered dither instead, so levels mix where they meet. */
  float tex_lod_bias;
  uint8_t tex_dither;
  /* How far short of the sky the fog stops (0: solid sky at fog_end, as
   * it always was). With a gap the fog's colour goes 1 - fog_gap of the
   * way to the sky by R_FOG_DITHER_LEVELS before fog_end and holds there,
   * and over those last levels the geometry dithers out, pixel by pixel
   * (the ordered pattern of r_set_dither), onto what's behind: the
   * skyline (r_set_skyline), as hazy as the fog left it. */
  float fog_gap;
  /* Offset of the ordered dither pattern (r_set_dither, the fog's end):
   * x in bits 0-1, y in bits 2-3 (the camcorder moves it every frame, so
   * the pattern reads as its grain). */
  uint8_t dither_phase;
} r_camera_t;

/* The fog's last levels that dither geometry out when fog_gap > 0 (of
 * FOG_LEVELS = 32): the far 1/8 of the fog band. */
#define R_FOG_DITHER_LEVELS 4

/* What shows behind everything, below the sky's horizon and the far
 * skyline: per screen column, the first row of the near layer (top;
 * FB_H: none) in col, of the far layer (top2) in col2, and of the ground
 * below the near layer's foot (base >= top) in col3; the lowest layer
 * wins where they overlap. Drawn as part of the sky (no depth), so
 * anything drawn covers it. The caller keeps it (static) for the frame. */
typedef struct {
  uint8_t top[FB_W], top2[FB_W], base[FB_W];
  color_t col[FB_W], col2[FB_W], col3[FB_W];
} r_skyline_t;

typedef struct {
  uint32_t tris_drawn;  /* source triangles that reached the fill stage */
  uint32_t tris_queued; /* screen triangles queued (fans of clipped ones) */
  uint32_t tris_dropped; /* screen triangles lost: queue full */
  uint32_t pixels_covered; /* pixel centres inside, before the depth test;
                              complete once r_render returns */
  /* Work done, for the frame-time cost model (tests/bench.c): */
  uint32_t verts;      /* vertices transformed */
  uint32_t tris_tested; /* triangles back-face tested */
  uint32_t tris_lit;    /* front faces lit here (not prelit: normalised,
                           shaded, colours scaled) */
  uint32_t meshes;     /* meshes past the bounding-sphere test */
  uint32_t fills;      /* triangle x band setups in the fill stage */
  uint32_t px_scanned; /* pixels stepped over in the fill loops */
  uint32_t px_written; /* pixels that passed the depth test */
  uint32_t px_fog;     /* ... flat ones in a fogged triangle (a fog level
                          looked up; zc > 0) */
  uint32_t fog_changes; /* ... of those, where the fog level changed (a
                           blend toward the sky, raster.c fog_mix) */
  uint32_t rows;       /* flat triangle rows with pixels */
  /* Gouraud's share of the above (triangles whose corners differ): */
  uint32_t g_queued;  /* screen triangles queued */
  uint32_t g_fills;   /* triangle x band setups (colour planes) */
  uint32_t g_rows;    /* rows (start colour, a call) */
  uint32_t g_spans;   /* colour spans (a colour packed) */
  uint32_t g_scanned; /* pixels stepped */
  uint32_t g_written; /* pixels that passed the depth test (in px_written
                         too) */
  uint32_t g_far;     /* triangles drawn flat instead (R_GOURAUD_FAR) */
  uint32_t g_fog;     /* spans fogged (a divide, a per-channel blend) */
  /* Decals: */
  uint32_t d_queued;  /* decals queued (palette lit, corners projected) */
  uint32_t d_tris;    /* their screen triangles */
  uint32_t d_fills;   /* triangle x band setups (texture planes) */
  uint32_t d_rows;    /* rows (texture coordinates at the row's start) */
  uint32_t d_scanned; /* pixels stepped (a texel fetched) */
  uint32_t d_written; /* ... not transparent, past the depth test: drawn */
  uint32_t d_darkened; /* ... of them by a darken decal (a multiply) */
  uint32_t decals_dropped; /* decals or decal triangles lost: queue full */
  /* Shadow overlays (mesh.h MESH_SHADE): */
  uint32_t s_queued;  /* screen triangles queued */
  uint32_t s_fills;   /* triangle x band setups */
  uint32_t s_rows;    /* rows */
  uint32_t s_scanned; /* pixels stepped */
  uint32_t s_written; /* ... past the depth test: darkened */
  /* Textured surfaces: */
  uint32_t t_src;     /* source triangles drawn textured (some part) */
  uint32_t t_pieces;  /* their pieces after the cuts (>= t_src) */
  uint32_t t_queued;  /* textured screen triangles queued */
  uint32_t t_flat;    /* ... drawn flat instead: side array full */
  uint32_t t_fills;   /* triangle x band setups (texture planes) */
  uint32_t t_rows;    /* rows (texture coordinates at the row's start) */
  uint32_t t_scanned; /* pixels stepped */
  uint32_t t_written; /* ... past the depth test (texel + palette) */
  uint32_t t_level_sum; /* mip levels of the rows, summed */
  uint32_t sky_sun_px; /* sky pixels looked at for the sun's glow */
  uint32_t sky_haze_px; /* sky pixels blended between haze columns */
  uint32_t sky_line_px; /* sky pixels checked against the skyline's tops */
  /* Time in r_render (platform_perf_micros; 0 in headless runs), not
   * counting emit(): sorting, band clears and triangles; decals. */
  uint32_t us_raster, us_decals;
} r_stats_t;

/* Receives each finished band. It may draw over band->px (overlays) and must
 * be done with it on return: the next band reuses the buffer. */
typedef void (*r_emit_fn)(const surface_t *band, void *ctx);

/* The surface textures mesh_t.tmat indices refer to (kept, not copied). */
void r_set_surface_textures(const r_surftex_t *tex, int n);

/* Experiments: the cut planes' depth ratio (R_TEX_SLAB). */
void r_debug_tex_slab(float ratio);
/* Measurements: every textured pixel drawn R_TEX_MARK instead. */
#define R_TEX_MARK 0xF81F /* magenta */
void r_debug_tex_mark(bool on);

void r_begin(const r_camera_t *cam);
/* This frame's camera is rolled (r_camera_t.up): no skyline. */
bool r_rolled(void);
/* The skyline (r_skyline_t) for this frame, after r_begin (which clears
 * it); NULL: none. */
void r_set_skyline(const r_skyline_t *sl);
/* Cross-fades (LOD switches, things appearing): what r_draw queues from
 * here on keeps `keep` of every 16 pixels in an ordered 4x4 pattern
 * (r_camera_t.dither_phase), or with `flip` the other 16 - keep, so two
 * draws with the same keep and opposite flips cover each pixel once. A
 * dithered mesh is drawn flat (no texture, no Gouraud: its corners'
 * average). r_begin sets 16, false: everything. */
#define R_DITHER_ALL 16
void r_set_dither(int keep, bool flip);
/* How much of the sun reaches the meshes r_draw lights from here on (not
 * prelit ones): 1 (r_begin's) .. 0 (in shadow: ambient only). */
void r_set_light_vis(float vis);
/* Scales the frame's light, ambient by ka and the sun by ks, on what's
 * drawn from now on (lit at run time: the rider, props); r_scale_light(1
 * / ka, 1 / ks) undoes it. */
void r_scale_light(float ka, float ks);
void r_draw(const mesh_t *mesh, const mat4_t *model);
/* r_draw, a prelit mesh in its night colours (mesh_night_t; NULL: its
 * own). */
void r_draw_night(const mesh_t *mesh, const mat4_t *model,
                  const mesh_night_t *night);
/* A shadow cast along the sun (light_dir) onto the plane y = ground_y:
 * each corner of the mesh (posed by model) projected there, the outline
 * (the 2D convex hull, so exact for a convex mesh) drawn as a shadow
 * overlay (mesh.h MESH_SHADE) of factor k: only on surfaces lying in that
 * plane, each pixel darkened once (with the level's overlays too). Faded
 * by the fog only, not by shade_far (it's cast by something near). */
void r_draw_shadow(const mesh_t *mesh, const mat4_t *model, float ground_y,
                   color_t k);
/* The same onto any plane (normal nrm, unit, through `at`) along the sun:
 * nothing where the plane faces away from it. */
void r_draw_shadow_on(const mesh_t *mesh, const mat4_t *model, vec3_t nrm,
                      vec3_t at, color_t k);
/* Light added (a light shaft): the convex polygon q[0..n-1] (3 or 4
 * corners, world space) adds `add`'s channels (saturating) wherever it's
 * nearer than what's drawn, after everything else in the band, faded by
 * the fog. No depth write. */
void r_draw_glow(const vec3_t *q, int n, color_t add);
/* A decal: the quad corner[0..3] = the texture's top-left, top-right,
 * bottom-right and bottom-left corners (world space), lying on (just off) a
 * surface drawn with r_draw, facing `normal` (unit; seen from behind it
 * isn't drawn). pal: 16 entries (index 0 unused), per tex->darken. A paint
 * decal is lit like a face with this normal, times `bright` (baked
 * occlusion, 0..1). Call after the meshes it lies on (any order works:
 * decals are filled after every triangle of a band). */
void r_draw_decal(const vec3_t corner[4], vec3_t normal,
                  const r_texture_t *tex, const color_t pal[16],
                  float bright);
/* False if a world-space sphere is certainly outside the view (sides,
 * near plane, or beyond fog_end): for culling whole groups of meshes. */
bool r_sphere_visible(vec3_t center, float radius);
/* True if all of a world-space sphere (any of it, with `any`) is where
 * the fog's end dithers out onto the skyline (r_camera_t.fog_gap; never
 * without one). */
bool r_sphere_past_haze(vec3_t center, float radius, bool any);
/* band_h is clamped to 1 .. R_BAND_H_MAX; the last band may be shorter. */
void r_render(int band_h, r_emit_fn emit, void *ctx);
const r_stats_t *r_stats(void);
/* World point -> screen pixel (sx, sy) and its inverse depth, with the
 * camera of the last r_begin. False if behind the near plane or past
 * fog_end. */
bool r_project(vec3_t p, float *sx, float *sy, float *iw);
/* The sky's colour on screen row y without the sun (the camera of the
 * last r_begin): what an empty pixel there shows. */
color_t r_sky_row(int y);
/* The sky's colour at pixel (x, y) (the haze toward the sun included). */
color_t r_sky_at(int x, int y);
/* The fog's colour in screen column x (the haze toward the sun included,
 * linear between the fog's 8-pixel columns as the sky is). */
color_t r_fog_at(int x);
/* Where the sun is on screen (the camera of the last r_begin); false if
 * it's behind the camera. */
bool r_sun_screen(float *sx, float *sy);
/* How much of the sun's disc showed (0..1: its middle and 4 points on
 * its rim that were sky, not hidden by anything drawn) in the last
 * frame rendered. 0 when it was off screen or behind. */
float r_sun_visible(void);
/* A lens flare: a disc of radius r px at screen (x, y) adding `add`
 * (RGB565 channels, saturating; the outer half at half), over everything
 * (after r_begin; R_MAX_FLARES a frame). */
#define R_MAX_FLARES 8
void r_flare(float x, float y, float r, color_t add);

/* Inside an r_emit_fn: true if what's drawn at (x, y) of this band is
 * nearer than inverse depth iw (from r_project). False off the band. */
bool r_band_hidden(const surface_t *band, int x, int y, float iw);

/* Test hook: after r_begin, n inverse depths (random, and runs of floats
 * round the fog thresholds) whose fog level found by the per-pixel walk
 * differs from the one worked out with a divide. 0 when right. */
int r_debug_fog_mismatches(uint32_t seed, int n);

/* Test hook: queue one screen-space triangle (pixel coordinates, inverse
 * depth iw > 0, larger = nearer) with a solid colour, no fog. Used by unit
 * tests to check the fill rule. Call between r_begin and r_render. */
void r_fill_test_triangle(const float xy[3][2], const float iw[3],
                          color_t color);

#endif
