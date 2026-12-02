#include "text.h"

/* Each glyph is 5 rows of 3 bits, top row in bits 14..12, left column = the
 * high bit of each row. */
static const struct {
  char c;
  uint16_t bits;
} k_glyphs[] = {
    {'!', 0x2482},
    {'?', 0x7282},
    {',', 0x0014},
    {'\'', 0x2400},
    {'(', 0x1491},
    {')', 0x4494},
    {'>', 0x4454},
    {'<', 0x1511},
    {'=', 0x0E38},
    {'%', 0x52A5},
    {'+', 0x05D0},
    {'-', 0x01C0},
    {'.', 0x0002},
    {'/', 0x12A4},
    {'0', 0x7B6F},
    {'1', 0x2C97},
    {'2', 0x73E7},
    {'3', 0x72CF},
    {'4', 0x5BC9},
    {'5', 0x79CF},
    {'6', 0x79EF},
    {'7', 0x7292},
    {'8', 0x7BEF},
    {'9', 0x7BCF},
    {':', 0x0410},
    {'A', 0x2BED},
    {'B', 0x6BAE},
    {'C', 0x3923},
    {'D', 0x6B6E},
    {'E', 0x79A7},
    {'F', 0x79A4},
    {'G', 0x396B},
    {'H', 0x5BED},
    {'I', 0x7497},
    {'J', 0x126A},
    {'K', 0x5BAD},
    {'L', 0x4927},
    {'M', 0x5FED},
    {'N', 0x6B6D},
    {'O', 0x2B6A},
    {'P', 0x6BA4},
    {'Q', 0x2B73},
    {'R', 0x6BAD},
    {'S', 0x388E},
    {'T', 0x7492},
    {'U', 0x5B6F},
    {'V', 0x5B6A},
    {'W', 0x5BFD},
    {'X', 0x5AAD},
    {'Y', 0x5A92},
    {'Z', 0x72A7},
};

static uint16_t glyph_bits(char c) {
  if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  for (unsigned i = 0; i < sizeof k_glyphs / sizeof k_glyphs[0]; i++)
    if (k_glyphs[i].c == c) return k_glyphs[i].bits;
  return 0;
}

int text_width(const char *s) {
  int n = 0;
  while (s[n]) n++;
  return n ? n * TEXT_ADVANCE - 1 : 0;
}

void text_draw(const surface_t *sf, int x, int y, const char *s,
               color_t color) {
  for (; *s; s++, x += TEXT_ADVANCE) {
    uint16_t bits = glyph_bits(*s);
    for (int row = 0; row < TEXT_GLYPH_H; row++) {
      int py = y + row;
      if (py < sf->y0 || py >= sf->y0 + sf->h) continue;
      color_t *line = &sf->px[(py - sf->y0) * FB_W];
      for (int col = 0; col < TEXT_GLYPH_W; col++) {
        int px = x + col;
        if (px < 0 || px >= FB_W) continue;
        if (bits & (1u << (14 - row * 3 - col))) {
          line[px] = color;
          if (sf->mask)
            sf->mask[(py - sf->y0) * SURF_MASK_W + px / 8] |=
                (uint8_t)(1u << (px & 7));
        }
      }
    }
  }
}

void text_draw_scaled(const surface_t *sf, int x, int y, const char *s,
                      color_t color, int scale) {
  for (; *s; s++, x += TEXT_ADVANCE * scale) {
    uint16_t bits = glyph_bits(*s);
    for (int row = 0; row < TEXT_GLYPH_H; row++)
      for (int col = 0; col < TEXT_GLYPH_W; col++)
        if (bits & (1u << (14 - row * 3 - col)))
          fill_rect(sf, x + col * scale, y + row * scale, scale, scale,
                    color);
  }
}

void fill_rect(const surface_t *sf, int x, int y, int w, int h,
               color_t color) {
  int x1 = x + w, y1 = y + h;
  if (x < 0) x = 0;
  if (y < sf->y0) y = sf->y0;
  if (x1 > FB_W) x1 = FB_W;
  if (y1 > sf->y0 + sf->h) y1 = sf->y0 + sf->h;
  for (int py = y; py < y1; py++) {
    for (int px = x; px < x1; px++) sf->px[(py - sf->y0) * FB_W + px] = color;
    if (sf->mask) surf_mask_span(sf, py, x, x1);
  }
}

void surf_mask_span(const surface_t *sf, int y, int x0, int x1) {
  uint8_t *m = sf->mask + (y - sf->y0) * SURF_MASK_W;
  for (int x = x0; x < x1; x++) m[x / 8] |= (uint8_t)(1u << (x & 7));
}
