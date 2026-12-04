#include "texcache.h"

#include <string.h>

#include "characters.h"
#include "render/raster.h"
#include "textures.h"
#include "tuning.h"

static uint8_t s_texels[TEX_RAM_BYTES];
static color_t s_pals[TPAL_COUNT][R_TEX_SHADES][16];
/* The level's textures, then the characters' (shirt art, faces: all in
 * flash, palettes pre-darkened by tools/gen-characters.py). */
static r_surftex_t s_tex[TEX_COUNT + CHAR_TEX_COUNT];

/* Shade level f's factor per channel: the light a surface that gets f
 * (luminance) of it has under the golden-hour sun (tuning.h SUN_*): the
 * ambient's cool tint plus as much of the warm sunlight as it takes to
 * reach f, scaled to luminance f. So shadowed (dark) levels are cool and
 * sunlit (bright) ones warm, matching the baked flat colours
 * (tools/gen-level.py light_factor). tools/gen-characters.py sun_tint is
 * the same. */
static void sun_tint(float f, float out[3], bool night) {
  const float A[3] = {SUN_AMBIENT * SUN_AMB_R, SUN_AMBIENT * SUN_AMB_G,
                      SUN_AMBIENT * SUN_AMB_B};
  const float S[3] = {(1.0f - SUN_AMBIENT) * SUN_LIGHT_R,
                      (1.0f - SUN_AMBIENT) * SUN_LIGHT_G,
                      (1.0f - SUN_AMBIENT) * SUN_LIGHT_B};
  /* the night: moonlit ambient, warmed by lamp light */
  const float NA[3] = {NIGHT_AMBIENT * NIGHT_AMB_R, NIGHT_AMBIENT * NIGHT_AMB_G,
                       NIGHT_AMBIENT * NIGHT_AMB_B};
  const float NS[3] = {LAMP_R, LAMP_G, LAMP_B};
  const float *a = night ? NA : A, *sl = night ? NS : S;
#define LUM(c) (0.299f * (c)[0] + 0.587f * (c)[1] + 0.114f * (c)[2])
  float s = (f - LUM(a)) / LUM(sl);
  if (s < 0.0f) s = 0.0f;
  float L[3];
  for (int i = 0; i < 3; i++) L[i] = a[i] + s * sl[i];
  const float k = f / LUM(L);
#undef LUM
  for (int i = 0; i < 3; i++) out[i] = L[i] * k;
}

/* Palettes: shade level k is R_TEX_SHADE0 + k R_TEX_SHADE_STEP times
 * each colour (tinted per channel, sun_tint), rounded, clamped, as
 * RGB565. */
static void build_palettes(bool night) {
  for (int p = 0; p < TPAL_COUNT; p++)
    for (int k = 0; k < R_TEX_SHADES; k++) {
      float f[3];
      sun_tint(R_TEX_SHADE0 + R_TEX_SHADE_STEP * (float)k, f, night);
      for (int i = 0; i < 16; i++) {
        int c[3];
        for (int ch = 0; ch < 3; ch++) {
          c[ch] = (int)((float)k_tex_pal[p][i][ch] * f[ch] + 0.5f);
          if (c[ch] > 255) c[ch] = 255;
        }
        s_pals[p][k][i] = RGB565(c[0], c[1], c[2]);
      }
    }
}

void texcache_set_night(bool night) { build_palettes(night); }

void texcache_init(void) {
  build_palettes(false);
  /* Texels with their mip levels: the plain textures copied to RAM, the
   * graffiti variants (few pixels a frame) read where they are. */
  size_t off = 0;
  for (int t = 0; t < TEX_COUNT; t++) {
    const tex_def_t *d = &k_tex_def[t];
    const unsigned n = d->wlog2 + d->hlog2 + 1u;
    size_t bytes = ((1u << n) - (1u << (n - 2u * (d->nlev - 1u)))) / 3u;
    if (d->nlev > 1) bytes += 2; /* the 2x2 average */
    if (d->ram) {
      memcpy(&s_texels[off], d->texels, bytes);
      s_tex[t].texels = &s_texels[off];
      off += bytes;
    } else {
      s_tex[t].texels = d->texels;
    }
    s_tex[t].pals = &s_pals[d->pal][0][0];
    s_tex[t].wlog2 = d->wlog2;
    s_tex[t].hlog2 = d->hlog2;
    s_tex[t].nlev = d->nlev;
  }
  for (int k = 0; k < CHAR_TEX_COUNT; k++) s_tex[TEX_COUNT + k] = k_char_tex[k];
  r_set_surface_textures(s_tex, TEX_COUNT + CHAR_TEX_COUNT);
}
