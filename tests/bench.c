/* Frame-time benchmark: flies the camera along a level's fly path (the same
 * fly-through the title menu runs on the calculator) and estimates each
 * frame's time on the N0120 from the work it does.
 *
 *   build/test/bench [LEVEL] [--csv FILE] [--camcorder]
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
 * the scene.
 *
 * It's an estimate. The real number is the calculator's own fly-through
 * (title menu, FLY-THROUGH TEST), which times every frame with its clock.
 * Exits 1 if the worst frame is over BENCH_LIMIT_MS, the queue peaks above
 * R_TRIS_HEADROOM of R_MAX_TRIS, or a triangle was
 * dropped.
 *
 * --camcorder flies with the camcorder filter on (camcorder.c): its work
 * (pixels graded, rows shifted) and the scanlines in the push's scale-up
 * are added with the same scale, and reported separately. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../game/camcorder.h"
#include "../game/game.h"
#include "../game/game_debug.h"
#include "../game/park.h"
#include "../game/render/raster.h"

#define BENCH_LIMIT_MS 33.0
#define PUSH_MS 6.5      /* measured on the N0120, any scene */
#define LAB_REN_MS 6.5   /* measured: lab start view, update + render */

/* Estimated Cortex-M7 cycles per unit of work. */
typedef struct {
  double fixed, verts, tris, meshes, queued, fills, scanned, covered, tests,
      written, fx_px, fx_rows, fx_shifted, scan_rows;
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
    /* queued: front-facing and on screen: normalise (sqrt + divide),
     * shade, project 3 vertices (a divide each), snap, queue */
    300,
    /* fills: per triangle per band: bounds, edge and depth-plane setup
     * (a divide), stepping the plane down to the band */
    170,
    /* scanned: the edge-function step per pixel */
    6,
    /* covered: depth (multiply, convert, compare) */
    10,
    /* tests: a collider test in the park (park.c), some with a sqrt */
    40,
    /* written: won the depth test: the fog level (a divide), two stores */
    25,
    /* fx_px: camcorder grain + vignette + grade, per pixel: 20
     * instructions (arm-none-eabi-gcc 15.2 -Os: an LCG step, a noise
     * byte, three table lookups, the store, the loop), no spills; taken
     * as 1 cycle each (no dual issue counted) */
    20,
    /* fx_rows: per row: the row's hash, up to 31 vignette spans (a call
     * and setup each) */
    500,
    /* fx_shifted: a row the tracking glitch moves: the sine, a 320 B
     * memmove, the gap fill */
    300,
    /* scan_rows: per screen row, the scanline in the push's scale-up: 160
     * dimmed pixels (11 instructions each) instead of a 640 B memcpy */
    1700,
};
/* --------------------------------------------------- platform stubs ---- */

uint32_t platform_perf_micros(void) { return 0; }
void platform_present_rows(int y, int h, const color_t *rows) {
  (void)y, (void)h, (void)rows;
}
void platform_ram_info(uint32_t *s, uint32_t *w) { *s = *w = 0; }
uint32_t platform_save_read(void *buf, uint32_t max) {
  (void)buf, (void)max;
  return 0;
}
const char *platform_save_where(void) { return "TESTS"; }
void platform_set_scanlines(int quarters) { (void)quarters; }
bool platform_save_write(const void *buf, uint32_t len) {
  (void)buf, (void)len;
  return true;
}

typedef struct {
  double verts, tris, meshes, queued, fills, scanned, covered, tests,
      written, fx_px, fx_rows, fx_shifted, scan_rows;
} work_t;

/* The camcorder filter's share. */
static double fx_cycles(const model_t *m, const work_t *w) {
  return m->fx_px * w->fx_px + m->fx_rows * w->fx_rows +
         m->fx_shifted * w->fx_shifted + m->scan_rows * w->scan_rows;
}

static double cycles(const model_t *m, const work_t *w) {
  return m->fixed + m->verts * w->verts + m->tris * w->tris +
         m->meshes * w->meshes + m->queued * w->queued + m->fills * w->fills +
         m->scanned * w->scanned + m->covered * w->covered +
         m->tests * w->tests + m->written * w->written + fx_cycles(m, w);
}

/* One frame of whatever the game is doing: two ticks, then the render.
 * Returns its work. */
static bool s_camcorder; /* --camcorder */
static bool s_fx_on;     /* the filter is on (not in the calibration) */

static work_t frame(buttons_t held) {
  park_stat_tests = 0;
  for (int t = 0; t < TICKS_PER_FRAME; t++) game_update(held);
  uint32_t tests = park_stat_tests;
  game_render();
  const r_stats_t *st = r_stats();
  work_t w = {st->verts, st->tris_tested, st->meshes, st->tris_queued,
              st->fills, st->px_scanned, st->pixels_covered, tests,
              st->px_written, 0, 0, 0, 0};
  if (s_fx_on) {
    const camfx_stats_t *fx = camfx_stats();
    w.fx_px = fx->px;
    w.fx_rows = fx->px / FB_W;
    w.fx_shifted = fx->rows_shifted;
    w.scan_rows = FB_H;
  }
  return w;
}

/* ------------------------------------------------------------ bench ---- */

int main(int argc, char **argv) {
  const char *level = "city", *csv = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--csv") && i + 1 < argc) csv = argv[++i];
    else if (!strcmp(argv[i], "--camcorder")) s_camcorder = true;
    else level = argv[i];
  }

  /* The device scale: the lab's start view on the calculator (measured
   * without the camcorder filter, which defaults to on). */
  game_init(0);
  game_set_camcorder(false);
  if (!game_start_level("lab")) return 2;
  work_t lab = frame(0);
  double lab_cycles = cycles(&k_cycles, &lab);
  double scale = LAB_REN_MS * 1e6 / lab_cycles; /* ns per cycle */

  game_init(0);
  game_debug_fly(level);
  game_set_camcorder(s_camcorder);
  s_fx_on = s_camcorder;
  double fx_worst = 0, fx_sum = 0;
  FILE *out = csv ? fopen(csv, "w") : NULL;
  if (out) fprintf(out, "frame,est_ms,tris,queued,scanned,covered,tests,eye_x,eye_z\n");
  double worst = 0, sum = 0;
  int worst_f = 0, n = 0;
  uint32_t max_queued = 0, dropped = 0;
  work_t worst_w = {0};
  while (!game_debug_fly_done() && n < 100000) {
    work_t w = frame(0);
    double ms = cycles(&k_cycles, &w) * scale / 1e6 + PUSH_MS;
    double fx_ms = fx_cycles(&k_cycles, &w) * scale / 1e6;
    if (fx_ms > fx_worst) fx_worst = fx_ms;
    fx_sum += fx_ms;
    const r_stats_t *st = r_stats();
    if (st->tris_queued > max_queued) max_queued = st->tris_queued;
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
      fprintf(out, "%d,%.2f,%.0f,%.0f,%.0f,%.0f,%.0f,%.1f,%.1f\n", n, ms,
              w.tris, w.queued, w.scanned, w.covered, w.tests, eye[0],
              eye[2]);
    }
    n++;
  }
  if (out) fclose(out);
  printf("bench %s%s: %d frames along the fly path\n", level,
         s_camcorder ? " (camcorder filter on)" : "", n);
  printf("  estimated N0120 frame: worst %.1f ms (frame %d), average %.1f ms"
         " (limit %.0f)\n", worst, worst_f, n ? sum / n : 0, BENCH_LIMIT_MS);
  printf("  worst frame's work: %.0f tris tested, %.0f queued, %.0f px "
         "scanned, %.0f covered, %.0f written, %.0f park tests\n", worst_w.tris,
         worst_w.queued, worst_w.scanned, worst_w.covered, worst_w.written,
         worst_w.tests);
  if (s_camcorder)
    printf("  camcorder filter: %.2f ms a frame (worst %.2f; scanlines %.2f of "
           "it), included above\n", n ? fx_sum / n : 0, fx_worst,
           k_cycles.scan_rows * FB_H * scale / 1e6);
  printf("  triangle queue: peak %u of R_MAX_TRIS %d, %u dropped\n",
         max_queued, R_MAX_TRIS, dropped);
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
