#include "perf.h"

#include <string.h>

const char *const k_perf_short[PS_N] = {"UP", "XF", "RA", "DE", "FX", "HU",
                                        "PU"};
const char *const k_perf_long[PS_N] = {"UPDATE", "TRANSFORM", "RASTER",
                                       "DECALS", "SCALE+FX",  "HUD",
                                       "PUSH"};

static uint32_t s_acc[PS_N];
static uint16_t s_ring[PERF_FRAMES][PS_N + 1]; /* stages, then the total */
static uint32_t s_ring_i, s_last_total;
static uint16_t s_last[PS_N]; /* the last closed frame's stages */

/* Fly-through: the frames so far, the last PERF_WIN of them (for the
 * window round the worst), and the record. */
static bool s_flying;
static struct {
  uint32_t frame;
  uint16_t st[PS_N + 1];
} s_recent[PERF_WIN];
static uint32_t s_win_due; /* frame at which the window is complete */
static bool s_win_open;
static perf_fly_t s_fly;

static uint16_t clamp16(uint32_t v) { return v > 65535u ? 65535u : (uint16_t)v; }

void perf_reset(void) {
  memset(s_acc, 0, sizeof s_acc);
  memset(s_ring, 0, sizeof s_ring);
  s_ring_i = 0;
  s_last_total = 0;
  memset(s_last, 0, sizeof s_last);
}

void perf_add(int stage, uint32_t us) { s_acc[stage] += us; }

uint32_t perf_now(int stage) { return s_acc[stage]; }

void perf_end_frame(uint32_t total) {
  for (int i = 0; i < PS_N; i++) s_ring[s_ring_i][i] = clamp16(s_acc[i]);
  s_ring[s_ring_i][PS_N] = clamp16(total);
  s_ring_i = (s_ring_i + 1) % PERF_FRAMES;
  s_last_total = total;
  for (int i = 0; i < PS_N; i++) s_last[i] = clamp16(s_acc[i]);
  memset(s_acc, 0, sizeof s_acc);
}

static uint32_t ring_avg(int k) {
  uint32_t sum = 0;
  for (int i = 0; i < PERF_FRAMES; i++) sum += s_ring[i][k];
  return sum / PERF_FRAMES;
}

uint32_t perf_avg(int stage) { return ring_avg(stage); }
uint32_t perf_avg_total(void) { return ring_avg(PS_N); }
uint32_t perf_last_total(void) { return s_last_total; }

void perf_fly_start(void) {
  memset(&s_fly, 0, sizeof s_fly);
  memset(s_recent, 0xFF, sizeof s_recent); /* frame: none yet */
  s_win_open = false;
  s_flying = true;
}

/* Sums the recent frames in the window round the worst frame (the frames
 * PERF_WIN / 2 - 1 before it to PERF_WIN / 2 after it, those flown). */
static void close_window(void) {
  const uint32_t worst = s_fly.top[0].frame;
  const uint32_t first = worst >= PERF_WIN / 2 - 1 ? worst - (PERF_WIN / 2 - 1)
                                                   : 0;
  s_fly.win_first = first;
  s_fly.win_n = s_fly.win_total = 0;
  memset(s_fly.win_sum, 0, sizeof s_fly.win_sum);
  for (int i = 0; i < PERF_WIN; i++) {
    const uint32_t f = s_recent[i].frame;
    if (f < first || f > worst + PERF_WIN / 2 || f >= s_fly.frames) continue;
    s_fly.win_n++;
    for (int k = 0; k < PS_N; k++) s_fly.win_sum[k] += s_recent[i].st[k];
    s_fly.win_total += s_recent[i].st[PS_N];
  }
  s_win_open = false;
}

void perf_fly_frame(uint32_t tris) {
  if (!s_flying) return;
  const uint32_t f = s_fly.frames;
  const uint32_t total = s_last_total;
  perf_rec_t r;
  r.frame = f;
  r.total = total;
  memcpy(r.st, s_last, sizeof r.st);

  for (int i = 0; i < PS_N; i++) s_fly.sum[i] += r.st[i];
  s_fly.sum_total += total;
  if (tris > s_fly.max_tris) s_fly.max_tris = tris;
  s_recent[f % PERF_WIN].frame = f;
  for (int i = 0; i < PS_N; i++) s_recent[f % PERF_WIN].st[i] = r.st[i];
  s_recent[f % PERF_WIN].st[PS_N] = clamp16(total);
  s_fly.frames = f + 1;

  /* Keep the PERF_TOP worst, worst first (ties: the earlier frame). */
  int at = s_fly.n_top;
  while (at > 0 && s_fly.top[at - 1].total < total) at--;
  if (at < PERF_TOP) {
    int last = s_fly.n_top < PERF_TOP ? s_fly.n_top : PERF_TOP - 1;
    for (int i = last; i > at; i--) s_fly.top[i] = s_fly.top[i - 1];
    s_fly.top[at] = r;
    if (s_fly.n_top < PERF_TOP) s_fly.n_top++;
    if (at == 0) {
      s_win_open = true;
      s_win_due = f + PERF_WIN / 2;
    }
  }
  if (s_win_open && f >= s_win_due) close_window();
}

void perf_fly_end(void) {
  if (!s_flying) return;
  if (s_win_open && s_fly.n_top) close_window();
  s_flying = false;
}

const perf_fly_t *perf_fly(void) { return &s_fly; }
