#include "camcorder.h"

#include <string.h>

#include "render/math3d.h"
#include "tuning.h"

#define PAD VHS_GRAIN_MAX
#if VHS_GRAIN < 0 || VHS_GRAIN > VHS_GRAIN_MAX
#error "VHS_GRAIN must be 0..VHS_GRAIN_MAX"
#endif
#if VHS_LEVELS < 2 || VHS_LEVELS > 256
#error "VHS_LEVELS must be 2..256"
#endif

/* One vignette level's grade: input channel (offset by the grain, so
 * indices run -PAD .. max + PAD) -> output bits already in place. */
typedef struct {
  uint16_t r[32 + 2 * PAD];
  uint16_t g[64 + 4 * PAD];
  uint16_t b[32 + 2 * PAD];
} grade_t;
static grade_t s_grade[VHS_LEVELS];

/* The vignette as spans: the level only grows towards the sides, and is
 * the same both sides of the centre, so row y's level is >= l for the
 * first s_left[y][l] pixels of the left half, and the last as many of the
 * right half. Each row is filtered as at most 2 * VHS_LEVELS - 1 spans of
 * one level (one set of tables) each. */
#define HALF_W (FB_W / 2)
static uint8_t s_left[FB_H][VHS_LEVELS + 1];

/* Grain: 3 random bits -> a channel offset (green: twice it). */
static int8_t s_noise[8];

static struct {
  uint32_t t;
  bool wobble;
  float centre; /* row at the middle of the rolling band */
  float phase;
} s_fr;
static camfx_stats_t s_stats;

static uint32_t hash32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  x ^= x >> 16;
  return x;
}

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static int round_i(float v) { return (int)(v >= 0.0f ? v + 0.5f : v - 0.5f); }

/* The grade of channel value v (0..1). */
static float grade(float v, float lift, float gain) {
  v = 0.5f + (v - 0.5f) * VHS_CONTRAST;
  return clamp01(lift + gain * clamp01(v));
}

static void fill_channel(uint16_t *tab, int max, int pad, float lift,
                         float gain, float shade, int shift) {
  for (int i = -pad; i <= max + pad; i++) {
    int in = i < 0 ? 0 : i > max ? max : i;
    float v = grade((float)in / (float)max, lift, gain) * shade;
    tab[i + pad] = (uint16_t)(round_i(v * (float)max) << shift);
  }
}

void camfx_init(void) {
  for (int l = 0; l < VHS_LEVELS; l++) {
    float shade = 1.0f - VHS_VIGNETTE * (float)l / (float)(VHS_LEVELS - 1);
    grade_t *gr = &s_grade[l];
    fill_channel(gr->r, 31, PAD, VHS_LIFT_R, VHS_GAIN_R, shade, 11);
    fill_channel(gr->g, 63, 2 * PAD, VHS_LIFT_G, VHS_GAIN_G, shade, 5);
    fill_channel(gr->b, 31, PAD, VHS_LIFT_B, VHS_GAIN_B, shade, 0);
  }
  /* Pixel (x, y)'s level: from its squared distance to the centre, 1 at
   * the corners (both axes in units of the half width, so the vignette is
   * round), eased in past VHS_VIGNETTE_START. */
  const float hx = 0.5f * (float)FB_W, hy = 0.5f * (float)FB_H;
  const float corner = 1.0f + (hy / hx) * (hy / hx);
  for (int y = 0; y < FB_H; y++) {
    const float dy = ((float)y + 0.5f - hy) / hx;
    for (int l = 0; l <= VHS_LEVELS; l++) s_left[y][l] = 0;
    for (int x = 0; x < HALF_W; x++) {
      const float dx = ((float)x + 0.5f - hx) / hx;
      const float q = (dx * dx + dy * dy) / corner;
      const float u =
          clamp01((q - VHS_VIGNETTE_START) / (1.0f - VHS_VIGNETTE_START));
      const float k = u * u * (3.0f - 2.0f * u); /* smoothstep */
      const int lv = round_i(k * (float)(VHS_LEVELS - 1));
      for (int l = 0; l <= lv; l++) s_left[y][l]++;
    }
  }
  for (int i = 0; i < 8; i++)
    s_noise[i] = (int8_t)round_i(((float)i - 3.5f) / 3.5f * (float)VHS_GRAIN);
  memset(&s_fr, 0, sizeof s_fr);
  memset(&s_stats, 0, sizeof s_stats);
}

void camfx_frame(uint32_t t) {
  s_fr.t = t;
  memset(&s_stats, 0, sizeof s_stats);
  /* Glitch windows of VHS_WOBBLE_EVERY s; each may hold one glitch, at a
   * random start, if its hash says so. t counts physics ticks. */
  const uint32_t win = (uint32_t)(VHS_WOBBLE_EVERY * (float)TICK_HZ);
  const uint32_t dur = (uint32_t)(VHS_WOBBLE_TIME * (float)TICK_HZ);
  const uint32_t w = t / win, h = hash32(w * 0x9E3779B9u + 0x5EEDu);
  s_fr.wobble = false;
  if ((float)(h & 0xFFFF) < VHS_WOBBLE_CHANCE * 65536.0f && win > dur) {
    uint32_t start = w * win + (h >> 16) % (win - dur);
    if (t >= start && t < start + dur) {
      float p = (float)(t - start) / (float)dur;
      /* Rolls from below the screen to above it. */
      const float half = 0.5f * (float)VHS_WOBBLE_ROWS;
      s_fr.centre = (float)FB_H + half - p * ((float)FB_H + 2.0f * half);
      s_fr.phase = (float)(t - start) * 0.9f;
      s_fr.wobble = true;
    }
  }
}

int camfx_wobble_row(int y) {
  if (!s_fr.wobble) return 0;
  const float half = 0.5f * (float)VHS_WOBBLE_ROWS;
  float d = (float)y + 0.5f - s_fr.centre;
  if (d < 0.0f) d = -d;
  if (d >= half) return 0;
  float env = 1.0f - d / half;
  return round_i((float)VHS_WOBBLE_PX * env *
                 m_sinf(0.7f * (float)y + s_fr.phase));
}

#define EDGE_FILL RGB565(12, 10, 14)
#define SNOW RGB565(230, 230, 220)

/* Grain + grade of n pixels at one vignette level. The hot loop: an LCG
 * step, then one table lookup per channel. Returns the LCG state. */
static uint32_t grade_span(color_t *px, int n, const grade_t *gr,
                           uint32_t rnd) {
  const uint16_t *const tr = gr->r + PAD, *const tg = gr->g + 2 * PAD,
                        *const tb = gr->b + PAD;
  for (color_t *end = px + n; px < end; px++) {
    rnd = rnd * 1664525u + 1013904223u;
    const int g = s_noise[rnd >> 29];
    const uint32_t p = *px;
    *px = (color_t)(tr[(int)(p >> 11) + g] |
                    tg[(int)((p >> 5) & 63) + 2 * g] | tb[(int)(p & 31) + g]);
  }
  return rnd;
}

void camfx_band(const surface_t *band) {
  for (int r = 0; r < band->h; r++) {
    const int y = band->y0 + r;
    color_t *row = band->px + r * FB_W;
    uint32_t rnd = hash32(s_fr.t * 0x9E3779B9u ^ (uint32_t)y * 0x85EBCA6Bu);
    /* Level l covers [left[l + 1], left[l]) of the left half and its
     * mirror on the right. */
    const uint8_t *left = s_left[y];
    for (int l = 0; l < VHS_LEVELS; l++) {
      const int a = left[l + 1], b = left[l];
      if (a == b) continue;
      rnd = grade_span(row + a, b - a, &s_grade[l], rnd);
      rnd = grade_span(row + FB_W - b, b - a, &s_grade[l], rnd);
    }
    s_stats.px += FB_W;

    if (!s_fr.wobble) continue;
    const int sh = camfx_wobble_row(y);
    if (sh > 0) {
      memmove(row + sh, row, (size_t)(FB_W - sh) * sizeof(color_t));
      for (int x = 0; x < sh; x++) row[x] = EDGE_FILL;
    } else if (sh < 0) {
      memmove(row, row - sh, (size_t)(FB_W + sh) * sizeof(color_t));
      for (int x = FB_W + sh; x < FB_W; x++) row[x] = EDGE_FILL;
    }
    if (sh) s_stats.rows_shifted++;
    /* A line of snow through the band's middle. */
    float d = (float)y + 0.5f - s_fr.centre;
    if (d > -1.0f && d < 1.0f) {
      for (int x = 0; x < FB_W; x++) {
        rnd = rnd * 1664525u + 1013904223u;
        if ((rnd >> 28) < 5) row[x] = SNOW;
      }
    }
  }
}

const camfx_stats_t *camfx_stats(void) { return &s_stats; }

void camfx_debug_no_wobble(void) { s_fr.wobble = false; }
