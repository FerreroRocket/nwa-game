/* Frame-time benchmark: flies the camera along a level's fly path (the same
 * fly-through the title menu runs on the calculator) and estimates each
 * frame's time on the N0120 from the work it does.
 *
 *   build/test/bench [LEVEL] [--csv FILE] [--camcorder] [--night] [--around FRAME]...
 *                    [--no-adapt] [--oracle FRAME]... [--no-pvs] [--lod K]
 *                    [--area X0,Z0,X1,Z1]
 *                    [--no-tex] [--tex-far K] [--slab R] [--mip BIAS DITHER]
 *   build/test/bench [LEVEL] --shimmer [--dump DIR] [--mip BIAS DITHER]
 *   build/test/bench [LEVEL] --shot EX,EY,EZ LX,LY,LZ OUT.ppm [--camcorder] [--night] [--reach K] [--lod K]
 *
 * --area flies the whole path but draws and measures only the frames whose
 * eye is in that rectangle (make area: one part of the level; the first
 * frames in it start with whatever LOD fades were left, an estimate).
 * --no-pvs draws every chunk the frustum lets through; --lod K scales
 * every LOD distance; --no-tex draws every surface flat, --tex-far K
 * scales TEX_FAR, --slab R sets the textured cut planes' depth ratio,
 * --mip the mip level bias and dither (tuning.h TEX_LOD_*). --shimmer
 * measures texture flicker on slow camera moves (see shimmer()); --shot
 * saves one view (experiments). Textured surfaces' costs (k_tex_cycles, k_tex_device)
 * are estimates, not yet fitted to the calculator.
 *
 * The renderer and the park count their work (raster.h r_stats_t,
 * park_stat_tests). k_cycles turns the counts into Cortex-M7 cycles: per
 * unit costs estimated from the code (float divides and square roots
 * ~14 cycles, the rest of the FPU ~1-3, see each line). One factor then
 * scales cycles to time on the calculator: the lab's start view measured
 * REN 6-7 ms (update + render, no push) on a real N0120 (2026-11-30,
 * NOTES.md), so it's taken as LAB_REN_MS. That absorbs the clock and the
 * memory stalls (code and meshes run from external flash through the
 * cache). Every frame adds the display push, measured at 6.5 ms whatever
 * the scene. That cycle model got the calculator's average right but not
 * which frames are slow, so since 2026-12-02 the reported estimate is
 * device_stages: per-stage costs fitted to the calculator's own
 * fly-through timings (see k_device); the cycle model's total is still
 * printed for comparison, and its Gouraud, decal and filter shares.
 *
 * It's an estimate. The real number is the calculator's own fly-through
 * (title menu, FLY-THROUGH TEST), which times every frame with its clock.
 * Exits 1 if the worst frame is over BENCH_LIMIT_MS, the queue peaks above
 * R_TRIS_HEADROOM of R_MAX_TRIS, or a triangle or decal was
 * dropped.
 *
 * --camcorder flies with the camcorder filter on (camcorder.c): its work
 * (pixels graded, rows shifted) and the scanlines in the push's scale-up
 * are added with the same scale, and reported separately.
 *
 * The estimate is also split by stage, as the calculator's readout and
 * fly-through report split their timings (game/perf.h): averaged over the
 * flight, over PERF_WIN frames round the worst frame and round each
 * --around frame, and for the PERF_TOP worst frames. The fly-through
 * advances one frame's worth per rendered frame on both, so frame N is the
 * same view here and on the calculator.
 *
 * The adaptive draw distance (tuning.h ADAPT_*) is fed each frame's
 * estimate as the calculator feeds it its clock (--no-adapt: not). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#include "../game/camcorder.h"
#include "../game/game.h"
#include "../game/game_debug.h"
#include "../game/level.h"
#include "../game/park.h"
#include "../game/skyline.h"
#include "../game/perf.h"
#include "../game/render/raster.h"
#include "../game/tuning.h"

#define BENCH_LIMIT_MS 33.0
#define PUSH_MS 6.5      /* measured on the N0120, any scene */
#define LAB_REN_MS 6.5   /* measured: lab start view, update + render */

#define FX_CHROMA_CYCLES 6
/* Estimated Cortex-M7 cycles per unit of work. */
typedef struct {
  double fixed, verts, tris, meshes, queued, fills, scanned, covered, tests,
      written, fx_px, fx_rows, fx_shifted, scale_rows, g_queued, g_fills,
      g_rows, g_spans, g_scanned, g_fog, d_queued, d_tris, d_fills, d_rows,
      d_scanned, d_written, d_darkened, lit, g_written, fog_px, nofog_px,
      rows, fog_changes, fx_chroma;
} model_t;
static const model_t k_cycles = {
    /* fixed: per frame. 8 band clears (2400 colours + 4800 B of z each,
     * ~5000 cycles), two ticks of skater, tricks, rig IK and camera
     * (~10000 each), HUD */
    70000,
    /* verts: model and view-projection transforms (~28 multiplies, ~24
     * adds) and the outcode */
    100,
    /* tris: loading 3 vertices, a cross product and a dot for the
     * back-face test */
    50,
    /* meshes: bounding-sphere test, eye and light into model space, the
     * instance matrix */
    150,
    /* queued: front-facing and on screen: project 3 vertices (a divide
     * each), snap, queue (lighting it is `lit`, below) */
    230,
    /* fills: per triangle per band: bounds, edge and depth-plane setup
     * (a divide), stepping the plane down to the band */
    170,
    /* scanned: the edge-function step per pixel */
    6,
    /* covered: depth (multiply, convert, compare) */
    10,
    /* tests: a collider test in the park (park.c), some with a sqrt */
    40,
    /* written: won the depth test: the fog level (a divide), two stores.
     * Flat triangles only: a Gouraud pixel is charged g_written. (Flat
     * pixels nearer than the fog skip the divide, but the calibration was
     * fitted with this cost; see g_written.) */
    25,
    /* fx_px: camcorder grain + vignette + grade fused with the 2x scale
     * and the scanline (present.c, camcorder.c grade_span), per pixel: 25
     * instructions (arm-none-eabi-gcc 15.2 -Os: a noise byte, three
     * table lookups, the scanline's dimming, two 32-bit stores, the
     * loop), no spills; taken as 1 cycle each (no dual issue counted).
     * Before 2026-12-02 it was a 20-instruction filter pass in place,
     * then the backend's scale-up and an 11-instruction scanline. Plus
     * the horizontal softening (camcorder.c soften_row, VHS_SOFTEN,
     * 2026-12-02): two pixels a word, packed-RGB565 averages (4
     * instructions each, 3 a word at strength 1, 2 at 2), the neighbour
     * words assembled, a load and a store: 35 instructions per 4 pixels
     * at strength 1 (-Os), ~27 at 2 */
    25 + (VHS_SOFTEN == 1 ? 9 : VHS_SOFTEN == 2 ? 7 : 0),
    /* fx_rows: per row: the row's hash, up to 31 vignette spans (a call
     * and setup each), the overlay mask's 20 bytes checked */
    550,
    /* fx_shifted: a row the tracking glitch moves: the sine, a 320 B
     * memmove, the gap fill */
    300,
    /* scale_rows: per screen row, the plain 2x scale-up (present.c: 6
     * instructions a pixel and a 640 B copy). It's part of the measured
     * PUSH_MS (the backend did it then), so with the filter on, which
     * scales in its own pass, it's taken off the push (scale_rows < 0) */
    1120,
    /* Gouraud triangles (per-corner colours), on top of the flat costs
     * above (their pixels are counted in scanned and covered too; written
     * ones in g_written instead of written). Instruction counts from arm-none-eabi-gcc 15.2 -Os of
     * raster.c's loops, 1 cycle each as for the camcorder: */
    /* g_queued: two more corners lit, colour channels set up for the
     * clipper */
    80,
    /* g_fills: per triangle per band: three colour planes (unpack, 9
     * multiplies, 3 conversions) */
    70,
    /* g_rows: per row, on top of a flat row's work: the start colour (two
     * multiply-adds), the row's pointers, a few spilled locals (all rows
     * of a triangle and band are one call to gouraud_rows; it was a call
     * per row, 55, before 2026-12-02) */
    30,
    /* g_spans: per 4-pixel span: the colour masked out and packed, the
     * accumulators advanced, the span's pointers */
    30,
    /* g_scanned: per pixel: one more pointer stepped and compared */
    2,
    /* g_fog: per fogged span: the fog level and three channels blended
     * toward the sky. 45 with a divide for the level; since 2026-12-02
     * (perf step 5) the level is walked over exact thresholds (raster.c
     * fog_walk): ~6 instructions for the divide's ~20 */
    31,
    /* Decals (game.c draw_decals, raster.c r_draw_decal and the decal
     * rows), instruction counts as above: */
    /* d_queued: per decal drawn: culling in game.c, 4 corners into clip
     * space with outcodes, 16 palette entries lit (float multiplies) and
     * fogged */
    1200,
    /* d_tris: per screen triangle: 3 corners projected (a divide each),
     * snapped, bounds */
    150,
    /* d_fills: per triangle per band, on top of `fills`: 4 texture-plane
     * gradients, the depth bias */
    80,
    /* d_rows: per row: the start coordinates (two plane evaluations,
     * rounded), the call and its prologue (texture shifts and masks) */
    50,
    /* d_scanned: per pixel: the texel fetched (packed coordinates: two
     * shifts and masks, a byte load, the nibble), the steps, the loop: 17
     * instructions (arm-none-eabi-gcc 15.2 -Os) */
    17,
    /* d_written: opaque texel: depth (clamp, multiply, convert, compare
     * with the bias), the palette store: 14 */
    14,
    /* d_darkened: a darken decal's pixel: the colour read and multiplied
     * per channel instead of the store: 10 more */
    10,
    /* lit: a front face lit at run time (not prelit): normalise (sqrt +
     * divide), shade, scale the colour's channels. With `queued` this is
     * the 300 per triangle the calibration was fitted with (the lab's
     * meshes are all lit at run time); the city's level meshes come
     * prelit (baked by tools/gen-level.py) and skip it. */
    70,
    /* g_written: a Gouraud pixel that won the depth test: its two stores
     * and the count (3 instructions; the fog is per span, g_fog). Until
     * 2026-12-02 these were charged `written` (25, a per-pixel fog divide
     * gouraud_row doesn't do), which made Gouraud look ~45% dearer per
     * pixel than it is. */
    3,
    /* Perf step 5 (2026-12-02), as changes to the calibrated `written`
     * (25, fitted when every flat pixel's fog level took a divide) from
     * the -Os instruction counts before and after: */
    /* fog_px: a flat pixel written in a fogged triangle: the fog level by
     * comparing with the current level's bounds (11 instructions) instead
     * of a divide, subtract, multiply and convert (~13 + 14 for the
     * divide) */
    -16,
    /* nofog_px: a flat pixel written in an unfogged triangle: its own
     * loop, the colour in a register (no load of the shade's fields and
     * test of the palette) */
    -3,
    /* rows: a flat row: the three edge_span calls inlined (a call,
     * prologue and arguments each) */
    -30,
    /* fog_changes: a flat pixel whose fog level differs from the last
     * one's: the colour blended toward the sky (raster.c fog_mix: three
     * multiply-adds, three divides by a constant, the pack; ~30 with the
     * blend's per-triangle setup shared out) instead of a palette load.
     * Before 2026-12-02 fogged triangles took a 32-entry palette from a
     * 16-colour cache, uncounted here: with baked colour most missed,
     * ~250 rebuilds (~700 cycles each) a frame in the busiest views. */
    30,
    /* fx_chroma: a filtered pixel with chromatic aberration (camcorder.c
     * grade_span_ca, VHS_CHROMA): on top of fx_px, red and blue loaded
     * from either side, masked and shifted from their own words (+6
     * instructions, -Os), the spans split at the offset changes */
    FX_CHROMA_CYCLES,
};
/* Textured surfaces (milestone 10, raster.c draw_textured, tex_row):
 * instruction-count estimates for the cycle model, and their guessed
 * device costs (not yet measured on the calculator: refit from its
 * FLY-THROUGH TEST like k_device). */
typedef struct {
  double src, pieces, fills, rows, written;
} tex_model_t;
static const tex_model_t k_tex_cycles = {
    /* src: a textured source triangle: three edge decisions (two
     * reciprocals each, a square root when one splits), the stack */
    150,
    /* pieces: each piece past the first: outcodes, clip, 3 corners
     * projected (a divide each), snapped, coordinates moved by whole
     * textures (2 floors, 2 divides), queued */
    310,
    /* fills: per triangle per band, on top of `fills`: 4 texture-plane
     * gradients, the palette at the shade level */
    80,
    /* rows: u and v at both ends (4 plane evaluations, 3 reciprocals),
     * the steps, rounded; the call to tex_row and its masks (70); the mip
     * level (2026-12-02): u, v and their derivatives at the row's middle
     * (a reciprocal, ~14 multiply-adds), the log2 from the float's bits,
     * the level's offset and masks (+50) */
    120,
    /* written: on top of a flat unfogged pixel: the texel (shifts, masks,
     * a byte load, the nibble), the palette load: ~10 instructions */
    10,
};
/* On the calculator (us), by the device fit's ratios: a piece costs about
 * what a tested triangle does in XF; a textured row a flat one's plus its
 * ends' coordinates (3 divides), 0.5 us, and the mip level (+50 cycles,
 * scaled like the rest: +0.36); a texel + palette pixel ~10 cycles at the
 * pixel loops' rate. */
typedef struct {
  double src_us, piece_us, fill_us, row_us, px_us;
} tex_device_t;
static const tex_device_t k_tex_device = {1.5, 3.2, 0.8, 0.86, 0.035};

/* --------------------------------------------------- platform stubs ---- */

uint32_t platform_perf_micros(void) { return 0; }
static color_t s_fb[FB_H][FB_W]; /* the last frame pushed, at 1x */
void platform_present_scaled(int y, int h, const color_t *px) {
  for (int r = 0; r < h; r++)
    for (int x = 0; x < FB_W; x++)
      s_fb[y + r][x] = px[(size_t)r * SCREEN_SCALE * SCREEN_W + x * SCREEN_SCALE];
}
void platform_ram_info(uint32_t *s, uint32_t *w) { *s = *w = 0; }
uint32_t platform_save_read(void *buf, uint32_t max) {
  (void)buf, (void)max;
  return 0;
}
const char *platform_save_where(void) { return "TESTS"; }
bool platform_save_write(const void *buf, uint32_t len) {
  (void)buf, (void)len;
  return true;
}

typedef struct {
  double verts, tris, meshes, queued, fills, scanned, covered, tests,
      written, fx_px, fx_rows, fx_shifted, scale_rows, g_queued, g_fills,
      g_rows, g_spans, g_scanned, g_fog, d_queued, d_tris, d_fills, d_rows,
      d_scanned, d_written, d_darkened, lit, g_written, fog_px, nofog_px,
      rows, fog_changes, fx_chroma;
  /* textured surfaces */
  double t_src, t_pieces, t_fills, t_rows, t_written;
  /* shadow overlays (their setups are in fills) and the sky's sun */
  double s_rows, s_scanned, s_written, sky_sun_px, sky_haze_px;
  /* the skyline: panorama columns worked out, pixels checked */
  double sky_work, sky_line_px;
} work_t;

/* The skyline (game/skyline.c), cycle model: per screen column (when the
 * level has panoramas) the ray, its pseudo-angle, four rows projected (a
 * divide each), three colour mixes: ~340 instructions; per column per
 * panorama blended: two columns' heights over their distances (two
 * divides each) and colours unpacked, ~130. Single-precision -Os counts,
 * 1 cycle each; doubled on the calculator below (its tables are in
 * flash, like the meshes whose costs came out several times their
 * instructions). Its rows (raster.c skyline_row): ~4 a pixel checked. */
static double s_sky_ms; /* the last stages()' skyline share, ms */
static double sky_cycles(const work_t *w) {
  return (w->sky_work > 0 ? 340.0 * FB_W : 0.0) + 130.0 * w->sky_work +
         4.0 * w->sky_line_px;
}
#define SKY_DEVICE_K 2.0

/* The textured surfaces' share (cycle model), split XF / RA. */
static double t_xf_cycles(const work_t *w) {
  return k_tex_cycles.src * w->t_src +
         k_tex_cycles.pieces * (w->t_pieces - w->t_src);
}
static double t_ra_cycles(const work_t *w) {
  return k_tex_cycles.fills * w->t_fills + k_tex_cycles.rows * w->t_rows +
         k_tex_cycles.written * w->t_written;
}

/* The decals' share. */
static double d_cycles(const model_t *m, const work_t *w) {
  return m->d_queued * w->d_queued + m->d_tris * w->d_tris +
         m->d_fills * w->d_fills + m->d_rows * w->d_rows +
         m->d_scanned * w->d_scanned + m->d_written * w->d_written +
         m->d_darkened * w->d_darkened;
}

/* The Gouraud share. */
static double g_cycles(const model_t *m, const work_t *w) {
  return m->g_queued * w->g_queued + m->g_fills * w->g_fills +
         m->g_written * w->g_written +
         m->g_rows * w->g_rows + m->g_spans * w->g_spans +
         m->g_scanned * w->g_scanned + m->g_fog * w->g_fog;
}

/* The camcorder filter's share. */
static double fx_cycles(const model_t *m, const work_t *w) {
  return m->fx_px * w->fx_px + m->fx_rows * w->fx_rows +
         m->fx_shifted * w->fx_shifted + m->fx_chroma * w->fx_chroma;
}

/* A frame's estimate split by stage (game/perf.h), ms. The fixed cost
 * (ticks, band clears, HUD) and the park's tests go to PS_UPDATE; the
 * push's fixed PUSH_MS (less the plain scale-up when the filter's pass
 * scales) to PS_PUSH. */
static void stages(const model_t *m, const work_t *w, double scale,
                   double out[PS_N]) {
  const double k = scale / 1e6;
  out[PS_UPDATE] = (m->fixed + m->tests * w->tests) * k;
  out[PS_SCENE] = (m->verts * w->verts + m->tris * w->tris +
                   m->meshes * w->meshes + m->queued * w->queued +
                   m->lit * w->lit + m->g_queued * w->g_queued +
                   m->d_queued * w->d_queued + m->d_tris * w->d_tris +
                   t_xf_cycles(w) + sky_cycles(w)) * k;
  s_sky_ms = sky_cycles(w) * k;
  out[PS_RASTER] = (t_ra_cycles(w) + m->fills * w->fills + m->scanned * w->scanned +
                    m->covered * w->covered +
                    m->written * (w->written - w->g_written) +
                    m->fog_px * w->fog_px + m->nofog_px * w->nofog_px +
                    m->rows * w->rows + m->fog_changes * w->fog_changes +
                    g_cycles(m, w) - m->g_queued * w->g_queued) * k;
  out[PS_DECALS] = (d_cycles(m, w) - m->d_queued * w->d_queued -
                    m->d_tris * w->d_tris) * k;
  out[PS_POST] = fx_cycles(m, w) * k;
  out[PS_HUD] = 0.0;
  out[PS_PUSH] = PUSH_MS + m->scale_rows * w->scale_rows * k;
}

static double cycles(const model_t *m, const work_t *w) {
  return m->fixed + m->verts * w->verts + m->tris * w->tris +
         m->meshes * w->meshes + m->queued * w->queued + m->fills * w->fills +
         m->scanned * w->scanned + m->covered * w->covered +
         m->tests * w->tests + m->written * (w->written - w->g_written) +
         fx_cycles(m, w) + m->scale_rows * w->scale_rows +
         g_cycles(m, w) + d_cycles(m, w) + m->lit * w->lit +
         m->fog_px * w->fog_px + m->nofog_px * w->nofog_px +
         m->rows * w->rows + m->fog_changes * w->fog_changes +
         t_xf_cycles(w) + t_ra_cycles(w) + sky_cycles(w);
}

static bool s_camcorder; /* --camcorder */
static bool s_night;     /* --night */
static bool s_fx_on;     /* the filter is on (not in the calibration) */

/* Fitted to the calculator (2026-12-02, NOTES.md): the fly-through's
 * stage times (FLY-THROUGH TEST, band heights 15 and 8: the flight's
 * averages, a 32-frame window, 20 single frames) against this bench's
 * counts for the same frames, least squares, no negative terms. The cycle
 * model above got the average right but not the shape: on the calculator
 * a triangle's setup, its rows and the transform cost several times what
 * their instructions suggest, and pixels much less (memory stalls are
 * the likely reason: code and meshes run from external flash; not
 * proven). Single frames came from a 1 ms clock, so the fit is rough
 * (rms 1.7 ms on raster, 1.0 on transform); the flight's average and the
 * window fit within 0.15 ms. Refit when the calculator's numbers move. */
typedef struct {
  double xf_tri;              /* PS_SCENE, us per triangle tested */
  double ra_fill, ra_row, ra_px; /* PS_RASTER, us per triangle x band set
                                  * up, per row (flat or Gouraud), per
                                  * pixel scanned */
  double up_k, de_k, fx_k;    /* the cycle model's PS_UPDATE, PS_DECALS,
                               * PS_POST scaled to the calculator's
                               * averages (0.2, 0.2, 3.2 ms) */
  double scale_ms;            /* the plain 2x scale-up (filter off), the
                               * cycle model's 1.13 ms by fx_k */
  double push_ms;             /* PS_PUSH: 24 pushes of 5 rows, measured */
} device_t;
static const device_t k_device = {3.229, 3.734, 1.311, 0.053, 0.2 / 0.70,
                                  0.2 / 0.13, 3.2 / 4.61, 1.13 * 3.2 / 4.61,
                                  5.7};

/* A frame's stages on the calculator (ms) from its work and the cycle
 * model's stages (model). */
static void device_stages(const work_t *w, const double model[PS_N],
                          double out[PS_N]) {
  const device_t *d = &k_device;
  out[PS_UPDATE] = model[PS_UPDATE] * d->up_k;
  const tex_device_t *t = &k_tex_device;
  out[PS_SCENE] = (d->xf_tri * w->tris + t->src_us * w->t_src +
                   t->piece_us * (w->t_pieces - w->t_src)) / 1000.0 +
                  s_sky_ms * SKY_DEVICE_K;
  out[PS_RASTER] = (d->ra_fill * w->fills + t->fill_us * w->t_fills +
                    d->ra_row * (w->rows + w->g_rows + w->t_rows) +
                    t->row_us * w->t_rows + d->ra_px * w->scanned +
                    t->px_us * w->t_written) / 1000.0;
  /* Overlays and the sun as decal-like work at the fitted rates: a row
   * like a flat row, a pixel stepped like a flat pixel scanned and a
   * darkened one about as much again; the sun's glow, ~3 pixels' worth. */
  out[PS_DECALS] = model[PS_DECALS] * d->de_k +
                   (d->ra_row * w->s_rows +
                    d->ra_px * (w->s_scanned + w->s_written +
                                3.0 * w->sky_sun_px + w->sky_haze_px)) /
                       1000.0;
  out[PS_POST] = s_fx_on ? model[PS_POST] * d->fx_k : d->scale_ms;
  out[PS_HUD] = 0.0;
  out[PS_PUSH] = d->push_ms;
}

/* One frame of whatever the game is doing: two ticks, then the render.
 * Returns its work. */

static work_t work_of(uint32_t tests);

/* The work of a render just done, with no ticks. */
static work_t frame_work(void) { return work_of(0); }

static work_t frame(buttons_t held) {
  park_stat_tests = 0;
  for (int t = 0; t < TICKS_PER_FRAME; t++) game_update(held);
  uint32_t tests = park_stat_tests;
  game_render();
  return work_of(tests);
}

static work_t work_of(uint32_t tests) {
  const r_stats_t *st = r_stats();
  work_t w = {st->verts, st->tris_tested, st->meshes, st->tris_queued,
              st->fills, st->px_scanned, st->pixels_covered, tests,
              st->px_written, 0, 0, 0, 0, st->g_queued, st->g_fills,
              st->g_rows, st->g_spans, st->g_scanned, st->g_fog,
              st->d_queued, st->d_tris, st->d_fills, st->d_rows,
              st->d_scanned, st->d_written, st->d_darkened, st->tris_lit,
              st->g_written, st->px_fog,
              (double)st->px_written - st->g_written - st->px_fog - st->t_written,
              st->rows, st->fog_changes, 0,
              0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  w.t_src = st->t_src;
  w.t_pieces = st->t_pieces;
  w.t_fills = st->t_fills;
  w.t_rows = st->t_rows;
  w.t_written = st->t_written;
  w.s_rows = st->s_rows;
  w.s_scanned = st->s_scanned;
  w.s_written = st->s_written;
  w.sky_sun_px = st->sky_sun_px;
  w.sky_haze_px = st->sky_haze_px;
  w.sky_line_px = st->sky_line_px;
  w.sky_work = skyline_work();
  if (s_fx_on) {
    const camfx_stats_t *fx = camfx_stats();
    w.fx_px = fx->px;
    w.fx_rows = fx->px / FB_W;
    w.fx_shifted = fx->rows_shifted;
    w.fx_chroma = fx->px_chroma;
    w.scale_rows = -FB_H; /* the filter's pass scales */
  }
  return w;
}

/* ------------------------------------------------------------ bench ---- */

/* --oracle FRAME: at that frame of the flight, which level chunks change
 * nothing on screen (drawn without each one in turn), and what the frame
 * would cost without all of them: the most any chunk culling could save
 * there. */
/* A frame's total on the calculator, ms (device_stages). */
static double device_ms(const model_t *m, const work_t *w, double scale) {
  double model_st[PS_N], st[PS_N], ms = 0;
  stages(m, w, scale, model_st);
  device_stages(w, model_st, st);
  for (int k = 0; k < PS_N; k++) ms += st[k];
  return ms;
}

static void oracle(const model_t *m, double scale, const level_t *lv) {
  static uint8_t all[64], keep[64];
  static color_t ref[FB_H][FB_W];
  const int n = lv->n_chunks;
  memset(all, 0xFF, sizeof all);
  game_debug_chunk_filter(all);
  game_render();
  work_t w0 = frame_work();
  memcpy(ref, s_fb, sizeof ref);
  memcpy(keep, all, sizeof keep);
  int hidden = 0, drawn = 0;
  /* The dearest chunks: what dropping each one alone saves. */
  enum { TOPC = 8 };
  int top_c[TOPC];
  double top_ms[TOPC];
  bool top_hid[TOPC];
  int n_top = 0;
  const double ms0 = device_ms(m, &w0, scale);
  for (int c = 0; c < n; c++) {
    uint8_t one[64];
    memcpy(one, all, sizeof one);
    one[c >> 3] &= (uint8_t)~(1u << (c & 7));
    game_debug_chunk_filter(one);
    game_render();
    {
      const work_t wc = frame_work();
      const double save = ms0 - device_ms(m, &wc, scale);
      int at = n_top;
      while (at > 0 && top_ms[at - 1] < save) at--;
      if (at < TOPC) {
        const int last = n_top < TOPC ? n_top : TOPC - 1;
        for (int i = last; i > at; i--) {
          top_c[i] = top_c[i - 1];
          top_ms[i] = top_ms[i - 1];
          top_hid[i] = top_hid[i - 1];
        }
        top_c[at] = c;
        top_ms[at] = save;
        top_hid[at] = !memcmp(ref, s_fb, sizeof ref);
        if (n_top < TOPC) n_top++;
      }
    }
    if (!memcmp(ref, s_fb, sizeof ref)) {
      /* No change: hidden, unless it drew nothing anyway. */
      if (getenv("BENCH_ORACLE_LIST") && r_stats()->tris_queued < w0.queued)
        printf("      hidden but drawn: chunk %d (%.0f queued)\n", c,
               w0.queued - r_stats()->tris_queued);
      game_debug_chunk_filter(all);
      keep[c >> 3] &= (uint8_t)~(1u << (c & 7));
      hidden++;
    } else {
      drawn++;
    }
  }
  game_debug_chunk_filter(keep);
  game_render();
  work_t w1 = frame_work();
  const bool same = !memcmp(ref, s_fb, sizeof ref);
  printf("    oracle: %d chunks change the image, %d don't; without those: "
         "%.0f -> %.0f queued, %.0f -> %.0f px covered, %.2f -> %.2f ms "
         "(image %s)\n", drawn, hidden, w0.queued, w1.queued, w0.covered,
         w1.covered, ms0, device_ms(m, &w1, scale),
         same ? "unchanged" : "CHANGED");
  for (int i = 0; i < n_top; i++) {
    const lvl_chunk_t *ch = &lv->chunks[top_c[i]];
    printf("      chunk %3d at %4.0f,%4.0f (r %2.0f): %.2f ms%s\n", top_c[i],
           ch->cx, ch->cz, ch->radius, top_ms[i],
           top_hid[i] ? " (hidden: changes nothing)" : "");
  }
  game_debug_chunk_filter(NULL);
}

/* --shimmer: how much textured surfaces flicker. Slow camera moves in the
 * plaza (a pan, a dolly), each frame rendered again with its textured
 * pixels marked (r_debug_tex_mark). Prints the mean absolute change
 * between consecutive frames (0..255 a channel, averaged over R, G, B)
 * over the pixels textured in both: lower is steadier. */
static color_t s_shim[3][FB_H][FB_W]; /* two frames, and the flat one */
static uint8_t s_shim_mask[2][FB_H][FB_W]; /* textured pixels */
static bool s_shim_tex = true;
static void shim_view(const float e[3], const float l[3], int slot) {
  game_debug_frame_time(0);
  game_debug_view(e, l);
  game_render();
  memcpy(s_shim[slot], s_fb, sizeof s_fb);
  r_debug_tex_mark(true);
  game_render();
  memcpy(s_shim[2], s_fb, sizeof s_fb);
  r_debug_tex_mark(false);
}
static void shim_take(const float e[3], const float l[3], int slot) {
  shim_view(e, l, slot);
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++)
      s_shim_mask[slot][y][x] = s_shim[2][y][x] == R_TEX_MARK;
}
static double shim_diff(int a, int b, double *frac) {
  double sum = 0;
  long n = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      if (!s_shim_mask[a][y][x] || !s_shim_mask[b][y][x]) continue;
      const color_t p = s_shim[a][y][x], q = s_shim[b][y][x];
      const int dr = abs((int)((p >> 11) & 31) - (int)((q >> 11) & 31)) * 255 / 31;
      const int dg = abs((int)((p >> 5) & 63) - (int)((q >> 5) & 63)) * 255 / 63;
      const int db = abs((int)(p & 31) - (int)(q & 31)) * 255 / 31;
      sum += (dr + dg + db) / 3.0;
      n++;
    }
  *frac = (double)n / (FB_W * FB_H);
  return n ? sum / n : 0;
}
/* --shot EX,EY,EZ LX,LY,LZ OUT.ppm: one view of the level (eye, look-at
 * point) saved as a PPM, textured as the game draws it. */
static void write_ppm(const char *path, color_t fb[FB_H][FB_W]) {
  FILE *o = fopen(path, "wb");
  if (!o) return;
  fprintf(o, "P6 %d %d 255\n", FB_W, FB_H);
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      const color_t c = fb[y][x];
      const unsigned char px[3] = {(unsigned char)(((c >> 11) & 31) * 255 / 31),
                                   (unsigned char)(((c >> 5) & 63) * 255 / 63),
                                   (unsigned char)((c & 31) * 255 / 31)};
      fwrite(px, 1, 3, o);
    }
  fclose(o);
}
static float s_shot_reach = 1.0f; /* --reach */
static float s_shot_lod = 1.0f;   /* --lod */
static double s_shot_scale;        /* the device scale, for its estimate */
static work_t work_of(uint32_t tests);
static double device_ms(const model_t *m, const work_t *w, double scale);
static int shot(const char *level, const char *eye, const char *look,
                const char *out) {
  float e[3], l[3];
  if (sscanf(eye, "%f,%f,%f", &e[0], &e[1], &e[2]) != 3 ||
      sscanf(look, "%f,%f,%f", &l[0], &l[1], &l[2]) != 3)
    return 2;
  game_init(0);
  game_set_quirks(false); /* neutral riders, as replays */
  game_set_camcorder(s_camcorder);
  game_set_night(s_night);
  game_debug_fly(level);
  game_debug_textures(s_shim_tex);
  game_debug_lod_scale(s_shot_lod);
  game_debug_frame_time(0);
  game_debug_view(e, l);
  /* --reach auto (0): as the game would settle, each frame's estimate fed
   * back as its time */
  if (s_shot_reach <= 0.0f) {
    s_fx_on = s_camcorder;
    for (int i = 0; i < 300; i++) {
      game_render();
      const work_t w = work_of(0);
      game_debug_frame_time((int64_t)(device_ms(&k_cycles, &w, s_shot_scale) * 1000.0));
    }
    game_debug_frame_time(ADAPT_FAST_US + 1000); /* holds */
  }
  /* --reach K: slow frames until the adaptive draw distance is down to K */
  else if (s_shot_reach < 1.0f) {
    game_debug_frame_time(ADAPT_SLOW_US + 5000);
    for (int i = 0; i < 400 && game_debug_reach() > s_shot_reach; i++)
      game_render();
    game_debug_frame_time(ADAPT_FAST_US + 1000); /* holds */
  }
  game_render(); /* twice: lens flares go by the last frame's sun */
  game_render();
  write_ppm(out, s_fb);
  const work_t w = work_of(0);
  printf("shot: %u triangles queued of R_MAX_TRIS %d, estimated N0120 "
         "frame %.1f ms (render and push, no updates), reach %.0f%%\n",
         (unsigned)r_stats()->tris_queued, R_MAX_TRIS,
         device_ms(&k_cycles, &w, s_shot_scale), game_debug_reach() * 100.0f);
  return 0;
}

static int shimmer(const char *level, const char *dump) {
  game_init(0);
  game_set_quirks(false); /* neutral riders, as replays */
  game_debug_textures(s_shim_tex);
  game_set_camcorder(false);
  game_debug_fly(level);
  /* Pan: standing in the plaza, eye 1.7 m up, looking 10 m ahead and
   * down at the ground, turning 0.25 degrees a frame (7.5 deg/s). */
  double pan = 0, pan_frac = 0, dolly = 0, dolly_frac = 0;
  int np = 0, nd = 0;
  for (int f = 0; f <= 240; f++) {
    const float a = (float)((-30.0 + 0.25 * f) * 3.14159265 / 180.0);
    const float e[3] = {-14.0f, 1.7f, 22.0f};
    const float l[3] = {e[0] + 10.0f * m_sinf(a), 0.0f, e[2] - 10.0f * m_cosf(a)};
    shim_take(e, l, f & 1);
    if (dump && f % 40 == 0) {
      char path[512];
      snprintf(path, sizeof path, "%s/pan_%03d.ppm", dump, f);
      write_ppm(path, s_shim[f & 1]);
    }
    if (f) {
      double fr;
      pan += shim_diff(0, 1, &fr);
      pan_frac += fr;
      np++;
    }
  }
  /* Dolly: walking north across the plaza at 1.5 m/s (5 cm a frame),
   * eye 2.5 m up, looking 12 m ahead at the ground. */
  for (int f = 0; f <= 120; f++) {
    const float e[3] = {4.0f, 2.5f, 24.0f - 0.05f * (float)f};
    const float l[3] = {e[0], 0.0f, e[2] - 12.0f};
    shim_take(e, l, f & 1);
    if (f) {
      double fr;
      dolly += shim_diff(0, 1, &fr);
      dolly_frac += fr;
      nd++;
    }
  }
  printf("shimmer %s: mean abs change of textured pixels between frames "
         "(0..255; lower = steadier)\n", level);
  printf("  slow pan   %.2f  (%d frame pairs, %.0f%% of the screen textured)\n",
         pan / np, np, 100.0 * pan_frac / np);
  printf("  slow dolly %.2f  (%d frame pairs, %.0f%% of the screen textured)\n",
         dolly / nd, nd, 100.0 * dolly_frac / nd);
  return 0;
}

int main(int argc, char **argv) {
  const char *level = "city", *csv = NULL;
  int around[8], n_around = 0, oracles[16], n_oracle = 0;
  bool adapt = true, pvs = true, tex = true, shim = false;
  float lod_bias = TEX_LOD_BIAS;
  int lod_dither = TEX_LOD_DITHER;
  const char *dump = NULL;
  char **shot_args = NULL;
  float lod_k = 1.0f;
  float area[4];
  bool have_area = false;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--csv") && i + 1 < argc) csv = argv[++i];
    else if (!strcmp(argv[i], "--around") && i + 1 < argc && n_around < 8)
      around[n_around++] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--oracle") && i + 1 < argc && n_oracle < 16)
      oracles[n_oracle++] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--camcorder")) s_camcorder = true;
    else if (!strcmp(argv[i], "--night")) s_night = true;
    else if (!strcmp(argv[i], "--shimmer")) shim = true;
    else if (!strcmp(argv[i], "--shot") && i + 3 < argc) {
      shot_args = &argv[i + 1];
      i += 3;
    }
    else if (!strcmp(argv[i], "--mip") && i + 2 < argc) {
      lod_bias = (float)atof(argv[++i]);
      lod_dither = atoi(argv[++i]);
      game_debug_tex_lod(lod_bias, lod_dither);
    }
    else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
    else if (!strcmp(argv[i], "--no-adapt")) adapt = false;
    else if (!strcmp(argv[i], "--no-pvs")) pvs = false;
    else if (!strcmp(argv[i], "--area") && i + 1 < argc) {
      if (sscanf(argv[++i], "%f,%f,%f,%f", &area[0], &area[1], &area[2], &area[3]) != 4)
        return 2;
      have_area = true;
    }
    else if (!strcmp(argv[i], "--reach") && i + 1 < argc)
      s_shot_reach = !strcmp(argv[i + 1], "auto") ? 0.0f : (float)atof(argv[i + 1]), i++;
    else if (!strcmp(argv[i], "--no-tex")) tex = false;
    else if (!strcmp(argv[i], "--tex-far") && i + 1 < argc)
      game_debug_tex_far((float)atof(argv[++i]));
    else if (!strcmp(argv[i], "--slab") && i + 1 < argc)
      r_debug_tex_slab((float)atof(argv[++i]));
    else if (!strcmp(argv[i], "--lod") && i + 1 < argc)
      lod_k = (float)atof(argv[++i]);
    else level = argv[i];
  }
  s_shim_tex = tex;
  if (shim) {
    s_shim_tex = tex;
    return shimmer(level, dump);
  }

  /* The device scale: the lab's start view on the calculator (measured
   * without the camcorder filter, which defaults to on). */
  game_init(0);
  game_set_quirks(false); /* neutral riders, as replays */
  game_set_camcorder(false);
  if (!game_start_level("lab")) return 2;
  work_t lab = frame(0);
  /* LAB_REN_MS was measured on the code before perf step 5: scale with
   * the model of that code (no fog walk, edge_span calls, g_fog 45). */
  model_t then = k_cycles;
  then.fog_px = then.nofog_px = then.rows = then.fog_changes = 0;
  then.g_fog = 45;
  double lab_cycles = cycles(&then, &lab);
  double scale = LAB_REN_MS * 1e6 / lab_cycles; /* ns per cycle */
  if (shot_args) {
    s_shot_scale = scale;
    s_shot_lod = lod_k;
    return shot(level, shot_args[0], shot_args[1], shot_args[2]);
  }

  game_init(0);
  game_set_quirks(false); /* neutral riders, as replays */
  game_debug_fly(level);
  if (!pvs) game_debug_pvs(false);
  if (!tex) game_debug_textures(false);
  game_debug_lod_scale(lod_k);
  game_set_camcorder(s_camcorder);
  game_set_night(s_night);
  s_fx_on = s_camcorder;
  double fx_worst = 0, fx_sum = 0, g_worst = 0, g_sum = 0, d_worst = 0,
         d_sum = 0, d_max = 0;
  FILE *out = csv ? fopen(csv, "w") : NULL;
  if (out) fprintf(out, "frame,est_ms,tris,queued,scanned,covered,tests,eye_x,eye_z,decal_ms\n");
  double worst = 0, sum = 0;
  int worst_f = 0, n = 0;
  enum { MAXF = 100000 };
  static double st_ms[MAXF][PS_N + 1]; /* stages, total */
  static float eye_xz[MAXF][2];
  uint32_t max_queued = 0, dropped = 0, t_peak = 0, t_flat = 0;
  double t_pieces_max = 0;
  work_t worst_w;
  memset(&worst_w, 0, sizeof worst_w);
  double prev_ms = 0, min_reach = 1, cyc_worst = 0, cyc_sum = 0;
  int pulled = 0;
  uint32_t d_tris_max = 0;
  double fog_sum = 0;
  /* LOD (game_debug_lod_trace): each group's level and fade, this frame
   * and the last; pops: a group seen both frames whose place moved
   * POP_STEPS or more (half a fade) in one frame, i.e. it switched or
   * appeared without fading. Triangles at each level (instances' meshes,
   * before culling). */
  enum { POP_STEPS = R_DITHER_ALL / 2, MAX_GROUPS = 4096 };
  static uint8_t trace[2][MAX_GROUPS];
  const level_t *lvd = level_by_name(level);
  const int n_groups = lvd->n_groups < MAX_GROUPS ? lvd->n_groups : MAX_GROUPS;
  long pops = 0, fading = 0, lvl_groups[4] = {0}, lvl_tris[4] = {0};
  long worst_q_tris[4] = {0};
  uint32_t worst_q = 0;
  while (!game_debug_fly_done() && n < MAXF) {
    if (have_area) {
      float e[3], l[3];
      game_debug_fly_view(e, l);
      if (e[0] < area[0] || e[0] > area[2] || e[2] < area[1] || e[2] > area[3]) {
        for (int t = 0; t < TICKS_PER_FRAME; t++) game_update(0);
        game_debug_skip_frame();
        continue;
      }
    }
    game_debug_lod_trace(trace[n & 1], n_groups);
    /* The adaptive draw distance reads the last frame's time: here, its
     * estimate (the calculator: its clock). */
    game_debug_frame_time(adapt ? (int64_t)(prev_ms * 1000.0) : 0);
    work_t w = frame(0);
    if (game_debug_reach() < min_reach) min_reach = game_debug_reach();
    pulled += game_debug_reach() < 1.0f;
    fog_sum += game_debug_fog_end();
    for (int i = 0; i < n_oracle; i++)
      if (oracles[i] == n) {
        printf("  frame %d:\n", n);
        oracle(&k_cycles, scale, level_by_name(level));
        /* Put the frame's own stats back. */
        game_render();
        w = work_of((uint32_t)w.tests);
      }
    /* The cycle model's estimate (kept for comparison), then the
     * calculator's (fitted to it; the one reported). */
    const double cyc_ms = cycles(&k_cycles, &w) * scale / 1e6 + PUSH_MS;
    if (cyc_ms > cyc_worst) cyc_worst = cyc_ms;
    cyc_sum += cyc_ms;
    double model_st[PS_N];
    stages(&k_cycles, &w, scale, model_st);
    device_stages(&w, model_st, st_ms[n]);
    double ms = 0;
    for (int k = 0; k < PS_N; k++) ms += st_ms[n][k];
    prev_ms = ms;
    st_ms[n][PS_N] = ms;
    {
      float e[3], l[3];
      game_debug_fly_view(e, l);
      eye_xz[n][0] = e[0];
      eye_xz[n][1] = e[2];
    }
    double fx_ms = fx_cycles(&k_cycles, &w) * scale / 1e6;
    if (fx_ms > fx_worst) fx_worst = fx_ms;
    fx_sum += fx_ms;
    double g_ms = g_cycles(&k_cycles, &w) * scale / 1e6;
    if (g_ms > g_worst) g_worst = g_ms;
    g_sum += g_ms;
    double d_ms = d_cycles(&k_cycles, &w) * scale / 1e6;
    if (d_ms > d_worst) d_worst = d_ms;
    d_sum += d_ms;
    if (w.d_queued > d_max) d_max = w.d_queued;
    if (r_stats()->d_tris > d_tris_max) d_tris_max = r_stats()->d_tris;
    const r_stats_t *st = r_stats();
    dropped += st->decals_dropped;
    {
      const uint8_t *cur = trace[n & 1], *prev = trace[(n & 1) ^ 1];
      long tl[4] = {0};
      for (int g = 0; g < n_groups; g++) {
        if (cur[g] == 0xFF) continue;
        const int lvl = cur[g] / R_DITHER_ALL, t = cur[g] % R_DITHER_ALL;
        if (n > 0 && prev[g] != 0xFF) {
          const int d = (int)cur[g] - (int)prev[g];
          if (d >= POP_STEPS || -d >= POP_STEPS) pops++;
        }
        fading += t > 0;
        lvl_groups[lvl]++;
        if (lvl > 2) continue;
        const lvl_group_t *gr = &lvd->groups[g];
        for (int i = gr->first; i < gr->first + gr->n; i++) {
          const unsigned m = lvd->insts[i].lods;
          if ((m >> lvl & 1) || (t && lvl < 2 && (m >> (lvl + 1) & 1)))
            tl[lvl] += lvd->insts[i].mesh->n_tris;
        }
      }
      for (int k = 0; k < 4; k++) lvl_tris[k] += tl[k];
      if (st->tris_queued > worst_q) {
        worst_q = st->tris_queued;
        for (int k = 0; k < 4; k++) worst_q_tris[k] = tl[k];
      }
    }
    if (st->tris_queued > max_queued) max_queued = st->tris_queued;
    if (st->t_queued > t_peak) t_peak = st->t_queued;
    if (w.t_pieces > t_pieces_max) t_pieces_max = w.t_pieces;
    t_flat += st->t_flat;
    dropped += st->tris_dropped;
    if (ms > worst) {
      worst = ms;
      worst_f = n;
      worst_w = w;
    }
    sum += ms;
    if (out) {
      float eye[3], look[3];
      game_debug_fly_view(eye, look);
      fprintf(out, "%d,%.2f,%.0f,%.0f,%.0f,%.0f,%.0f,%.1f,%.1f,%.3f\n", n, ms,
              w.tris, w.queued, w.scanned, w.covered, w.tests, eye[0],
              eye[2], d_ms);
    }
    n++;
  }
  if (out) fclose(out);
  printf("bench %s%s: %d frames along the fly path%s\n", level,
         s_camcorder ? " (camcorder filter on)" : "", n,
         have_area ? " (those in --area)" : "");
  printf("  estimated N0120 frame: worst %.1f ms (frame %d), average %.1f ms"
         " (limit %.0f)\n", worst, worst_f, n ? sum / n : 0, BENCH_LIMIT_MS);
  printf("  (cycle model, before the fit to the calculator: worst %.1f, "
         "average %.1f)\n", cyc_worst, n ? cyc_sum / n : 0);
  if (adapt)
    printf("  adaptive draw distance: down to %.0f%%, pulled in for %d frames "
           "(--no-adapt: off)\n", min_reach * 100.0, pulled);
  printf("  draw distance (fog end) drawn: %.0f m on average\n", n ? fog_sum / n : 0);
  printf("  worst frame's work: %.0f tris tested, %.0f queued, %.0f px "
         "scanned, %.0f covered, %.0f written, %.0f park tests\n", worst_w.tris,
         worst_w.queued, worst_w.scanned, worst_w.covered, worst_w.written,
         worst_w.tests);
  printf("  (cycle model) Gouraud shading: %.2f ms a frame (worst %.2f; %.0f of the worst "
         "frame's pixels), included above\n", n ? g_sum / n : 0, g_worst,
         worst_w.g_scanned);
  printf("  textured: worst frame %.0f source tris -> %.0f pieces, %.0f "
         "fills, %.0f rows, %.0f px written; busiest frame %.0f pieces, "
         "side array peak %u of %d (%u drawn flat)\n", worst_w.t_src,
         worst_w.t_pieces, worst_w.t_fills, worst_w.t_rows,
         worst_w.t_written, t_pieces_max, t_peak, R_MAX_TEX_TRIS, t_flat);
  printf("  (cycle model) decals: %.2f ms a frame (worst %.2f; at most %.0f at once, "
         "%.0f of the worst frame's pixels drawn), included above\n",
         n ? d_sum / n : 0, d_worst, d_max, worst_w.d_written);
  printf("  decal triangles: peak %u of R_MAX_DECAL_TRIS %d\n", d_tris_max,
         R_MAX_DECAL_TRIS);
  if (s_camcorder)
    printf("  (cycle model) camcorder filter + 2x scale: %.2f ms a frame (worst %.2f), "
           "less %.2f the plain scale-up would take in the push, included "
           "above\n", n ? fx_sum / n : 0, fx_worst,
           k_cycles.scale_rows * FB_H * scale / 1e6);
  /* By stage: the whole flight, round the worst frame (and any --around
   * frames), and the worst frames. */
  {
    printf("  by stage, ms:        ");
    for (int k = 0; k < PS_N; k++) printf(" %6s", k_perf_short[k]);
    printf("  total\n");
    double avg[PS_N + 1] = {0};
    for (int f = 0; f < n; f++)
      for (int k = 0; k <= PS_N; k++) avg[k] += st_ms[f][k] / (n ? n : 1);
    printf("    average            ");
    for (int k = 0; k <= PS_N; k++) printf(" %6.2f", avg[k]);
    printf("\n");
    int centres[1 + 8], n_c = 0;
    centres[n_c++] = worst_f;
    for (int i = 0; i < n_around && n_c < 9; i++) centres[n_c++] = around[i];
    for (int c = 0; c < n_c; c++) {
      int a = centres[c] - (PERF_WIN / 2 - 1), b = centres[c] + PERF_WIN / 2;
      if (a < 0) a = 0;
      if (b > n - 1) b = n - 1;
      double win[PS_N + 1] = {0};
      for (int f = a; f <= b; f++)
        for (int k = 0; k <= PS_N; k++) win[k] += st_ms[f][k] / (b - a + 1);
      printf("    frames %4d-%4d    ", a, b);
      for (int k = 0; k <= PS_N; k++) printf(" %6.2f", win[k]);
      printf("  (%s %d, eye %.0f,%.0f)\n", c ? "around" : "worst",
             centres[c], centres[c] < n ? eye_xz[centres[c]][0] : 0,
             centres[c] < n ? eye_xz[centres[c]][1] : 0);
    }
    /* The PERF_TOP worst frames (a frame only counts once). */
    static char taken[MAXF];
    memset(taken, 0, sizeof taken);
    for (int i = 0; i < PERF_TOP && i < n; i++) {
      int best = -1;
      for (int f = 0; f < n; f++)
        if (!taken[f] && (best < 0 || st_ms[f][PS_N] > st_ms[best][PS_N]))
          best = f;
      taken[best] = 1;
      printf("    worst #%-2d frame %4d", i + 1, best);
      for (int k = 0; k <= PS_N; k++) printf(" %6.2f", st_ms[best][k]);
      printf("  (eye %.0f,%.0f)\n", eye_xz[best][0], eye_xz[best][1]);
    }
  }
  printf("  triangle queue: peak %u of R_MAX_TRIS %d, %u dropped (triangles "
         "and decals)\n",
         max_queued, R_MAX_TRIS, dropped);
  printf("  LOD: groups a frame at levels 0/1/2/culled %.0f/%.0f/%.0f/%.0f, "
         "fading %.1f; their triangles %.0f/%.0f/%.0f (at the queue's peak "
         "%ld/%ld/%ld)\n",
         (double)lvl_groups[0] / n, (double)lvl_groups[1] / n,
         (double)lvl_groups[2] / n, (double)lvl_groups[3] / n,
         (double)fading / n, (double)lvl_tris[0] / n, (double)lvl_tris[1] / n,
         (double)lvl_tris[2] / n, worst_q_tris[0], worst_q_tris[1],
         worst_q_tris[2]);
  printf("  pop-in: %ld LOD switches or appearances without a fade (a group's "
         "place jumping %d+ of %d steps in a frame)\n",
         pops, POP_STEPS, R_DITHER_ALL);
  printf("  (scale: the lab start view, %.0f tris tested, %.0f px covered, "
         "%.0f k cycles = %.1f ms, i.e. %.0f effective MHz)\n", lab.tris,
         lab.covered, lab_cycles / 1e3, LAB_REN_MS,
         lab_cycles / (LAB_REN_MS * 1e3));
  int bad = worst > BENCH_LIMIT_MS || dropped ||
            max_queued > R_TRIS_HEADROOM * R_MAX_TRIS;
  if (bad)
    printf("FAIL: over the frame-time limit, triangles dropped, or the "
           "queue's peak above %.0f%% of R_MAX_TRIS\n",
           R_TRIS_HEADROOM * 100.0f);
  return bad;
}
