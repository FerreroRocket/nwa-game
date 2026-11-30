/* PLACEHOLDER — not game code. A test pattern that proves the platform layer
 * works end to end (input reaches the game, frames animate, scaling is right).
 * Replace this file when game work starts. */
#include "game.h"

static uint32_t s_frame;
static int s_x, s_y;

void game_init(uint32_t seed) {
  (void)seed;
  s_frame = 0;
  s_x = FB_W / 2 - 4;
  s_y = FB_H / 2 - 4;
}

bool game_update(buttons_t held) {
  if (held & BTN_BACK) return false;
  if ((held & BTN_LEFT) && s_x > 0) s_x--;
  if ((held & BTN_RIGHT) && s_x < FB_W - 8) s_x++;
  if ((held & BTN_UP) && s_y > 0) s_y--;
  if ((held & BTN_DOWN) && s_y < FB_H - 8) s_y++;
  s_frame++;
  return true;
}

void game_render(color_t fb[FB_H][FB_W]) {
  /* Background gradient: checks the full 160x120 area and channel order. */
  for (int y = 0; y < FB_H; y++) {
    for (int x = 0; x < FB_W; x++) {
      fb[y][x] = RGB565(x * 255 / (FB_W - 1), y * 255 / (FB_H - 1), 64);
    }
  }
  /* 1-pixel border: checks nothing is cropped at the edges. */
  for (int x = 0; x < FB_W; x++) fb[0][x] = fb[FB_H - 1][x] = 0xFFFF;
  for (int y = 0; y < FB_H; y++) fb[y][0] = fb[y][FB_W - 1] = 0xFFFF;
  /* Sweeping bar: checks frames advance. */
  int bx = (int)(s_frame % FB_W);
  for (int y = FB_H - 6; y < FB_H - 2; y++) fb[y][bx] = 0x0000;
  /* Cursor: checks input reaches the game. */
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) fb[s_y + y][s_x + x] = 0xFFFF;
}
