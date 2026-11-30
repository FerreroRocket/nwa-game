/* Host unit tests. Run with `make test`. No framework: CHECK() and a count. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../game/game.h"
#include "../platform/common/upscale.h"
#include "../platform/sdl/png.h"
#include "../platform/sdl/replay.h"

static int s_failures, s_checks;

#define CHECK(cond)                                              \
  do {                                                           \
    s_checks++;                                                  \
    if (!(cond)) {                                               \
      s_failures++;                                              \
      fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
    }                                                            \
  } while (0)

static void test_upscale(void) {
  static color_t fb[FB_H][FB_W];
  static color_t screen[SCREEN_W * SCREEN_H];
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) fb[y][x] = (color_t)(y * FB_W + x);
  upscale_frame((const color_t(*)[FB_W])fb, screen);
  int bad = 0;
  for (int y = 0; y < SCREEN_H; y++)
    for (int x = 0; x < SCREEN_W; x++)
      if (screen[y * SCREEN_W + x] != fb[y / SCREEN_SCALE][x / SCREEN_SCALE])
        bad++;
  CHECK(bad == 0);
}

static void test_png_checksums(void) {
  CHECK(png_crc32((const uint8_t *)"IEND", 4) == 0xAE426082u);
  CHECK(png_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);
  CHECK(png_adler32((const uint8_t *)"Wikipedia", 9) == 0x11E60398u);
}

static void test_png_file(void) {
  static color_t px[4 * 3];
  for (int i = 0; i < 12; i++) px[i] = (color_t)(i * 0x1111);
  const char *path = "build/test/tmp.png";
  CHECK(png_write_rgb565(path, px, 4, 3, 2));
  FILE *f = fopen(path, "rb");
  CHECK(f != NULL);
  if (!f) return;
  uint8_t buf[64];
  size_t n = fread(buf, 1, sizeof buf, f);
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fclose(f);
  remove(path);
  CHECK(n >= 33);
  CHECK(memcmp(buf, "\x89PNG\r\n\x1a\n", 8) == 0);
  CHECK(memcmp(buf + 12, "IHDR", 4) == 0);
  /* width 8, height 6 after scale 2 */
  CHECK(buf[19] == 8 && buf[23] == 6);
  /* sig 8 + IHDR 25 + IDAT (12 + 2 + 5 + raw + 4) + IEND 12 */
  long raw = (1 + 8 * 3) * 6;
  CHECK(size == 8 + 25 + (12 + 2 + 5 + raw + 4) + 12);
}

static void test_replay_parse(void) {
  replay_t r;
  char err[128];
  const char *text =
      "# comment\n"
      "seed 42\n"
      "3 -\n"
      "2 RO   # trailing comment\n"
      "\n"
      "1 LUDROBSAE\n";
  CHECK(replay_parse(text, &r, err, sizeof err));
  CHECK(r.has_seed && r.seed == 42);
  CHECK(r.n_runs == 3);
  CHECK(r.total_frames == 6);
  CHECK(replay_buttons_at(&r, 0) == 0);
  CHECK(replay_buttons_at(&r, 2) == 0);
  CHECK(replay_buttons_at(&r, 3) == (BTN_RIGHT | BTN_OK));
  CHECK(replay_buttons_at(&r, 4) == (BTN_RIGHT | BTN_OK));
  CHECK(replay_buttons_at(&r, 5) == 0x1FF);
  CHECK(replay_buttons_at(&r, 6) == 0);
  replay_free(&r);

  CHECK(!replay_parse("3 Q\n", &r, err, sizeof err));
  CHECK(strstr(err, "line 1") != NULL);
  CHECK(!replay_parse("R 3\n", &r, err, sizeof err));
  CHECK(!replay_parse("0 R\n", &r, err, sizeof err));
  CHECK(!replay_parse("3\n", &r, err, sizeof err));
}

static void test_replay_format(void) {
  char buf[BTN_COUNT + 1];
  replay_format_buttons(0, buf);
  CHECK(strcmp(buf, "-") == 0);
  replay_format_buttons(BTN_LEFT | BTN_EXE, buf);
  CHECK(strcmp(buf, "LE") == 0);
}

static void test_replay_roundtrip(void) {
  const char *path = "build/test/tmp.rpl";
  replay_writer_t w;
  CHECK(replay_writer_open(&w, path, 7));
  buttons_t seq[] = {0, 0, BTN_UP, BTN_UP, BTN_UP, BTN_OK | BTN_SHIFT, 0};
  for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++)
    replay_writer_push(&w, seq[i]);
  replay_writer_close(&w);
  replay_t r;
  char err[128];
  CHECK(replay_load(path, &r, err, sizeof err));
  remove(path);
  CHECK(r.seed == 7);
  CHECK(r.n_runs == 4);
  CHECK(r.total_frames == sizeof seq / sizeof seq[0]);
  for (uint32_t i = 0; i < sizeof seq / sizeof seq[0]; i++)
    CHECK(replay_buttons_at(&r, i) == seq[i]);
  replay_free(&r);
}

/* Same seed + same inputs must give the same frames. */
static void test_game_deterministic(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W];
  buttons_t inputs[] = {0, BTN_RIGHT, BTN_RIGHT, BTN_DOWN, BTN_OK, 0};
  for (int pass = 0; pass < 2; pass++) {
    game_init(1234);
    for (size_t i = 0; i < sizeof inputs / sizeof inputs[0]; i++)
      game_update(inputs[i]);
    game_render(pass ? b : a);
  }
  CHECK(memcmp(a, b, sizeof a) == 0);
}

int main(void) {
  test_upscale();
  test_png_checksums();
  test_png_file();
  test_replay_parse();
  test_replay_format();
  test_replay_roundtrip();
  test_game_deterministic();
  printf("%d checks, %d failed\n", s_checks, s_failures);
  return s_failures ? 1 : 0;
}
