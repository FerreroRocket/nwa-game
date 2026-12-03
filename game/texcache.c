#include "texcache.h"

#include <string.h>

#include "characters.h"
#include "render/raster.h"
#include "textures.h"

static uint8_t s_texels[TEX_RAM_BYTES];
static color_t s_pals[TPAL_COUNT][R_TEX_SHADES][16];
/* The level's textures, then the characters' (shirt art, faces: all in
 * flash, palettes pre-darkened by tools/gen-characters.py). */
static r_surftex_t s_tex[TEX_COUNT + CHAR_TEX_COUNT];

void texcache_init(void) {
  /* Palettes: shade level k is R_TEX_SHADE0 + k R_TEX_SHADE_STEP times
   * each colour, rounded, clamped, as RGB565. */
  for (int p = 0; p < TPAL_COUNT; p++)
    for (int k = 0; k < R_TEX_SHADES; k++) {
      const float f = R_TEX_SHADE0 + R_TEX_SHADE_STEP * (float)k;
      for (int i = 0; i < 16; i++) {
        int c[3];
        for (int ch = 0; ch < 3; ch++) {
          c[ch] = (int)((float)k_tex_pal[p][i][ch] * f + 0.5f);
          if (c[ch] > 255) c[ch] = 255;
        }
        s_pals[p][k][i] = RGB565(c[0], c[1], c[2]);
      }
    }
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
