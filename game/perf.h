/* Frame timing by stage, for the debug readout and the fly-through
 * benchmark. Times come from platform_perf_micros() (1 ms resolution on the
 * calculator, so one frame's split is coarse; averages over many frames are
 * right). They feed the readout, the fly-through report and the adaptive
 * draw distance (game.c), never game state: headless runs read 0.
 *
 *   perf_add(stage, us)       during a frame, as each stage finishes
 *   perf_end_frame(total)     after the frame: into the readout's ring, and
 *                             into the fly-through record while one runs
 *
 * Stages (what each one times):
 *   PS_UPDATE  the frame's physics ticks (game_update)
 *   PS_SCENE   transform, cull, clip, project and queue (render_scene)
 *   PS_RASTER  sorting the queue, clearing bands, filling triangles
 *   PS_DECALS  filling decal triangles
 *   PS_POST    the 2x scale-up, with the camcorder filter fused in when
 *              it's on (present.c), and the filter's tracking glitch
 *   PS_HUD     overlays (HUD, menus, cards, this readout)
 *   PS_PUSH    the display push (platform_present_scaled) */
#ifndef GAME_PERF_H
#define GAME_PERF_H

#include <stdbool.h>
#include <stdint.h>

enum { PS_UPDATE, PS_SCENE, PS_RASTER, PS_DECALS, PS_POST, PS_HUD, PS_PUSH,
       PS_N };
/* Short names (readout, card columns): "UP", "XF", "RA", ... */
extern const char *const k_perf_short[PS_N];
/* Longer names (the card's stage table). */
extern const char *const k_perf_long[PS_N];

/* Frames the readout averages. The calculator's clock ticks in whole ms,
 * so each stage reads 0 or 1 ms at a time; since stages don't line up with
 * the ticks, the average over many is still right. */
#define PERF_FRAMES 32

void perf_reset(void);
void perf_add(int stage, uint32_t us);
/* This frame so far (the stage's accumulator). */
uint32_t perf_now(int stage);
/* Closes the frame: total = all its updates + render + push. */
void perf_end_frame(uint32_t total);
/* Readout averages over the last PERF_FRAMES frames, us. */
uint32_t perf_avg(int stage);
uint32_t perf_avg_total(void);
/* The last closed frame's total, us. */
uint32_t perf_last_total(void);

/* Fly-through record: every frame from perf_fly_start until perf_fly_end
 * (frame numbers count from 0). */
#define PERF_TOP 10 /* worst frames kept */
#define PERF_WIN 32 /* frames averaged around the worst one */
typedef struct {
  uint32_t frame, total;
  uint16_t st[PS_N]; /* us, clamped to 65535 */
} perf_rec_t;
typedef struct {
  uint32_t frames, max_tris;
  uint32_t sum_total, sum[PS_N];
  perf_rec_t top[PERF_TOP]; /* worst first */
  int n_top;
  /* Frames win_first .. win_first + win_n - 1 around the worst one,
   * summed (window complete once the fly-through passes it). */
  uint32_t win_first, win_n, win_total, win_sum[PS_N];
} perf_fly_t;

void perf_fly_start(void);
/* After perf_end_frame, for each frame flown: tris = triangles queued. */
void perf_fly_frame(uint32_t tris);
void perf_fly_end(void);
const perf_fly_t *perf_fly(void);

#endif
