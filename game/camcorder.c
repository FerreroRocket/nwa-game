#include "camcorder.h"

#include <string.h>

#include "render/math3d.h"
#include "render/text.h"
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

/* Grain: a table of channel offsets (green: twice them), read from a
 * random place each row, new each frame. NOISE_N + FB_W entries, so a
 * row's run never wraps. */
#define NOISE_N 1024
static int8_t s_noise[NOISE_N + FB_W];

static struct {
  uint32_t t;
  bool wobble;
  float centre; /* row at the middle of the rolling band */
  float phase;
  float half;   /* half the band's rows */
  float amp;    /* its biggest shift, pixels */
  bool glitch;  /* camfx_glitch: snow at the band's edges too */
} s_fr;
static camfx_stats_t s_stats;

/* Chromatic aberration (VHS_CHROMA): the row as spans of one offset d,
 * left to right (red read from x - d, blue from x + d; d < 0 on the left
 * half), built once; x0 of the entry after the last is FB_W. */
#if VHS_CHROMA_MAX < 0 || VHS_CHROMA_MAX > 8 || (VHS_CHROMA_MAX & 1)
#error "VHS_CHROMA_MAX must be even, 0..8"
#endif
#define CA_PAD VHS_CHROMA_MAX /* pixels of padding either side of the row */
static struct {
  int16_t x0;
  int8_t d;
} s_ca[2 * VHS_CHROMA_MAX + 2];
static int s_n_ca;
static bool s_chroma; /* some span has d != 0 */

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
  /* 8 levels, -VHS_GRAIN .. +VHS_GRAIN, evenly likely. */
  for (int i = 0; i < NOISE_N + FB_W; i++) {
    const uint32_t k = hash32((uint32_t)(i % NOISE_N) * 0x9E3779B9u + 0xC0FFEEu) >> 29;
    s_noise[i] = (int8_t)round_i(((float)k - 3.5f) / 3.5f * (float)VHS_GRAIN);
  }
  /* Aberration spans: the offset at a pixel's centre, rounded. */
  s_n_ca = 0;
  s_chroma = false;
  for (int x = 0, prev = 1 << 20; x < FB_W; x++) {
    int d = round_i(VHS_CHROMA * ((float)x + 0.5f - hx) / hx);
    d = d < -VHS_CHROMA_MAX ? -VHS_CHROMA_MAX
        : d > VHS_CHROMA_MAX ? VHS_CHROMA_MAX : d;
    if (d) s_chroma = true;
    if (d == prev) continue;
    s_ca[s_n_ca].x0 = (int16_t)x;
    s_ca[s_n_ca].d = (int8_t)d;
    s_n_ca++;
    prev = d;
  }
  s_ca[s_n_ca].x0 = FB_W;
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
  s_fr.glitch = false;
  s_fr.half = 0.5f * (float)VHS_WOBBLE_ROWS;
  s_fr.amp = (float)VHS_WOBBLE_PX;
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

void camfx_glitch(float k) {
  if (k <= 0.0f) return;
  if (k > 1.0f) k = 1.0f;
  /* A band up to three times as tall rolling up the screen four times
   * a second, shifted up to four times as far. */
  s_fr.wobble = true;
  s_fr.glitch = true;
  s_fr.half = 0.5f * (float)VHS_WOBBLE_ROWS * (1.0f + 2.0f * k);
  s_fr.amp = (float)VHS_WOBBLE_PX * (1.0f + 3.0f * k);
  const uint32_t period = TICK_HZ / 4;
  const float p = (float)(s_fr.t % period) / (float)period;
  s_fr.centre = (float)FB_H + s_fr.half - p * ((float)FB_H + 2.0f * s_fr.half);
  s_fr.phase = (float)s_fr.t * 1.7f;
}

int camfx_wobble_row(int y) {
  if (!s_fr.wobble) return 0;
  const float half = s_fr.half;
  float d = (float)y + 0.5f - s_fr.centre;
  if (d < 0.0f) d = -d;
  if (d >= half) return 0;
  float env = 1.0f - d / half;
  return round_i(s_fr.amp * env * m_sinf(0.7f * (float)y + s_fr.phase));
}

#define EDGE_FILL RGB565(12, 10, 14)
#define SNOW RGB565(230, 230, 220)

/* A quarter of each RGB565 channel (rounded down), in place: subtracting
 * up to 3 of these never borrows across channels. */
#define QUARTER_MASK 0x39E7u

/* Grain + grade of n pixels at one vignette level, scaled 2x into the
 * panel row `top` and the scanline row `bot` (two pixels per 32-bit
 * store). The hot loop: a noise byte, one table lookup per channel, the
 * scanline's dimming. */
static void grade_span(const color_t *src, const int8_t *noise, int n,
                       const grade_t *gr, uint32_t *top, uint32_t *bot) {
  const uint16_t *const tr = gr->r + PAD, *const tg = gr->g + 2 * PAD,
                        *const tb = gr->b + PAD;
  for (const color_t *end = src + n; src < end; src++) {
    const int g = *noise++;
    const uint32_t p = *src;
    const uint32_t c = (uint32_t)(tr[(int)(p >> 11) + g] |
                                  tg[(int)((p >> 5) & 63) + 2 * g] |
                                  tb[(int)(p & 31) + g]);
    const uint32_t d = c - (uint32_t)VHS_SCANLINE * ((c >> 2) & QUARTER_MASK);
    *top++ = c | c << 16;
    *bot++ = d | d << 16;
  }
}

/* grade_span with chromatic aberration: red from d pixels to the left
 * (d < 0: to the right), blue from d to the right, green in place. Two
 * more loads and masks a pixel. */
static void grade_span_ca(const color_t *src, const int8_t *noise, int n,
                          const grade_t *gr, uint32_t *top, uint32_t *bot,
                          int d) {
  const uint16_t *const tr = gr->r + PAD, *const tg = gr->g + 2 * PAD,
                        *const tb = gr->b + PAD;
  for (const color_t *end = src + n; src < end; src++) {
    const int g = *noise++;
    const uint32_t r = src[-d], p = *src, b = src[d];
    const uint32_t c = (uint32_t)(tr[(int)(r >> 11) + g] |
                                  tg[(int)((p >> 5) & 63) + 2 * g] |
                                  tb[(int)(b & 31) + g]);
    const uint32_t e = c - (uint32_t)VHS_SCANLINE * ((c >> 2) & QUARTER_MASK);
    *top++ = c | c << 16;
    *bot++ = e | e << 16;
  }
}

/* Pixels [x0, x1) of the row at one vignette level, split at the
 * aberration spans; *k is the span holding x0 (calls go left to right,
 * so it only moves forward). */
static void grade_range(const color_t *in, const int8_t *noise, int x0,
                        int x1, const grade_t *gr, uint32_t *top,
                        uint32_t *bot, int *k) {
  while (x0 < x1) {
    while (s_ca[*k + 1].x0 <= x0) (*k)++;
    const int e = s_ca[*k + 1].x0 < x1 ? s_ca[*k + 1].x0 : x1;
    const int d = s_ca[*k].d;
    if (d) {
      grade_span_ca(in + x0, noise + x0, e - x0, gr, top + x0, bot + x0, d);
      s_stats.px_chroma += (uint32_t)(e - x0);
    } else {
      grade_span(in + x0, noise + x0, e - x0, gr, top + x0, bot + x0);
    }
    x0 = e;
  }
}

/* Horizontal softening (VHS_SOFTEN), a pass before the grade: each pixel
 * blended with its left and right neighbours, 1/4 each (VHS_SOFTEN 2) or
 * 1/8 each (1). Two pixels at a time in a 32-bit word, blended with the
 * packed-RGB565 average: (a & b) + (((a ^ b) & ~low bits) >> 1) halves
 * every channel at once without unpacking; the second average rounds up
 * where the first rounded down, so there's no drift darker. The row's
 * ends repeat their edge pixel. Overlays are drawn from the unsoftened
 * row. */
#if VHS_SOFTEN < 0 || VHS_SOFTEN > 2
#error "VHS_SOFTEN must be 0, 1 or 2"
#endif
#define HALF_MASK 0xF7DEF7DEu /* each channel's low bit cleared, x2 */
/* The row the grade reads (softened, or copied for the aberration), with
 * CA_PAD pixels either side repeating its end pixels. */
static uint32_t s_soft[FB_W / 2 + CA_PAD];
#define ROW ((color_t *)(void *)s_soft + CA_PAD)

static inline uint32_t avg_dn(uint32_t a, uint32_t b) {
  return (a & b) + (((a ^ b) & HALF_MASK) >> 1);
}
static inline uint32_t avg_up(uint32_t a, uint32_t b) {
  return (a | b) - (((a ^ b) & HALF_MASK) >> 1);
}

#if VHS_SOFTEN == 2
#define SOFT(l, c, r) avg_up(c, avg_dn(l, r))
#else
#define SOFT(l, c, r) avg_up(c, avg_dn(c, avg_dn(l, r)))
#endif

static inline uint32_t ld32(const color_t *p) {
  uint32_t v;
  memcpy(&v, p, sizeof v);
  return v;
}

static __attribute__((noinline)) const color_t *soften_row(const color_t *src) {
  uint32_t *out = s_soft + CA_PAD / 2;
  /* Words: pixels 2i (low half) and 2i + 1. A word's left neighbours
   * are (the last word's high, its own low), its right ones (its own
   * high, the next word's low). The row's ends repeat their pixel. */
  uint32_t a = ld32(src), prev = a << 16;
  const color_t *const end = src + FB_W - 4;
  for (; src < end; src += 4, out += 2) {
    const uint32_t b = ld32(src + 2), c = ld32(src + 4);
    out[0] = SOFT((prev >> 16) | (a << 16), a, (a >> 16) | (b << 16));
    out[1] = SOFT((a >> 16) | (b << 16), b, (b >> 16) | (c << 16));
    prev = b;
    a = c;
  }
  const uint32_t b = ld32(src + 2), c = b >> 16;
  out[0] = SOFT((prev >> 16) | (a << 16), a, (a >> 16) | (b << 16));
  out[1] = SOFT((a >> 16) | (b << 16), b, (b >> 16) | (c << 16));
  return ROW;
}

void camfx_prepare(const surface_t *band) {
  if (!s_fr.wobble) return;
  for (int r = 0; r < band->h; r++) {
    const int y = band->y0 + r;
    color_t *row = band->px + r * FB_W;
    const int sh = camfx_wobble_row(y);
    if (sh > 0) {
      memmove(row + sh, row, (size_t)(FB_W - sh) * sizeof(color_t));
      for (int x = 0; x < sh; x++) row[x] = EDGE_FILL;
      if (band->mask) surf_mask_span(band, y, 0, sh);
    } else if (sh < 0) {
      memmove(row, row - sh, (size_t)(FB_W + sh) * sizeof(color_t));
      for (int x = FB_W + sh; x < FB_W; x++) row[x] = EDGE_FILL;
      if (band->mask) surf_mask_span(band, y, FB_W + sh, FB_W);
    }
    if (sh) s_stats.rows_shifted++;
    /* A line of snow through the band's middle. */
    float d = (float)y + 0.5f - s_fr.centre;
    if (s_fr.glitch) { /* snow at the band's edges too */
      const float e = d < 0.0f ? -d : d;
      if (e > s_fr.half - 2.0f && e < s_fr.half) d = 0.0f;
    }
    if (d > -1.0f && d < 1.0f) {
      uint32_t rnd = hash32(s_fr.t * 0x85EBCA6Bu ^ (uint32_t)y);
      for (int x = 0; x < FB_W; x++) {
        rnd = rnd * 1664525u + 1013904223u;
        if ((rnd >> 28) < 5) {
          row[x] = SNOW;
          if (band->mask) surf_mask_span(band, y, x, x + 1);
        }
      }
    }
  }
}

void camfx_row(const color_t *src, const uint8_t *mask, int y,
               color_t *out) {
  uint32_t *top = (uint32_t *)(void *)out,
           *bot = (uint32_t *)(void *)(out + SCREEN_W);

  const int8_t *noise =
      s_noise + hash32(s_fr.t * 0x9E3779B9u ^ (uint32_t)y * 0x85EBCA6Bu) %
                    NOISE_N;
  /* Spans of one vignette level, left to right: level l covers [left[l +
   * 1], left[l]) of the left half and its mirror on the right; the middle
   * (level 0, no vignette) is one span. */
  const uint8_t *left = s_left[y];
  int x = 0;
  const color_t *in = src;
  if (VHS_SOFTEN) in = soften_row(src);
  if (s_chroma) {
    color_t *row = ROW;
    if (!VHS_SOFTEN) memcpy(row, src, FB_W * sizeof(color_t));
    for (int i = 1; i <= CA_PAD; i++) {
      row[-i] = row[0];
      row[FB_W - 1 + i] = row[FB_W - 1];
    }
    in = row;
  }
  int k = 0;
#define GRADE(n, gr)                                                     \
  (s_chroma ? grade_range(in, noise, x, x + (n), gr, top, bot, &k)       \
            : grade_span(in + x, noise + x, n, gr, top + x, bot + x))
  for (int l = VHS_LEVELS - 1; l > 0; l--) {
    const int n = left[l] - left[l + 1];
    if (!n) continue;
    GRADE(n, &s_grade[l]);
    x += n;
  }
  {
    const int n = FB_W - 2 * x;
    GRADE(n, &s_grade[0]);
    x += n;
  }
  for (int l = 1; l < VHS_LEVELS; l++) {
    const int n = left[l] - left[l + 1];
    if (!n) continue;
    GRADE(n, &s_grade[l]);
    x += n;
  }
#undef GRADE
  s_stats.px += FB_W;
  /* Overlays (HUD, snow, the glitch's gap) unfiltered, as drawn. */
  if (mask) {
    for (int b = 0; b < SURF_MASK_W; b++) {
      if (!mask[b]) continue;
      for (int k = 0; k < 8; k++) {
        if (!(mask[b] >> k & 1)) continue;
        const uint32_t c = src[b * 8 + k];
        const uint32_t d =
            c - (uint32_t)VHS_SCANLINE * ((c >> 2) & QUARTER_MASK);
        top[b * 8 + k] = c | c << 16;
        bot[b * 8 + k] = d | d << 16;
      }
    }
  }
}

const camfx_stats_t *camfx_stats(void) { return &s_stats; }

void camfx_debug_no_wobble(void) { s_fr.wobble = false; }
