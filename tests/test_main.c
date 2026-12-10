/* Host unit tests. Run with `make test`. No framework: CHECK() and a count. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "../game/camcorder.h"
#include "../game/camera.h"
#include "../game/characters.h"
#include "../game/decals.h"
#include "../game/texcache.h"
#include "../game/textures.h"
#include "../game/flick.h"
#include "../game/game.h"
#include "../game/game_debug.h"
#include "../game/level.h"
#include "../game/save.h"
#include "../game/meshes.h"
#include "../game/park.h"
#include "../game/skater.h"
#include "../game/strike.h"
#include "../game/tricks.h"
#include "../game/tuning.h"
#include "../game/render/math3d.h"
#include "../game/render/raster.h"
#include "../game/render/text.h"
#include "../game/present.h"
#include "../platform/sdl/png.h"
#include "../platform/sdl/replay.h"
#include "../platform/eadk/save_store.h"

/* Surfaces of the lab level (levels/lab.lvl): its colliders are the
 * quarter pipe, the ledge and the rail, in that order. */
#define SURF_RAMP park_surface_id(0, PART_TOP)
#define SURF_DECK park_surface_id(0, PART_DECK)
#define SURF_LEDGE park_surface_id(1, PART_TOP)
#define SURF_RAIL park_surface_id(2, PART_TOP)

/* The physics tests run in the lab: skip the title screen straight into
 * it. (game_init)(seed) is the real thing, starting at the title. */
/* Tests start in the lab with the camcorder filter off (its default is
 * on), so their images are the plain renderer's. */
/* Character quirks are off too (they default to on), as in desktop
 * replays: the scripted riders and replays ride neutral stats.
 * title_init(seed) is the real game_init, at the title, quirks off. */
/* ALI STRIKE's clock is off too (it defaults to on): nothing falls on a
 * test unless it asks (game_ali_strike_now, game_set_ali_strike). */
#define game_init(seed)                                                  \
  ((game_init)(seed), game_set_camcorder(false), game_set_quirks(false), \
   game_set_ali_strike(false), (void)game_start_level("lab"))
static void title_init(uint32_t seed) {
  (game_init)(seed);
  game_set_quirks(false);
  game_set_ali_strike(false);
}

static int s_failures, s_checks;

/* The game reads a clock only for its debug readout; tests run without one. */
uint32_t platform_perf_micros(void) { return 0; }

void platform_ram_info(uint32_t *static_bytes, uint32_t *window_bytes) {
  *static_bytes = 0;
  *window_bytes = 0;
}

/* Save storage: a buffer the tests can inspect, corrupt or empty. */
static uint8_t s_save_store[PLATFORM_SAVE_MAX];
static uint32_t s_save_len, s_save_writes;

uint32_t platform_save_read(void *buf, uint32_t max) {
  uint32_t n = s_save_len < max ? s_save_len : max;
  memcpy(buf, s_save_store, n);
  return n;
}

const char *platform_save_where(void) { return "TESTS"; }
bool platform_save_write(const void *buf, uint32_t len) {
  if (len > PLATFORM_SAVE_MAX) return false;
  memcpy(s_save_store, buf, len);
  s_save_len = len;
  s_save_writes++;
  return true;
}

/* Rows the game presents land here (as pushed, 2x, and at 1x: the first
 * panel row and column of each screen pixel), and must cover the screen
 * each frame. */
static color_t s_presented[FB_H][FB_W];
static color_t s_presented2x[SCREEN_H][SCREEN_W];
static int s_presented_rows, s_present_next_y;

void platform_present_scaled(int y, int h, const color_t *px) {
  if (y == 0) s_present_next_y = 0, s_presented_rows = 0; /* a new frame */
  if (y != s_present_next_y || h < 1 || h > PRESENT_ROWS || y + h > FB_H) {
    fprintf(stderr, "bad push: rows %d..%d, expected %d next\n", y,
            y + h - 1, s_present_next_y);
    s_present_next_y = -1000; /* fail the frame */
    return;
  }
  memcpy(s_presented2x[y * SCREEN_SCALE], px,
         (size_t)h * SCREEN_SCALE * SCREEN_W * sizeof(color_t));
  for (int r = 0; r < h; r++)
    for (int x = 0; x < FB_W; x++)
      s_presented[y + r][x] = s_presented2x[(y + r) * SCREEN_SCALE][x * SCREEN_SCALE];
  s_present_next_y = y + h;
  s_presented_rows += h;
}

/* The last frame's scanlines: k if every second panel row is the one above
 * it dimmed by k quarters per channel (c - k * floor(c / 4)), 0 if it's a
 * copy, -1 if neither; and the panel columns must be pairs. */
static int presented_scan(void) {
  for (int k = 0; k <= 3; k++) {
    bool ok = true;
    for (int y = 0; y < FB_H && ok; y++)
      for (int x = 0; x < SCREEN_W && ok; x++) {
        const uint32_t p = s_presented2x[y * 2][x];
        uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
        r -= k * (r / 4), g -= k * (g / 4), b -= k * (b / 4);
        ok = s_presented2x[y * 2 + 1][x] == (r << 11 | g << 5 | b) &&
             p == s_presented2x[y * 2][x ^ 1];
      }
    if (ok) return k;
  }
  return -1;
}

/* game_render() into fb; false if the bands didn't cover the screen once,
 * top to bottom. */
static bool render_game(color_t fb[FB_H][FB_W]) {
  s_presented_rows = 0;
  s_present_next_y = 0;
  game_render();
  memcpy(fb, s_presented, sizeof s_presented);
  return s_presented_rows == FB_H && s_present_next_y == FB_H;
}

#define CHECK(cond)                                              \
  do {                                                           \
    s_checks++;                                                  \
    if (!(cond)) {                                               \
      s_failures++;                                              \
      fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
    }                                                            \
  } while (0)

/* The plain 2x scale-up (present.c): each pixel twice across, each row
 * twice down. */
static void test_upscale(void) {
  static color_t src[FB_W], out[2 * SCREEN_W] __attribute__((aligned(4)));
  for (int x = 0; x < FB_W; x++) src[x] = (color_t)(x * 2654435761u >> 16);
  present_scale_row(src, out);
  int bad = 0;
  for (int r = 0; r < SCREEN_SCALE; r++)
    for (int x = 0; x < SCREEN_W; x++)
      bad += out[r * SCREEN_W + x] != src[x / SCREEN_SCALE];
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
      "3 RIGHT down\n"
      "3 ok DOWN   # case-insensitive, trailing comment\n"
      "\n"
      "5 RIGHT up\n"
      "6 OK up\n"
      "6 EXE down\n"
      "10 end\n";
  CHECK(replay_parse(text, &r, err, sizeof err));
  CHECK(r.has_seed && r.seed == 42);
  CHECK(r.n_events == 5);
  CHECK(r.total_frames == 10);
  CHECK(replay_buttons_at(&r, 0) == 0);
  CHECK(replay_buttons_at(&r, 2) == 0);
  CHECK(replay_buttons_at(&r, 3) == (BTN_RIGHT | BTN_OK));
  CHECK(replay_buttons_at(&r, 4) == (BTN_RIGHT | BTN_OK));
  CHECK(replay_buttons_at(&r, 5) == BTN_OK);
  CHECK(replay_buttons_at(&r, 6) == BTN_EXE);
  CHECK(replay_buttons_at(&r, 100) == BTN_EXE); /* held past the end */
  replay_free(&r);

  /* Without "end" the replay runs one frame past its last event. */
  CHECK(replay_parse("4 UP down\n7 UP up\n", &r, err, sizeof err));
  CHECK(!r.has_seed && r.total_frames == 8);
  replay_free(&r);

  static const char *const bad[] = {
      "3 JUMP down\n",          /* unknown key */
      "3 UP sideways\n",        /* bad action */
      "3 UP\n",                 /* missing action */
      "UP 3 down\n",            /* fields swapped */
      "-1 UP down\n",           /* negative frame */
      "5 UP down\n3 UP up\n",   /* out of order */
      "3 UP up\n",              /* not held */
      "3 UP down\n4 UP down\n", /* already held */
      "3 UP down\n3 end\n",     /* end not after last event */
      "5 end\n6 UP down\n",     /* event after end */
      "3 UP down extra\n",      /* trailing text */
      "seed x\n",
  };
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    bool ok = replay_parse(bad[i], &r, err, sizeof err);
    CHECK(!ok);
    if (ok) fprintf(stderr, "  accepted: %s", bad[i]);
  }
  CHECK(!replay_parse("1 UP down\n2 JUMP up\n", &r, err, sizeof err));
  CHECK(strstr(err, "line 2") != NULL);
}

static void test_replay_key_name(void) {
  CHECK(strcmp(replay_key_name(BTN_LEFT), "LEFT") == 0);
  CHECK(strcmp(replay_key_name(BTN_EXE), "EXE") == 0);
  CHECK(replay_key_name(0) == NULL);
  CHECK(replay_key_name(BTN_LEFT | BTN_UP) == NULL);
}

/* What --record writes must replay to the same held buttons, same length. */
static void test_replay_roundtrip(void) {
  const char *path = "build/test/tmp_replay.txt";
  replay_writer_t w;
  CHECK(replay_writer_open(&w, path, 7, NULL));
  buttons_t seq[] = {0,
                     0,
                     BTN_UP,
                     BTN_UP,
                     BTN_UP | BTN_RIGHT,
                     BTN_OK | BTN_SHIFT,
                     0,
                     0};
  size_t n = sizeof seq / sizeof seq[0];
  for (size_t i = 0; i < n; i++) replay_writer_push(&w, seq[i]);
  replay_writer_close(&w);
  replay_t r;
  char err[128];
  CHECK(replay_load(path, &r, err, sizeof err));
  remove(path);
  CHECK(r.seed == 7);
  CHECK(r.total_frames == n);
  for (uint32_t i = 0; i < n; i++) CHECK(replay_buttons_at(&r, i) == seq[i]);
  replay_free(&r);
}

static bool near_eq(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static void test_trig(void) {
  float worst = 0.0f;
  for (int i = -2000; i <= 2000; i++) {
    float a = (float)i * 0.01f; /* -20 .. 20 rad */
    float e1 = fabsf(m_sinf(a) - (float)sin(a));
    float e2 = fabsf(m_cosf(a) - (float)cos(a));
    if (e1 > worst) worst = e1;
    if (e2 > worst) worst = e2;
  }
  CHECK(worst < 2e-6f);
  worst = 0.0f;
  for (int i = -1000; i <= 1000; i++) {
    for (int j = -3; j <= 3; j++) {
      float y = (float)i * 0.013f, x = (float)j * 0.7f;
      float e = fabsf(m_atan2f(y, x) - (float)atan2(y, x));
      if (e > worst) worst = e;
    }
  }
  CHECK(worst < 1e-5f);
  CHECK(m_atan2f(0.0f, 0.0f) == 0.0f);
  CHECK(near_eq(m_wrap_pi(3.5f), 3.5f - 2.0f * M_PI_F, 1e-6f));
  CHECK(near_eq(m_wrap_pi(-3.5f), 2.0f * M_PI_F - 3.5f, 1e-6f));
}

static void test_projection(void) {
  vec3_t eye = v3(1.0f, 2.0f, 5.0f), target = v3(1.0f, 0.5f, -3.0f);
  mat4_t view = m4_look_at(eye, target, v3(0.0f, 1.0f, 0.0f));
  mat4_t proj = m4_perspective(DEG2RAD(60.0f), 4.0f / 3.0f, 0.5f, 40.0f);
  mat4_t vp = m4_mul(&proj, &view);
  /* The eye sits at the view-space origin. */
  vec4_t e = m4_mul_point(&view, eye);
  CHECK(near_eq(e.x, 0, 1e-5f) && near_eq(e.y, 0, 1e-5f) &&
        near_eq(e.z, 0, 1e-5f));
  /* The target lands at the screen centre, in front of the camera. */
  vec4_t t = m4_mul_point(&vp, target);
  CHECK(near_eq(t.x / t.w, 0, 1e-5f) && near_eq(t.y / t.w, 0, 1e-5f));
  CHECK(t.w > 0.0f);
  /* Points on the near / far planes map to z/w = -1 / +1. */
  vec3_t f = v3_normalize(v3_sub(target, eye));
  vec4_t n = m4_mul_point(&vp, v3_add(eye, v3_scale(f, 0.5f)));
  vec4_t r = m4_mul_point(&vp, v3_add(eye, v3_scale(f, 40.0f)));
  CHECK(near_eq(n.z / n.w, -1.0f, 1e-4f));
  CHECK(near_eq(r.z / r.w, 1.0f, 1e-3f));
  CHECK(near_eq(n.w, 0.5f, 1e-5f)); /* w = distance in front */
  /* Up in the world is up on screen; right is right. */
  vec4_t up = m4_mul_point(&vp, v3_add(target, v3(0, 1, 0)));
  CHECK(up.y / up.w > 0.0f);
  vec4_t rt = m4_mul_point(&vp, v3_add(target, v3(1, 0, 0)));
  CHECK(rt.x / rt.w > 0.0f);
  /* Rigid inverse undoes the transform. */
  mat4_t ry = m4_rotate_y(0.7f), rx = m4_rotate_x(-1.1f);
  mat4_t m = m4_mul(&ry, &rx);
  mat4_t tr = m4_translate(v3(3, -2, 1));
  m = m4_mul(&tr, &m);
  vec3_t p = v3(0.3f, 1.7f, -2.2f);
  vec4_t q = m4_mul_point(&m, p);
  vec3_t back = m4_rigid_inverse_point(&m, v3(q.x, q.y, q.z));
  CHECK(near_eq(back.x, p.x, 1e-5f) && near_eq(back.y, p.y, 1e-5f) &&
        near_eq(back.z, p.z, 1e-5f));
}

static r_camera_t test_camera(void) {
  r_camera_t c = {0};
  c.eye = v3(0, 0, 5);
  c.target = v3(0, 0, 0);
  c.fovy_deg = 60;
  c.near = 0.5f;
  c.fog_start = 30;
  c.fog_end = 40;
  c.light_dir = v3(0, -1, 0);
  c.ambient = 0.5f;
  c.sky = 0x0000;
  return c;
}

/* r_render's bands copied into a whole framebuffer. */
static void copy_band(const surface_t *band, void *ctx) {
  color_t(*fb)[FB_W] = ctx;
  memcpy(fb[band->y0], band->px, (size_t)band->h * FB_W * sizeof(color_t));
}

/* Rasterise the queued triangles into fb. Each call uses the next band
 * height from a list, so the renderer tests run over many band layouts
 * (the image must not depend on it). */
static void flush(color_t fb[FB_H][FB_W]) {
  static const int heights[] = {R_BAND_H_MAX, 7, 1, 8, 15, 13, 20, 3};
  static unsigned next;
  r_render(heights[next++ % (sizeof heights / sizeof heights[0])], copy_band,
           fb);
}

static int count_color(color_t fb[FB_H][FB_W], color_t c) {
  int n = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) n += fb[y][x] == c;
  return n;
}

/* Triangles sharing edges must cover every pixel centre exactly once: no
 * cracks (pixels left at the clear colour) and no double coverage (counted
 * by pixels_covered, which is taken before the depth test). */
static void test_fill_rule(void) {
  static color_t fb[FB_H][FB_W];
  r_camera_t cam = test_camera();
  const float iw[3] = {1, 1, 1};

  /* Full-screen quad as two triangles, edges exactly on pixel boundaries. */
  r_begin(&cam);
  const float q1[3][2] = {{0, 0}, {160, 0}, {160, 120}};
  const float q2[3][2] = {{0, 0}, {160, 120}, {0, 120}};
  r_fill_test_triangle(q1, iw, 0x1234);
  r_fill_test_triangle(q2, iw, 0x5678);
  flush(fb);
  CHECK(r_stats()->pixels_covered == FB_W * FB_H);
  CHECK(count_color(fb, 0x0000) == 0);

  /* Jittered grid larger than the screen, both windings, irrational-ish
   * coordinates so edges pass through pixel centres at sub-pixel offsets. */
  r_begin(&cam);
  enum { GX = 9, GY = 7 };
  float pts[GY][GX][2];
  uint32_t rng = 12345;
  for (int j = 0; j < GY; j++) {
    for (int i = 0; i < GX; i++) {
      rng = rng * 1103515245u + 12345u;
      float jx = (float)((rng >> 8) % 1000) / 1000.0f - 0.5f;
      rng = rng * 1103515245u + 12345u;
      float jy = (float)((rng >> 8) % 1000) / 1000.0f - 0.5f;
      bool edge = i == 0 || j == 0 || i == GX - 1 || j == GY - 1;
      pts[j][i][0] = -10.0f + (float)i * 22.5f + (edge ? 0 : jx * 12.0f);
      pts[j][i][1] = -10.0f + (float)j * 23.33f + (edge ? 0 : jy * 12.0f);
    }
  }
  for (int j = 0; j + 1 < GY; j++) {
    for (int i = 0; i + 1 < GX; i++) {
      const float a[3][2] = {{pts[j][i][0], pts[j][i][1]},
                             {pts[j][i + 1][0], pts[j][i + 1][1]},
                             {pts[j + 1][i + 1][0], pts[j + 1][i + 1][1]}};
      const float b[3][2] = {{pts[j][i][0], pts[j][i][1]},
                             {pts[j + 1][i][0], pts[j + 1][i][1]},
                             {pts[j + 1][i + 1][0], pts[j + 1][i + 1][1]}};
      r_fill_test_triangle(a, iw, (color_t)(0x0841 * ((i + j) % 7 + 1)));
      r_fill_test_triangle(b, iw, (color_t)(0x1082 * ((i + j) % 5 + 1)));
    }
  }
  flush(fb);
  CHECK(r_stats()->pixels_covered == FB_W * FB_H);
  CHECK(count_color(fb, 0x0000) == 0);

  /* A fan of thin triangles around an off-centre point: no overlap. */
  r_begin(&cam);
  const int N = 37;
  float cx = 80.37f, cy = 59.71f, prevx = cx + 50.0f, prevy = cy;
  for (int k = 1; k <= N; k++) {
    float a = 2.0f * M_PI_F * (float)k / (float)N;
    float x = cx + 50.0f * m_cosf(a), y = cy + 50.0f * m_sinf(a);
    if (k == N) {
      x = cx + 50.0f;
      y = cy;
    }
    const float t[3][2] = {{cx, cy}, {prevx, prevy}, {x, y}};
    r_fill_test_triangle(t, iw, 0xFFFF);
    prevx = x;
    prevy = y;
  }
  flush(fb);
  CHECK(r_stats()->pixels_covered == (uint32_t)count_color(fb, 0xFFFF));
  CHECK(fb[60][80] == 0xFFFF);
}

static void test_depth_order(void) {
  static color_t fb[FB_H][FB_W];
  r_camera_t cam = test_camera();
  const float t[3][2] = {{10, 10}, {150, 20}, {60, 110}};
  const float nearz[3] = {1.0f, 1.0f, 1.0f}, farz[3] = {0.5f, 0.5f, 0.5f};
  for (int order = 0; order < 2; order++) {
    r_begin(&cam);
    if (order == 0) {
      r_fill_test_triangle(t, nearz, 0x1111);
      r_fill_test_triangle(t, farz, 0x2222);
    } else {
      r_fill_test_triangle(t, farz, 0x2222);
      r_fill_test_triangle(t, nearz, 0x1111);
    }
    flush(fb);
    CHECK(count_color(fb, 0x2222) == 0);
    CHECK(count_color(fb, 0x1111) > 3000);
  }
  /* Through the full pipeline: a cube in front of a cube. */
  r_begin(&cam);
  mat4_t front = m4_translate(v3(0, 0, 1)), back = m4_translate(v3(0, 0, -3));
  r_draw(&mesh_cube, &front);
  flush(fb);
  color_t centre_front = fb[60][80];
  r_begin(&cam);
  r_draw(&mesh_cube, &back);
  r_draw(&mesh_cube, &front);
  flush(fb);
  CHECK(fb[60][80] == centre_front);
  r_begin(&cam);
  r_draw(&mesh_cube, &front);
  r_draw(&mesh_cube, &back);
  flush(fb);
  CHECK(fb[60][80] == centre_front);
  /* Only the 2 front-facing triangles of the +z face are visible head on. */
  r_begin(&cam);
  r_draw(&mesh_cube, &front);
  CHECK(r_stats()->tris_drawn == 2);
}

/* A camera inside the cube sees nothing (all faces are back faces), and a
 * camera close enough to cut the cube with the near plane still draws it. */
static void test_cull_and_near_clip(void) {
  static color_t fb[FB_H][FB_W];
  r_camera_t cam = test_camera();
  mat4_t id = m4_identity();
  cam.eye = v3(0.1f, 0.2f, 0.3f);
  r_begin(&cam);
  r_draw(&mesh_cube, &id);
  flush(fb);
  CHECK(count_color(fb, 0x0000) == FB_W * FB_H);
  /* Eye 0.9 from the centre, near 0.5: the +z face is 0.1 away, so it is
   * clipped away and the faces behind it... are back faces. Look at an edge
   * instead, from outside, close enough that the near plane cuts through. */
  cam.eye = v3(0.95f, 0.95f, 1.0f);
  cam.target = v3(0.0f, 0.0f, 0.0f);
  r_begin(&cam);
  r_draw(&mesh_cube, &id);
  flush(fb);
  int covered = FB_W * FB_H - count_color(fb, 0x0000);
  CHECK(covered > FB_W * FB_H / 2);
  CHECK(r_stats()->pixels_covered == (uint32_t)covered);
}

/* A level camera over a ground quad that extends far behind it: the quad
 * crosses the near plane, and must fill the screen exactly below the horizon
 * (it ends at the far plane, 40 m, which is a few rows below the centre). */
static const vec3_t k_quad_verts[] = {
    {-100, 0, -100}, {-100, 0, 100}, {100, 0, 100}, {100, 0, -100}};
static const mesh_tri_t k_quad_tris[] = {{{0, 1, 2}, 0x07E0},
                                         {{0, 2, 3}, 0x07E0}};
static const mesh_t k_quad = {k_quad_verts, k_quad_tris, 4, 2, {0, 0, 0},
                              142.0f, NULL, 0, NULL, NULL};

static void test_near_clip_ground(void) {
  static color_t fb[FB_H][FB_W];
  r_camera_t cam = test_camera();
  cam.eye = v3(0.0f, 1.0f, 0.0f);
  cam.target = v3(0.0f, 1.0f, -1.0f);
  cam.fog_start = 39.9f;
  mat4_t id = m4_identity();
  r_begin(&cam);
  r_draw(&k_quad, &id);
  flush(fb);
  int sky_low = 0, ground_high = 0;
  for (int x = 0; x < FB_W; x++) {
    for (int y = 0; y < FB_H / 2; y++) ground_high += fb[y][x] != 0x0000;
    for (int y = 66; y < FB_H; y++) sky_low += fb[y][x] == 0x0000;
  }
  CHECK(ground_high == 0);
  CHECK(sky_low == 0);
  CHECK(r_stats()->tris_drawn == 2);
}

/* A wall at x = 0.2 running past a camera that looks down -z (near 0.5).
 * Clipped at the near plane, the wall's nearest visible point is 0.5 in
 * front, at x_ndc = 0.2 * (f / aspect) / 0.5 = 0.52, so it must not reach
 * past screen column 80 * 1.52 = 121.6. Without near clipping (and the
 * renderer's w >= near safety clamp) it reaches the right edge. */
static const vec3_t k_wall_verts[] = {
    {0.2f, -5, 5}, {0.2f, -5, -5}, {0.2f, 5, -5}, {0.2f, 5, 5}};
static const mesh_tri_t k_wall_tris[] = {{{0, 2, 1}, 0x07E0},
                                         {{0, 3, 2}, 0x07E0}};
static const mesh_t k_wall = {k_wall_verts, k_wall_tris, 4, 2, {0.2f, 0, 0},
                              7.1f, NULL, 0, NULL, NULL};

static void test_near_clip_wall(void) {
  static color_t fb[FB_H][FB_W];
  r_camera_t cam = test_camera();
  cam.eye = v3(0.0f, 0.0f, 0.0f);
  cam.target = v3(0.0f, 0.0f, -1.0f);
  mat4_t id = m4_identity();
  r_begin(&cam);
  r_draw(&k_wall, &id);
  flush(fb);
  int beyond = 0, drawn = 0;
  for (int y = 0; y < FB_H; y++) {
    for (int x = 0; x < FB_W; x++) {
      drawn += fb[y][x] != 0x0000;
      beyond += x >= 122 && fb[y][x] != 0x0000;
    }
  }
  CHECK(drawn > 1000);
  CHECK(beyond == 0);
  CHECK(fb[60][121] != 0x0000);
}

/* One rendered frame's worth of game updates, as the backends run them. */
static void game_frame(buttons_t held) {
  for (int t = 0; t < TICKS_PER_FRAME; t++) game_update(held);
}

/* The park ground must have no cracks: below the horizon, no pixel may be
 * the sky colour (top-left pixel, debug readout off). */
static void test_park_no_cracks(void) {
  static color_t fb[FB_H][FB_W];
  game_init(0);
  for (int f = 0; f < 120; f++) {
    buttons_t b = f < 40 ? BTN_UP : f < 70 ? BTN_LEFT : BTN_UP | BTN_RIGHT;
    game_frame(b);
    CHECK(render_game(fb));
    color_t sky = fb[0][0];
    int bad = 0;
    for (int y = FB_H * 2 / 3; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) bad += fb[y][x] == sky;
    CHECK(bad == 0);
  }
}

/* Textured surfaces (mesh_t.tmat, uv; raster.c draw_textured, tex_row).
 * A ground of 6 m quads (8 x 5) seen from 1.5 m up, textured with a test texture
 * whose palette index is u / 2 (so a pixel's colour says which texel
 * column it took) and whose flat colour is magenta. Checks: the same image
 * for every band height; no cracks where the cut planes split shared
 * edges (every ground pixel drawn); textured nearer than tex_far, flat
 * beyond; the texture coordinates within a few texels of the
 * perspective-correct ones (the slabs bound the affine warp); with
 * tex_far 0 the image is the flat one; the shade constants agree with
 * tools/gen-textures.py. */
static void test_textured_surfaces(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W], flat_fb[FB_H][FB_W];
  enum { NQ = 8, NZ = 5, NV = (NQ + 1) * (NZ + 1), NT = NQ * NZ * 2 };
  static vec3_t gv[NV];
  static mesh_tri_t gt[NT];
  static uint8_t tm[2 * NT];
  static int16_t uv[6 * NT];
  const float K = 8.0f; /* texels per metre */
  const color_t magenta = RGB565(248, 0, 248);
  for (int j = 0; j <= NZ; j++)
    for (int i = 0; i <= NQ; i++)
      gv[j * (NQ + 1) + i] = v3(-24.0f + 6.0f * i, 0.0f, -30.0f + 6.0f * j);
  int t = 0;
  for (int j = 0; j < NZ; j++)
    for (int i = 0; i < NQ; i++) {
      const uint16_t a = (uint16_t)(j * (NQ + 1) + i), b = (uint16_t)(a + 1),
                     c = (uint16_t)(a + NQ + 2), d = (uint16_t)(a + NQ + 1);
      const uint16_t tri[2][3] = {{a, d, c}, {a, c, b}}; /* facing +y */
      for (int k = 0; k < 2; k++, t++) {
        for (int m = 0; m < 3; m++) {
          gt[t].v[m] = tri[k][m];
          uv[6 * t + 2 * m] = (int16_t)(gv[tri[k][m]].x * K * R_MESH_UV_ONE);
          uv[6 * t + 2 * m + 1] = (int16_t)(gv[tri[k][m]].z * K * R_MESH_UV_ONE);
        }
        gt[t].color = magenta;
        tm[2 * t] = 0;
        tm[2 * t + 1] = R_TEX_SHADES - 1;
      }
    }
  const mesh_t ground = {gv, gt, NV, NT, {0, 0, -15}, 34.0f, NULL, 1, tm, uv};
  const mesh_t plain = {gv, gt, NV, NT, {0, 0, -15}, 34.0f, NULL, 1, NULL, NULL};
  static uint8_t texels[32 * 16];
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 32; x += 2)
      texels[y * 16 + x / 2] = (uint8_t)(((x / 2) & 15) | (((x + 1) / 2 & 15) << 4));
  static color_t pals[R_TEX_SHADES][16];
  for (int k = 0; k < R_TEX_SHADES; k++)
    for (int i = 0; i < 16; i++) pals[k][i] = RGB565(i * 16, k * 16, 200);
  const r_surftex_t tex = {texels, &pals[0][0], 5, 5, 1}; /* no mip levels */
  r_set_surface_textures(&tex, 1);

  r_camera_t cam = test_camera();
  cam.eye = v3(0.3f, 1.5f, 2.0f);
  cam.target = v3(0.0f, 0.0f, -6.0f);
  cam.fog_start = 30.0f;
  cam.fog_end = 40.0f;
  cam.sky = 0x0000;
  cam.tex_far = 16.0f;
  mat4_t id = m4_identity();
  for (int h = 1; h <= R_BAND_H_MAX; h++) {
    r_begin(&cam);
    r_draw(&ground, &id);
    r_render(h, copy_band, h == 1 ? ref : fb);
    if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
  }
  const r_stats_t *st = r_stats();
  CHECK(st->t_src > 0 && st->t_pieces > st->t_src && st->t_flat == 0);

  /* Each pixel's ray against the ground: depth, texel column. */
  const vec3_t f = v3_normalize(v3_sub(cam.target, cam.eye));
  const vec3_t r = v3_normalize(v3_cross(f, v3(0, 1, 0)));
  const vec3_t u = v3_cross(r, f);
  const float ty = tanf(DEG2RAD(cam.fovy_deg) * 0.5f), tx = ty * FB_W / FB_H;
  int cracks = 0, near_flat = 0, far_tex = 0, n_tex = 0;
  float err_max = 0.0f, err_sum = 0.0f;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      const float nx = (x + 0.5f) / (FB_W / 2) - 1.0f,
                  ny = 1.0f - (y + 0.5f) / (FB_H / 2);
      const vec3_t d = v3_add(f, v3_add(v3_scale(r, nx * tx), v3_scale(u, ny * ty)));
      if (d.y >= -1e-4f) continue;
      const float k = -cam.eye.y / d.y; /* = view depth (d . f = 1) */
      const vec3_t p = v3_add(cam.eye, v3_scale(d, k));
      if (k > 28.0f || fabsf(p.x) > 23.0f || p.z < -29.0f || p.z > -0.5f)
        continue;
      const color_t c = ref[y][x];
      cracks += c == cam.sky;
      if (c == cam.sky && getenv("TEX_DEBUG"))
        printf("crack at %d,%d depth %.2f (%.2f, %.2f)\n", x, y, k, p.x, p.z);
      if (k < 15.0f) {
        near_flat += c == magenta;
        if (c != magenta && c != cam.sky && k > 1.0f) {
          /* texel column (mod 32) from the red channel: index = col / 2 */
          const float col = (float)(((c >> 11) & 31) >> 1) * 2.0f + 1.0f;
          float want = fmodf(p.x * K, 32.0f);
          if (want < 0) want += 32.0f;
          float e = fabsf(col - want);
          if (e > 16.0f) e = 32.0f - e;
          if (e > err_max) err_max = e;
          err_sum += e;
          n_tex++;
        }
      } else if (k > 17.0f) {
        far_tex += c != magenta && c != cam.sky;
      }
    }
  printf("textured: %lu source tris -> %lu pieces; texel column error mean "
         "%.2f, max %.1f texels over %d px\n", (unsigned long)st->t_src,
         (unsigned long)st->t_pieces, n_tex ? err_sum / n_tex : 0.0f, err_max,
         n_tex);
  CHECK(cracks == 0);
  CHECK(near_flat == 0);
  CHECK(far_tex == 0);
  CHECK(n_tex > 3000);
  CHECK(err_sum / n_tex < 1.5f); /* 1 is the 2-texel decode's own */
  CHECK(err_max <= 6.0f);

  /* tex_far 0: the flat image, as a mesh without textures. */
  cam.tex_far = 0.0f;
  r_begin(&cam);
  r_draw(&ground, &id);
  r_render(R_BAND_H_MAX, copy_band, fb);
  r_begin(&cam);
  r_draw(&plain, &id);
  r_render(R_BAND_H_MAX, copy_band, flat_fb);
  CHECK(memcmp(fb, flat_fb, sizeof fb) == 0);
  CHECK(r_stats()->t_src == 0);

  CHECK(TEX_SHADES == R_TEX_SHADES);
  CHECK(TEX_SHADE0 == R_TEX_SHADE0 && TEX_SHADE_STEP == R_TEX_SHADE_STEP);
  texcache_init(); /* the game's textures back */
}

/* Mip levels and non-square textures: a ground of 6 m quads textured
 * with a 64 x 32 texture whose level 0 says which quarter across and
 * which half down a pixel took (palette index (u / 16) | (v / 16) << 2,
 * 0 .. 7) and whose
 * other levels are all index 15. Near the camera (under a texel a pixel)
 * level 0 is drawn and decodes to the right texel; far away level 1+; up
 * each column the level (almost) never goes back down; the same image for every
 * band height, dithered or not; a very negative bias: level 0 only. */
static void test_tex_mips(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W];
  enum { NQ = 8, NZ = 5, NV = (NQ + 1) * (NZ + 1), NT = NQ * NZ * 2 };
  static vec3_t gv[NV];
  static mesh_tri_t gt[NT];
  static uint8_t tm[2 * NT];
  static int16_t uv[6 * NT];
  const float K = 8.0f; /* texels per metre */
  for (int j = 0; j <= NZ; j++)
    for (int i = 0; i <= NQ; i++)
      gv[j * (NQ + 1) + i] = v3(-24.0f + 6.0f * i, 0.0f, -30.0f + 6.0f * j);
  int t = 0;
  for (int j = 0; j < NZ; j++)
    for (int i = 0; i < NQ; i++) {
      const uint16_t a = (uint16_t)(j * (NQ + 1) + i), b = (uint16_t)(a + 1),
                     c = (uint16_t)(a + NQ + 2), d = (uint16_t)(a + NQ + 1);
      const uint16_t tri[2][3] = {{a, d, c}, {a, c, b}};
      for (int k = 0; k < 2; k++, t++) {
        for (int m = 0; m < 3; m++) {
          gt[t].v[m] = tri[k][m];
          uv[6 * t + 2 * m] = (int16_t)((gv[tri[k][m]].x + 24.0f) * K * R_MESH_UV_ONE);
          uv[6 * t + 2 * m + 1] = (int16_t)((gv[tri[k][m]].z + 30.0f) * K * R_MESH_UV_ONE);
        }
        gt[t].color = RGB565(248, 0, 248);
        tm[2 * t] = 0;
        tm[2 * t + 1] = R_TEX_SHADES - 1;
      }
    }
  const mesh_t ground = {gv, gt, NV, NT, {0, 0, -15}, 34.0f, NULL, 1, tm, uv};
  /* 64x32 (1024 B), 32x16 (256), 16x8 (64), 8x4 (16), 2x2 (2) */
  static uint8_t texels[1024 + 256 + 64 + 16 + 2];
  memset(texels, 0xFF, sizeof texels);
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 64; x += 2) {
      const int i0 = (x >> 4) | ((y >> 4) << 2), i1 = ((x + 1) >> 4) | ((y >> 4) << 2);
      texels[y * 32 + x / 2] = (uint8_t)(i0 | (i1 << 4));
    }
  static color_t pals[R_TEX_SHADES][16];
  for (int k = 0; k < R_TEX_SHADES; k++)
    for (int i = 0; i < 16; i++) pals[k][i] = RGB565(i * 16, k * 16, 200);
  const color_t far_c = pals[R_TEX_SHADES - 1][15];
  const r_surftex_t tex = {texels, &pals[0][0], 6, 5, 5};
  r_set_surface_textures(&tex, 1);

  r_camera_t cam = test_camera();
  cam.eye = v3(0.3f, 1.5f, 2.0f);
  cam.target = v3(0.0f, 0.0f, -6.0f);
  cam.fog_start = 30.0f;
  cam.fog_end = 40.0f;
  cam.tex_far = 16.0f;
  mat4_t id = m4_identity();
  for (int dither = 0; dither <= 1; dither++) {
    cam.tex_dither = (uint8_t)dither;
    for (int h = 1; h <= R_BAND_H_MAX; h++) {
      r_begin(&cam);
      r_draw(&ground, &id);
      r_render(h, copy_band, h == 1 ? ref : fb);
      if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
    }
  }
  cam.tex_dither = 0;
  r_begin(&cam);
  r_draw(&ground, &id);
  r_render(R_BAND_H_MAX, copy_band, ref);
  const vec3_t f = v3_normalize(v3_sub(cam.target, cam.eye));
  const vec3_t r = v3_normalize(v3_cross(f, v3(0, 1, 0)));
  const vec3_t u = v3_cross(r, f);
  const float ty = tanf(DEG2RAD(cam.fovy_deg) * 0.5f), tx = ty * FB_W / FB_H;
  int n_near = 0, near_ok = 0, n_far = 0, back = 0;
  for (int x = 0; x < FB_W; x++) {
    bool seen_far = false;
    for (int y = FB_H - 1; y >= 0; y--) {
      const float nx = (x + 0.5f) / (FB_W / 2) - 1.0f,
                  ny = 1.0f - (y + 0.5f) / (FB_H / 2);
      const vec3_t d = v3_add(f, v3_add(v3_scale(r, nx * tx), v3_scale(u, ny * ty)));
      if (d.y >= -1e-4f) continue;
      const float k = -cam.eye.y / d.y;
      const vec3_t p = v3_add(cam.eye, v3_scale(d, k));
      if (k > 15.0f || fabsf(p.x) > 23.0f || p.z < -29.0f || p.z > -0.5f) continue;
      const color_t c = ref[y][x];
      if (c == far_c) {
        seen_far = true;
        n_far++;
      } else {
        back += seen_far;
        if (k < 3.5f) { /* under a texel a pixel: level 0 */
          n_near++;
          const int idx = ((c >> 11) & 31) >> 1; /* i * 16 >> 3 >> 1 */
          const float uu = fmodf((p.x + 24.0f) * K, 64.0f), vv = fmodf((p.z + 30.0f) * K, 32.0f);
          const int want = ((int)uu >> 4) | (((int)vv >> 4) << 2);
          /* a texel's rounding either side of a boundary is allowed */
          const bool u_edge = fabsf(fmodf(uu, 16.0f) - 8.0f) > 6.5f,
                     v_edge = fabsf(fmodf(vv, 16.0f) - 8.0f) > 6.5f;
          near_ok += ((idx & 3) == (want & 3) || u_edge) &&
                     ((idx >> 2) == (want >> 2) || v_edge);
        }
      }
    }
  }
  printf("mips: %d near px (level 0, %d decode right), %d far px (level 1+), "
         "%d back to level 0 above a far one\n", n_near, near_ok, n_far, back);
  CHECK(n_near > 1000 && near_ok > n_near * 95 / 100);
  CHECK(n_far > 1000);
  /* (a neighbouring triangle's gradients can round across a level's
   * threshold on the row where it changes) */
  CHECK(back <= n_far / 200);
  /* no mip levels: never index 15 */
  cam.tex_lod_bias = -99.0f;
  r_begin(&cam);
  r_draw(&ground, &id);
  r_render(R_BAND_H_MAX, copy_band, fb);
  int any_far = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) any_far += fb[y][x] == far_c;
  CHECK(any_far == 0);
  texcache_init(); /* the game's textures back */
}

/* Rendering in bands must give the same image whatever the band height,
 * including heights that don't divide FB_H. Park frames, through the whole
 * pipeline; the same scene is queued again for each height. Also checks the
 * triangle queue never overflows while walking the park. */
static void test_band_heights_identical(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W];
  game_init(0);
  uint32_t max_queued = 0;
  for (int f = 0; f < 160; f++) {
    buttons_t b = f < 50 ? BTN_UP : f < 90 ? BTN_LEFT | BTN_UP : BTN_RIGHT;
    game_frame(b);
    if (f % 8) continue;
    for (int h = 1; h <= R_BAND_H_MAX; h++) {
      CHECK(render_game(fb)); /* queues this frame's triangles */
      r_render(h, copy_band, h == 1 ? ref : fb);
      if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
    }
    const r_stats_t *st = r_stats();
    CHECK(st->tris_dropped == 0);
    if (st->tris_queued > max_queued) max_queued = st->tris_queued;
  }
  printf("park: at most %lu screen triangles queued (R_MAX_TRIS %d)\n",
         (unsigned long)max_queued, R_MAX_TRIS);
}

/* LOD cross-fades (raster.h r_set_dither): an object dithered at keep k
 * and its complement (flip) cover every pixel exactly once between them,
 * the kept one k/16 of the screen, at any dither phase (the camcorder's
 * grain moves it) and the same for any band height. */
static void test_lod_dither(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W], ref[FB_H][FB_W];
  const float iw[3] = {1, 1, 1};
  const float q1[3][2] = {{0, 0}, {160, 0}, {160, 120}};
  const float q2[3][2] = {{0, 0}, {160, 120}, {0, 120}};
  static const uint8_t k_phase[] = {0, 5, 15};
  for (unsigned ph = 0; ph < sizeof k_phase; ph++) {
    for (int k = 0; k <= R_DITHER_ALL; k++) {
      r_camera_t cam = test_camera();
      cam.dither_phase = k_phase[ph];
      for (int flip = 0; flip < 2; flip++) {
        r_begin(&cam);
        r_set_dither(k, flip != 0);
        r_fill_test_triangle(q1, iw, 0x1234);
        r_fill_test_triangle(q2, iw, 0x1234);
        if (flip) {
          flush(b);
          r_render(R_BAND_H_MAX, copy_band, ref);
          CHECK(memcmp(ref, b, sizeof b) == 0);
        } else {
          flush(a);
        }
      }
      int na = 0, once = 0;
      for (int y = 0; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++) {
          na += a[y][x] == 0x1234;
          once += (a[y][x] == 0x1234) + (b[y][x] == 0x1234) == 1;
        }
      CHECK(once == FB_W * FB_H);
      CHECK(na == k * FB_W * FB_H / R_DITHER_ALL);
    }
  }
}

/* The skyline (raster.h r_set_skyline): per column, the near layer's
 * colour from its top row down to its base, the ground's below that, the
 * far layer's between its own top and the near one's, the sky above;
 * triangles are drawn over it; any band height. */
static void test_skyline_layers(void) {
  static color_t fb[FB_H][FB_W], ref[FB_H][FB_W];
  static r_skyline_t sl;
  for (int x = 0; x < FB_W; x++) {
    sl.top[x] = (uint8_t)(40 + x % 30);
    sl.top2[x] = (uint8_t)(x < 80 ? 20 + x % 7 : FB_H);
    sl.col[x] = 0x4208;
    sl.col2[x] = 0x8410;
    sl.base[x] = (uint8_t)(sl.top[x] + 5 + x % 11);
    sl.col3[x] = 0x07E0;
  }
  r_camera_t cam = test_camera();
  cam.sky = 0x001F;
  cam.sky_top = 0x001F;
  const float iw[3] = {1, 1, 1};
  const float t[3][2] = {{10, 100}, {150, 100}, {80, 119}};
  for (int pass = 0; pass < 2; pass++) {
    r_begin(&cam);
    r_set_skyline(&sl);
    r_fill_test_triangle(t, iw, 0xFFE0);
    if (pass == 0) {
      r_render(R_BAND_H_MAX, copy_band, ref);
    } else {
      flush(fb);
      CHECK(memcmp(ref, fb, sizeof fb) == 0);
    }
  }
  for (int x = 0; x < FB_W; x++) {
    CHECK(fb[sl.top[x]][x] == 0x4208 && fb[sl.top[x] - 1][x] != 0x4208);
    CHECK(fb[sl.base[x] - 1][x] == 0x4208 && fb[sl.base[x]][x] == 0x07E0);
    if (x < 80) {
      CHECK(fb[sl.top2[x]][x] == 0x8410);
      CHECK(fb[sl.top2[x] - 1][x] != 0x8410 && fb[sl.top2[x] - 1][x] != 0x4208);
    } else {
      CHECK(fb[sl.top[x] - 1][x] != 0x8410);
    }
  }
  CHECK(fb[105][80] == 0xFFE0); /* the triangle over it */
  CHECK(fb[FB_H - 1][0] == 0x07E0 && fb[FB_H - 1][FB_W - 1] == 0x07E0);
}

/* Gouraud (per-corner colours, mesh_t.vcol). A wall facing the camera,
 * dark blue at the bottom and yellow at the top: each row is one colour
 * (the gradient is vertical), the channels run from one end to the other,
 * and the image is the same for every band height. Then a ground quad
 * with a gradient across and along it, through the near plane and into
 * the fog: every pixel stays within its corners' and the sky's range. */
static void test_gouraud(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W];
  static const vec3_t wv[] = {{-2, -1, 0}, {2, -1, 0}, {2, 1, 0}, {-2, 1, 0}};
  static const mesh_tri_t wt[] = {{{0, 1, 2}, 0}, {{0, 2, 3}, 0}};
  const color_t lo = RGB565(40, 0, 200), hi = RGB565(248, 252, 0);
  static color_t wc[6];
  wc[0] = wc[1] = wc[3] = lo; /* corners 0, 1 (bottom), 0 */
  wc[2] = wc[4] = wc[5] = hi; /* corners 2, 3 (top) */
  const mesh_t wall = {wv, wt, 4, 2, {0, 0, 0}, 2.3f, wc, 0, NULL, NULL};
  r_camera_t cam = test_camera();
  cam.ambient = 1.0f; /* lit colour = base colour */
  mat4_t id = m4_identity();
  for (int h = 1; h <= R_BAND_H_MAX; h++) {
    r_begin(&cam);
    r_draw(&wall, &id);
    r_render(h, copy_band, h == 1 ? ref : fb);
    if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
  }
  CHECK(r_stats()->g_queued == 2 && r_stats()->g_scanned > 0);
  int rows = 0, prev_r = 99, bad = 0;
  for (int y = 0; y < FB_H; y++) {
    int x0 = -1, x1 = -1;
    for (int x = 0; x < FB_W; x++)
      if (ref[y][x] != 0) {
        if (x0 < 0) x0 = x;
        x1 = x;
      }
    if (x0 < 0) continue;
    rows++;
    for (int x = x0; x <= x1; x++) bad += ref[y][x] != ref[y][x0];
    int r = ref[y][x0] >> 11, g = (ref[y][x0] >> 5) & 63, b = ref[y][x0] & 31;
    bad += r > prev_r; /* top (yellow, r 31) to bottom (r 5) */
    prev_r = r;
    bad += r < 5 || r > 31 || g > 63 || b > 25;
  }
  CHECK(rows > 20 && bad == 0);
  int top_r = 0, bot_r = 99;
  for (int y = 0; y < FB_H; y++)
    if (ref[y][FB_W / 2] != 0) {
      int r = ref[y][FB_W / 2] >> 11;
      if (top_r == 0) top_r = r;
      bot_r = r;
    }
  CHECK(top_r >= 30 && bot_r <= 6); /* each end within a level of its corner */

  /* Ground through the near plane into the fog: channels within range. */
  static const vec3_t gv[] = {
      {-60, 0, 2}, {60, 0, 2}, {60, 0, -60}, {-60, 0, -60}};
  static const mesh_tri_t gt[] = {{{0, 1, 2}, 0}, {{0, 2, 3}, 0}};
  static color_t gc[6];
  const color_t a = RGB565(0, 0, 0), b = RGB565(248, 0, 0),
                c = RGB565(0, 252, 248), sky = RGB565(0, 0, 248);
  gc[0] = a, gc[1] = b, gc[2] = c, gc[3] = a, gc[4] = c, gc[5] = a;
  const mesh_t ground = {gv, gt, 4, 2, {0, 0, -29}, 70.0f, gc, 0, NULL, NULL};
  cam.eye = v3(0, 1.0f, 0);
  cam.target = v3(0.3f, 0.5f, -5);
  cam.fog_start = 10;
  cam.fog_end = 40;
  cam.sky = sky;
  for (int h = 1; h <= R_BAND_H_MAX; h += 7) {
    r_begin(&cam);
    r_draw(&ground, &id);
    r_render(h, copy_band, h == 1 ? ref : fb);
    if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
  }
  CHECK(r_stats()->g_fog > 0);
  int drawn = 0, odd = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      color_t p = ref[y][x];
      if (p == sky) continue;
      drawn++;
      /* all corners and the sky have b = 0 or 31, g = 0 or 63, r = 0 or
       * 31; a blend can be anything in between, but nothing wraps: green
       * only comes from corner c, which also has full blue */
      int g = (p >> 5) & 63, bl = p & 31;
      odd += g > 8 && bl < g / 2 - 4;
    }
  CHECK(drawn > 3000 && odd == 0);
}

/* A prelit mesh (mesh_t.prelit) is drawn in its own colours whatever
 * the light, and a Gouraud triangle wholly beyond R_GOURAUD_FAR is drawn
 * flat in its corners' average. */
static void test_prelit_and_shading_lod(void) {
  static color_t fb[FB_H][FB_W];
  static const vec3_t wv[] = {{-2, -1, 0}, {2, -1, 0}, {2, 1, 0}, {-2, 1, 0}};
  static const mesh_tri_t wt[] = {{{0, 1, 2}, RGB565(200, 40, 40)},
                                  {{0, 2, 3}, RGB565(200, 40, 40)}};
  const mesh_t lit = {wv, wt, 4, 2, {0, 0, 0}, 2.3f, NULL, 0, NULL, NULL};
  const mesh_t pre = {wv, wt, 4, 2, {0, 0, 0}, 2.3f, NULL, 1, NULL, NULL};
  r_camera_t cam = test_camera();
  cam.light_dir = v3(0, 0, 1); /* from behind the eye: the wall is unlit */
  cam.ambient = 0.25f;
  mat4_t id = m4_identity();
  r_begin(&cam);
  r_draw(&pre, &id);
  flush(fb);
  CHECK(fb[FB_H / 2][FB_W / 2] == RGB565(200, 40, 40));
  CHECK(r_stats()->tris_lit == 0);
  r_begin(&cam);
  r_draw(&lit, &id);
  flush(fb);
  CHECK(fb[FB_H / 2][FB_W / 2] != RGB565(200, 40, 40)); /* ambient only */
  CHECK(r_stats()->tris_lit == 2);

  /* Shading LOD: the same Gouraud wall near and far. */
  static color_t wc[6];
  const color_t lo = RGB565(0, 0, 248), hi = RGB565(248, 0, 0);
  wc[0] = wc[1] = wc[3] = lo;
  wc[2] = wc[4] = wc[5] = hi;
  const mesh_t g = {wv, wt, 4, 2, {0, 0, 0}, 2.3f, wc, 1, NULL, NULL};
  cam = test_camera();
  cam.fog_start = 100;
  cam.fog_end = 120;
  for (int far = 0; far < 2; far++) {
    mat4_t m = m4_translate(v3(0, 0, far ? -(R_GOURAUD_FAR + 2.0f) : 0));
    r_begin(&cam);
    r_draw(&g, &m);
    flush(fb);
    const r_stats_t *st = r_stats();
    CHECK(st->g_queued == (far ? 0u : 2u) && st->g_far == (far ? 2u : 0u));
    int colours = 0;
    color_t seen[8];
    for (int y = 0; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) {
        color_t c = fb[y][x];
        if (c == cam.sky) continue;
        int k = 0;
        while (k < colours && seen[k] != c) k++;
        if (k == colours && colours < 8) seen[colours++] = c;
      }
    CHECK(far ? colours == 2 : colours == 8); /* two flat halves; a ramp */
  }
}

/* Decals (r_draw_decal) on a grey ground seen at a slant, with a post
 * standing in front of them: a paint decal (8x8 texels, a checker of red
 * and transparent 2x2 blocks) and a darken one (k = 16: half). Each image
 * is the same for every band height; a decal only changes ground pixels
 * (never the post's), the paint one to exactly its colour (ambient 1)
 * with ground still showing through its transparent texels, the darken
 * one to exactly half the ground's channels; one facing away isn't
 * drawn. */
/* A cast shadow (r_draw_shadow): a cube 1.2..2.8 m up, the sun at 45
 * degrees from -x, onto the ground (y = 0) with a plate at y = 0.5 in
 * the shadow's way. Only ground pixels darken, each by the factor
 * (half), whatever overlaps (drawn twice: the same image); the plate
 * isn't touched; the shadow lies where the cube's projection is (its
 * middle x + 2, z 0, darkened; the cube's own x, beside it, isn't). */
static void test_cast_shadow(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W], c[FB_H][FB_W];
  static const vec3_t gv[] = {{-10, 0, -10}, {10, 0, -10}, {10, 0, 10},
                              {-10, 0, 10}, {2.5f, 0.5f, -0.5f},
                              {4.5f, 0.5f, -0.5f}, {4.5f, 0.5f, 0.5f},
                              {2.5f, 0.5f, 0.5f}};
  static const mesh_tri_t gt[] = {{{0, 2, 1}, RGB565(200, 200, 200)},
                                  {{0, 3, 2}, RGB565(200, 200, 200)},
                                  {{4, 6, 5}, RGB565(40, 200, 40)},
                                  {{4, 7, 6}, RGB565(40, 200, 40)}};
  const mesh_t ground = {gv, gt, 8, 4, {0, 0, 0}, 15.0f, NULL, 1, NULL, NULL};
  r_camera_t cam = test_camera();
  cam.eye = v3(0, 7, 7);
  cam.target = v3(1.5f, 0, 0);
  cam.light_dir = v3(1, -1, 0);
  const mat4_t id = m4_identity(), cube = m4_translate(v3(0, 2, 0));
  const color_t k = RGB565(128, 128, 128);
  for (int pass = 0; pass < 3; pass++) {
    r_begin(&cam);
    r_draw(&ground, &id);
    for (int i = 0; i < pass; i++) r_draw_shadow(&mesh_cube, &cube, 0.0f, k);
    flush(pass == 0 ? a : pass == 1 ? b : c);
  }
  CHECK(memcmp(b, c, sizeof b) == 0);
  /* The adaptive draw distance pulling the level's overlays in to a few
   * metres (shade_far, short of the shadow) leaves it alone. */
  cam.shade_far = 3.0f;
  r_begin(&cam);
  r_draw(&ground, &id);
  r_draw_shadow(&mesh_cube, &cube, 0.0f, k);
  flush(c);
  CHECK(memcmp(b, c, sizeof b) == 0);
  cam.shade_far = 0.0f;
  int dark = 0, wrong = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      if (a[y][x] == b[y][x]) continue;
      dark++;
      const color_t want = (color_t)((((200 >> 3) * 16 >> 5) << 11) |
                                     (((200 >> 2) * 32 >> 6) << 5) |
                                     ((200 >> 3) * 16 >> 5));
      if (a[y][x] != RGB565(200, 200, 200) || b[y][x] != want) wrong++;
    }
  CHECK(dark > 200 && wrong == 0);
  /* where: the screen pixels of a small red probe on the ground */
  static const vec3_t pv[] = {{-0.15f, 0, -0.15f}, {0.15f, 0, -0.15f},
                              {0.15f, 0, 0.15f}, {-0.15f, 0, 0.15f}};
  static const mesh_tri_t pt[] = {{{0, 2, 1}, RGB565(255, 0, 0)},
                                  {{0, 3, 2}, RGB565(255, 0, 0)}};
  const mesh_t probe = {pv, pt, 4, 2, {0, 0, 0}, 0.25f, NULL, 1, NULL, NULL};
  for (int at = 0; at < 2; at++) {
    const mat4_t m = m4_translate(v3(at ? 2.0f : -0.6f, 0.001f, 0));
    r_begin(&cam);
    r_draw(&ground, &id);
    r_draw(&probe, &m);
    flush(c);
    int px = -1, py = -1;
    for (int y = 0; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++)
        if (c[y][x] == RGB565(255, 0, 0)) {
          px = x;
          py = y;
        }
    CHECK(px >= 0);
    if (px >= 0) CHECK((a[py][px] != b[py][px]) == (at == 1));
  }
}

/* A shadow onto any plane (r_draw_shadow_on): with the plane y = 0 the
 * same image as r_draw_shadow; on a plane tilted 30 degrees toward the
 * sun it darkens; on one facing away from it, nothing. */
static void test_cast_shadow_on(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W], c[FB_H][FB_W];
  static const vec3_t gv[] = {{-10, 0, -10}, {10, 0, -10}, {10, 0, 10},
                              {-10, 0, 10}};
  static const mesh_tri_t gt[] = {{{0, 2, 1}, RGB565(200, 200, 200)},
                                  {{0, 3, 2}, RGB565(200, 200, 200)}};
  const mesh_t ground = {gv, gt, 4, 2, {0, 0, 0}, 15.0f, NULL, 1, NULL, NULL};
  r_camera_t cam = test_camera();
  cam.eye = v3(0, 7, 7);
  cam.target = v3(1.5f, 0, 0);
  cam.light_dir = v3(1, -1, 0);
  const mat4_t id = m4_identity(), cube = m4_translate(v3(0, 2, 0));
  const color_t k = RGB565(128, 128, 128);
  for (int pass = 0; pass < 2; pass++) {
    r_begin(&cam);
    r_draw(&ground, &id);
    if (pass) r_draw_shadow_on(&mesh_cube, &cube, v3(0, 1, 0), v3(0, 0, 0), k);
    else r_draw_shadow(&mesh_cube, &cube, 0.0f, k);
    flush(pass ? b : a);
  }
  int same = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) same += a[y][x] == b[y][x];
  CHECK(same >= FB_W * FB_H - 8); /* rounding at the outline's edge */
  /* the ground tilted about z: up toward -x (the sun's side), 30 deg */
  const float s30 = 0.5f, c30 = 0.8660254f;
  const mat4_t tilt = m4_from_basis(v3(c30, s30, 0), v3(-s30, c30, 0),
                                    v3(0, 0, 1), v3(0, 0, 0));
  for (int away = 0; away < 2; away++) {
    const mat4_t *m = &tilt;
    /* away: tilted 60 deg the other way, past the sun's 45 */
    const mat4_t flip = m4_from_basis(v3(0.5f, -c30, 0), v3(c30, 0.5f, 0),
                                      v3(0, 0, 1), v3(0, 0, 0));
    if (away) m = &flip;
    const vec3_t n = away ? v3(c30, 0.5f, 0) : v3(-s30, c30, 0);
    r_begin(&cam);
    r_draw(&ground, m);
    flush(a);
    r_begin(&cam);
    r_draw(&ground, m);
    r_draw_shadow_on(&mesh_cube, &cube, n, v3(0, 0, 0), k);
    flush(c);
    int dark = 0;
    for (int y = 0; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) dark += a[y][x] != c[y][x];
    CHECK(away ? dark == 0 : dark > 200);
  }
}

static void unpack565(color_t c, int *r, int *g, int *b) {
  *r = c >> 11;
  *g = (c >> 5) & 63;
  *b = c & 31;
}

/* Added light (r_draw_glow): a glowing quad at z = 0 over a grey ground,
 * half hidden by a wall nearer the eye. Where it shows, each channel goes
 * up by exactly its light (no fog, no saturation here); the wall's
 * pixels never change. And the haze (sun_haze): the sky at the horizon
 * looking toward the sun is brighter than looking away. */
static void test_glow_and_haze(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W];
  static const vec3_t gv[] = {{-10, 0, -10}, {10, 0, -10}, {10, 0, 10},
                              {-10, 0, 10}, {-3, 0, 2}, {0, 0, 2},
                              {0, 3, 2}, {-3, 3, 2}};
  static const mesh_tri_t gt[] = {{{0, 2, 1}, RGB565(200, 200, 200)},
                                  {{0, 3, 2}, RGB565(200, 200, 200)},
                                  {{4, 5, 6}, RGB565(40, 40, 160)},
                                  {{4, 6, 7}, RGB565(40, 40, 160)}};
  const mesh_t scene = {gv, gt, 8, 4, {0, 0, 0}, 15.0f, NULL, 1, NULL, NULL};
  r_camera_t cam = test_camera();
  cam.eye = v3(0, 2, 8);
  cam.target = v3(0, 1, 0);
  const mat4_t id = m4_identity();
  const vec3_t q[4] = {v3(-1.5f, 0.2f, 0), v3(1.5f, 0.2f, 0), v3(1.5f, 2.5f, 0),
                       v3(-1.5f, 2.5f, 0)};
  for (int pass = 0; pass < 2; pass++) {
    r_begin(&cam);
    r_draw(&scene, &id);
    if (pass) r_draw_glow(q, 4, (color_t)((4 << 11) | (8 << 5) | 4));
    flush(pass ? b : a);
  }
  int lit = 0, wrong = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      if (a[y][x] == RGB565(40, 40, 160)) wrong += b[y][x] != a[y][x];
      if (a[y][x] == b[y][x]) continue;
      lit++;
      wrong += b[y][x] != (color_t)(a[y][x] + ((4 << 11) | (8 << 5) | 4));
    }
  CHECK(lit > 500 && wrong == 0);

  /* haze: the sun low in the -x direction */
  cam = test_camera();
  game_sun_camera(&cam);
  cam.light_dir = v3(1, -0.4f, 0);
  color_t toward, away;
  cam.eye = v3(0, 1, 0);
  cam.target = v3(-10, 1, 0);
  r_begin(&cam);
  toward = r_sky_at(FB_W / 2, FB_H / 2);
  cam.target = v3(10, 1, 0);
  r_begin(&cam);
  away = r_sky_at(FB_W / 2, FB_H / 2);
  CHECK(away == cam.sky);
  int tr, tg, tb, ar, ag, ab;
  unpack565(toward, &tr, &tg, &tb);
  unpack565(away, &ar, &ag, &ab);
  CHECK(tr >= ar && tg > ag && tb > ab);
}

/* Puddles (reflect decals): a big one on grey ground ahead, the sun low
 * ahead: it shows its glint (near-white pixels below the horizon) and
 * the sky mirrored (pixels unlike the ground, never darker than the
 * water alone); with the sun behind the eye, no glint. */
static void test_puddle(void) {
  static color_t fb[FB_H][FB_W];
  static const vec3_t gv[] = {{-30, 0, -40}, {30, 0, -40}, {30, 0, 10},
                              {-30, 0, 10}};
  static const mesh_tri_t gt[] = {{{0, 2, 1}, RGB565(120, 120, 120)},
                                  {{0, 3, 2}, RGB565(120, 120, 120)}};
  const mesh_t ground = {gv, gt, 4, 2, {0, -5, -15}, 40.0f, NULL, 1, NULL, NULL};
  const mat4_t id = m4_identity();
  const vec3_t q[4] = {v3(-6, 0.01f, -16), v3(6, 0.01f, -16), v3(6, 0.01f, -2),
                       v3(-6, 0.01f, -2)};
  for (int behind = 0; behind < 2; behind++) {
    r_camera_t cam = test_camera();
    game_sun_camera(&cam);
    cam.eye = v3(0, 1.5f, 4);
    cam.target = v3(0, 0.5f, -10);
    cam.fog_start = 60;
    cam.fog_end = 80;
    cam.light_dir = v3(0, -0.25f, behind ? -1.0f : 1.0f);
    r_begin(&cam);
    r_draw(&ground, &id);
    r_draw_decal(q, v3(0, 1, 0), &k_decal_tex[DTEX_PUDDLE_B],
                 k_decal_pal[DPAL_PUDDLE], 1.0f);
    flush(fb);
    int glint = 0, wet = 0;
    for (int y = FB_H / 2; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) {
        int r, g, b;
        unpack565(fb[y][x], &r, &g, &b);
        if (r >= 29 && g >= 58 && b >= 24) glint++;
        if (fb[y][x] != RGB565(120, 120, 120)) wet++;
      }
    CHECK(wet > 300);
    CHECK(behind ? glint == 0 : glint > 3);
  }
}

/* Lens flare: r_sun_visible goes by the last frame's z (1 with the sun in
 * clear sky, 0 behind a wall), and r_flare adds light, saturating. */
static void test_sun_flare(void) {
  static color_t fb[FB_H][FB_W];
  static const vec3_t wv[] = {{-20, -5, -20}, {20, -5, -20}, {20, 30, -20},
                              {-20, 30, -20}};
  static const mesh_tri_t wt[] = {{{0, 1, 2}, RGB565(40, 40, 40)},
                                  {{0, 2, 3}, RGB565(40, 40, 40)}};
  const mesh_t wall = {wv, wt, 4, 2, {0, 12, -20}, 30.0f, NULL, 0, NULL, NULL};
  const mat4_t id = m4_identity();
  for (int blocked = 0; blocked < 2; blocked++) {
    r_camera_t cam = test_camera();
    game_sun_camera(&cam);
    cam.light_dir = v3(0, -0.3f, 1.0f);
    cam.eye = v3(0, 1.5f, 4);
    cam.target = v3(0, 1.5f + 3.0f, 4 - 10.0f);
    cam.fog_start = 60;
    cam.fog_end = 80;
    for (int frame = 0; frame < 2; frame++) {
      r_begin(&cam);
      if (blocked) r_draw(&wall, &id);
      flush(fb);
    }
    float sx, sy;
    CHECK(r_sun_screen(&sx, &sy));
    CHECK(sx > 40 && sx < FB_W - 40 && sy > 20 && sy < FB_H - 20);
    CHECK(blocked ? r_sun_visible() == 0.0f : r_sun_visible() == 1.0f);
  }
  /* a flare on the dark wall: its inner half adds in full, outer half */
  r_camera_t cam = test_camera();
  r_begin(&cam);
  r_draw(&wall, &id);
  r_flare(80, 60, 8, RGB565(64, 64, 64));
  flush(fb);
  const color_t base = fb[60][20], mid = fb[60][80], rim = fb[60][86];
  CHECK(mid != base && rim != base && mid != rim);
  CHECK((mid & 31) == (base & 31) + 8 && (rim & 31) == (base & 31) + 4);
  CHECK(fb[60][95] == base);
}

/* A shade decal (r_texture_t darken 3, shadow decals): each pixel of the
 * ground under it times its factor per channel; two over each other
 * darken once (z marked); a plate standing above the ground, under the
 * decal's outline, isn't touched. */
static void test_shade_decal(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W], c[FB_H][FB_W];
  static const vec3_t gv[] = {{-10, 0, -10}, {10, 0, -10}, {10, 0, 10},
                              {-10, 0, 10}, {0.5f, 0.6f, -0.5f},
                              {1.5f, 0.6f, -0.5f}, {1.5f, 0.6f, 0.5f},
                              {0.5f, 0.6f, 0.5f}};
  static const mesh_tri_t gt[] = {{{0, 2, 1}, RGB565(200, 200, 200)},
                                  {{0, 3, 2}, RGB565(200, 200, 200)},
                                  {{4, 6, 5}, RGB565(40, 200, 40)},
                                  {{4, 7, 6}, RGB565(40, 200, 40)}};
  const mesh_t ground = {gv, gt, 8, 4, {0, 0, 0}, 15.0f, NULL, 1, NULL, NULL};
  static uint8_t solid[8 * 4];
  memset(solid, 0x11, sizeof solid);
  const r_texture_t shade = {solid, 3, 3, 3};
  color_t pal[16] = {0};
  pal[1] = (color_t)((16 << 11) | (32 << 5) | 16); /* half each channel */
  r_camera_t cam = test_camera();
  cam.eye = v3(0, 6, 6);
  cam.target = v3(0, 0, 0);
  const vec3_t up = v3(0, 1, 0);
  const vec3_t q[4] = {v3(-2, 0.01f, -2), v3(2, 0.01f, -2), v3(2, 0.01f, 2),
                       v3(-2, 0.01f, 2)};
  const mat4_t id = m4_identity();
  for (int pass = 0; pass < 3; pass++) {
    r_begin(&cam);
    r_draw(&ground, &id);
    for (int i = 0; i < pass; i++) r_draw_decal(q, up, &shade, pal, 1.0f);
    flush(pass == 0 ? a : pass == 1 ? b : c);
  }
  CHECK(memcmp(b, c, sizeof b) == 0);
  int dark = 0, wrong = 0;
  const color_t g0 = RGB565(200, 200, 200);
  const color_t half = (color_t)((((g0 >> 11) * 16 >> 5) << 11) |
                                 ((((g0 >> 5) & 63) * 32 >> 6) << 5) |
                                 ((g0 & 31) * 16 >> 5));
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      if (a[y][x] == b[y][x]) continue;
      dark++;
      if (a[y][x] != g0 || b[y][x] != half) wrong++;
    }
  CHECK(dark > 300 && wrong == 0);
}

static void test_decals(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W], bare[FB_H][FB_W];
  static const vec3_t gv[] = {
      {-10, 0, 10}, {10, 0, 10}, {10, 0, -10}, {-10, 0, -10}};
  static const mesh_tri_t gt[] = {{{0, 1, 2}, RGB565(128, 128, 128)},
                                  {{0, 2, 3}, RGB565(128, 128, 128)}};
  const mesh_t ground = {gv, gt, 4, 2, {0, 0, 0}, 14.2f, NULL, 0, NULL, NULL};
  /* the post: a quad facing the camera, in front of the decals */
  static const vec3_t pv[] = {
      {-0.2f, 0, 1.5f}, {0.2f, 0, 1.5f}, {0.2f, 1.5f, 1.5f}, {-0.2f, 1.5f, 1.5f}};
  static const mesh_tri_t pt[] = {{{0, 1, 2}, RGB565(0, 0, 255)},
                                  {{0, 2, 3}, RGB565(0, 0, 255)}};
  const mesh_t post = {pv, pt, 4, 2, {0, 0.75f, 1.5f}, 0.8f, NULL, 0, NULL, NULL};
  static uint8_t checker[8 * 4], solid[8 * 4];
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x += 2) {
      int on = ((x / 2) + (y / 2)) % 2;
      checker[y * 4 + x / 2] = on ? 0x11 : 0x00;
      solid[y * 4 + x / 2] = 0x11;
    }
  const r_texture_t paint = {checker, 3, 3, 0}, dark = {solid, 3, 3, 1};
  const color_t red = RGB565(255, 0, 0);
  const color_t pal_paint[16] = {0, red}, pal_dark[16] = {32, 16};
  const vec3_t up = v3(0, 1, 0);
  /* corners: top-left, top-right, bottom-right, bottom-left */
  const vec3_t qa[4] = {{-2.5f, 0.01f, -1}, {-0.5f, 0.01f, -1},
                        {-0.5f, 0.01f, 1}, {-2.5f, 0.01f, 1}};
  const vec3_t qb[4] = {{0.5f, 0.01f, -1}, {2.5f, 0.01f, -1},
                        {2.5f, 0.01f, 1}, {0.5f, 0.01f, 1}};
  r_camera_t cam = test_camera();
  cam.ambient = 1.0f;
  cam.eye = v3(0, 2.5f, 5);
  cam.target = v3(0, 0, 0);
  mat4_t id = m4_identity();

  r_begin(&cam);
  r_draw(&ground, &id);
  r_draw(&post, &id);
  r_render(R_BAND_H_MAX, copy_band, bare);
  for (int h = 1; h <= R_BAND_H_MAX; h++) {
    r_begin(&cam);
    r_draw(&ground, &id);
    r_draw_decal(qa, up, &paint, pal_paint, 1.0f);
    r_draw_decal(qb, up, &dark, pal_dark, 1.0f);
    r_draw(&post, &id); /* order doesn't matter: decals are filled last */
    r_render(h, copy_band, h == 1 ? ref : fb);
    if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
  }
  const r_stats_t *st = r_stats();
  CHECK(st->d_queued == 2 && st->d_tris >= 4 && st->decals_dropped == 0);
  CHECK(st->d_written > 0 && st->d_darkened > 0);
  const color_t grey = bare[60][2], blue = RGB565(0, 0, 255);
  const color_t half = (color_t)((grey >> 11 >> 1 << 11) |
                                 (((grey >> 5) & 63) >> 1 << 5) |
                                 ((grey & 31) >> 1));
  int n_red = 0, n_half = 0, n_grey_left = 0, bad = 0, post_px = 0;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      color_t b = bare[y][x], p = ref[y][x];
      post_px += b == blue;
      if (b == blue) bad += p != blue; /* the post stays in front */
      if (p == b) {
        n_grey_left += x < FB_W / 2 && b != blue && y > 60 && y < 100;
        continue;
      }
      if (p == red && x < FB_W / 2) n_red++;
      else if (p == half && x >= FB_W / 2) n_half++;
      else bad++;
    }
  CHECK(post_px > 50 && bad == 0);
  CHECK(n_red > 200 && n_half > 400 && n_grey_left > 200);

  /* Facing away (the eye is above, the normal points down): not drawn. */
  r_begin(&cam);
  r_draw(&ground, &id);
  r_draw_decal(qa, v3(0, -1, 0), &paint, pal_paint, 1.0f);
  r_render(R_BAND_H_MAX, copy_band, fb);
  CHECK(r_stats()->d_queued == 0);
}

/* Every city decal's texture and palette fit each other (puddles: the
 * puddle palette). */
static void test_level_decals(void) {
  const level_t *lv = &k_level_city;
  CHECK(lv->n_decals > 40);
  int bad = 0;
  for (int i = 0; i < lv->n_decals; i++) {
    const lvl_decal_t *d = &lv->decals[i];
    bad += d->tex >= DTEX_COUNT || d->pal >= DPAL_COUNT;
    { /* unit normal and right, at right angles (Q14) */
      const long nn = (long)d->n[0] * d->n[0] + (long)d->n[1] * d->n[1] +
                      (long)d->n[2] * d->n[2],
                 uu = (long)d->u[0] * d->u[0] + (long)d->u[1] * d->u[1] +
                      (long)d->u[2] * d->u[2],
                 nu = (long)d->n[0] * d->u[0] + (long)d->n[1] * d->u[1] +
                      (long)d->n[2] * d->u[2];
      const long one = 16384L * 16384L;
      bad += labs(nn - one) > one / 500 || labs(uu - one) > one / 500 ||
             labs(nu) > one / 500;
    }
    if (d->tex < DTEX_COUNT)
      bad += k_decal_tex[d->tex].darken == 2
                 ? d->pal != DPAL_PUDDLE
                 : (k_decal_tex[d->tex].darken != 0) != (d->pal == DPAL_DARK);
  }
  CHECK(bad == 0);
  for (int t = 0; t < DTEX_COUNT; t++) {
    const r_texture_t *tx = &k_decal_tex[t];
    CHECK(tx->wlog2 >= 3 && tx->wlog2 <= 5 && tx->hlog2 >= 3 && tx->hlog2 <= 5);
  }
}

/* ---------------------------------------------------------- physics ---- */

/* A skater and chase camera stepped together, checking every tick that the
 * camera keeps clear of the geometry and the board stays above ground. */
typedef struct {
  skater_t sk;
  chase_cam_t cam;
  float max_air_y;
  int cam_bad, below_ground;
} sim_t;

static void sim_reset(sim_t *m, float x, float z, float yaw) {
  memset(m, 0, sizeof *m);
  park_set_level(&k_level_lab);
  skater_reset(&m->sk, x, z, yaw);
  cam_reset(&m->cam, &m->sk);
}

static skater_input_t inp(bool push, bool left, bool right, bool brake) {
  skater_input_t in = {0};
  in.push = push;
  in.left = left;
  in.right = right;
  in.brake = brake;
  return in;
}

static void sim_run(sim_t *m, float seconds, skater_input_t in) {
  int ticks = (int)(seconds * TICK_HZ + 0.5f);
  for (int i = 0; i < ticks; i++) {
    uint32_t respawns = m->sk.respawns;
    skater_step(&m->sk, in);
    /* After a respawn the camera starts afresh, as in the game. */
    if (m->sk.respawns != respawns) cam_reset(&m->cam, &m->sk);
    cam_update(&m->cam, &m->sk);
    bool bad_eye = park_solid(m->cam.eye, CAM_MARGIN - 0.01f);
    bool bad_near = v3_length(v3_sub(m->cam.eye, m->cam.focus)) < 0.5f;
    /* below the ground, unless over a pit (a sunken bowl) or in a
     * tunnel (the valley's head is the storm drain's mouth) */
    bool bad_y = m->sk.pos.y < -0.01f && !park_in_hole(m->sk.pos) &&
                 !park_underground(m->sk.pos);
    /* SIM_TRACE=1 build/test/run_tests prints each failing tick. */
    if ((bad_eye || bad_near || bad_y) && getenv("SIM_TRACE"))
      printf("bad eye %d near %d y %d: pos %.3f %.3f %.3f vel %.2f %.2f %.2f "
             "grounded %d surface %d eye %.2f %.2f %.2f focus %.2f %.2f "
             "%.2f\n",
             bad_eye, bad_near, bad_y, m->sk.pos.x, m->sk.pos.y, m->sk.pos.z,
             m->sk.vel.x, m->sk.vel.y, m->sk.vel.z, m->sk.grounded,
             m->sk.surface, m->cam.eye.x, m->cam.eye.y, m->cam.eye.z,
             m->cam.focus.x, m->cam.focus.y, m->cam.focus.z);
    m->cam_bad += bad_eye + bad_near;
    m->below_ground += bad_y;
    if (!m->sk.grounded && m->sk.pos.y > m->max_air_y)
      m->max_air_y = m->sk.pos.y;
  }
}

static float heading(const skater_t *sk) {
  return m_atan2f(-sk->fwd.x, -sk->fwd.z);
}

/* Riding a surface any way up (park_surface_free) from a set speed: how
 * far round it went. */
typedef struct {
  float max_y;      /* highest the board got */
  float min_up_y;   /* lowest board up.y while on the surface (-1: upside down) */
  float cam_min_up; /* lowest camera up.y */
  bool detached;    /* left the surface while upside-ish (up.y < 0) */
  int bails_at;     /* tick of the first bail, -1 */
} tube_run_t;

static tube_run_t tube_run(sim_t *m, float seconds, skater_input_t in) {
  tube_run_t r = {0.0f, 1.0f, 1.0f, false, -1};
  int ticks = (int)(seconds * TICK_HZ + 0.5f);
  for (int i = 0; i < ticks; i++) {
    bool was = m->sk.grounded;
    float up_was = m->sk.up.y;
    uint32_t bails = m->sk.bails;
    sim_run(m, 1.0f / TICK_HZ, in);
    if (m->sk.pos.y > r.max_y) r.max_y = m->sk.pos.y;
    if (m->sk.grounded && m->sk.up.y < r.min_up_y) r.min_up_y = m->sk.up.y;
    if (m->cam.up.y < r.cam_min_up) r.cam_min_up = m->cam.up.y;
    if (was && !m->sk.grounded && up_was < 0.0f && m->sk.bails == bails)
      r.detached = true;
    if (m->sk.bails != bails && r.bails_at < 0) r.bails_at = i;
    if (getenv("TUBE_TRACE"))
      printf("  %3d pos %6.2f %5.2f %6.2f vel %6.2f %6.2f %6.2f up %5.2f %5.2f %5.2f g%d s%d bail%d\n",
             i, m->sk.pos.x, m->sk.pos.y, m->sk.pos.z, m->sk.vel.x, m->sk.vel.y,
             m->sk.vel.z, m->sk.up.x, m->sk.up.y, m->sk.up.z, m->sk.grounded,
             m->sk.surface, (int)m->sk.bails);
  }
  return r;
}

/* Loops, pipes and lofted ramps in the lab (levels/lab.lvl, its south
 * strip). On them the board stays on while v^2 x the bend outdoes the
 * gravity pulling it off: a 3 m loop is made from ~12.5 m/s and fallen
 * out of near the top from 10.5; the full pipe is carved over its
 * ceiling at speed; the loop doesn't steer the rider back to its band's
 * middle; the camera rolls round with the board and comes back exactly
 * level; and a fast rider's push speed (quirks) makes the loop
 * where the neutral one's doesn't. */
static void test_tubes(void) {
  sim_t m;
  /* The pieces are where the level says. */
  park_set_level(&k_level_lab);
  CHECK(level_spawn(&k_level_lab, "loop") >= 0);
  {
    park_hit_t hits[PARK_MAX_HITS];
    int n = park_surfaces(v3(0.0f, 6.0f, 38.5f), hits, PARK_MAX_HITS);
    bool top = false;
    for (int i = 0; i < n; i++)
      top |= park_surface_kind(hits[i].id) == SURFK_LOOP &&
             hits[i].normal.y < -0.99f && fabsf(hits[i].dist) < 0.01f;
    CHECK(top); /* the loop's top, half way across: upside down */
  }
  /* Made: in at 12.5 m/s, round, out on the exit lane, no bail. */
  sim_reset(&m, -3.0f, 37.0f, -0.5f * M_PI_F);
  m.sk.vel = v3(13.5f, 0.0f, 0.0f);
  tube_run_t r = tube_run(&m, 3.5f, inp(false, false, false, false));
  printf("loop: in at 13.5 m/s: top %.2f m, board up.y down to %.2f, camera "
         "%.2f, out at x %.1f z %.1f, %.1f m/s, bails %u\n",
         r.max_y, r.min_up_y, r.cam_min_up, m.sk.pos.x, m.sk.pos.z,
         skater_speed(&m.sk), m.sk.bails);
  CHECK(m.sk.bails == 0 && m.sk.grounded && r.max_y > 5.8f &&
        r.min_up_y < -0.99f && r.cam_min_up < -0.5f && !r.detached);
  CHECK(m.sk.pos.x > 8.0f && m.sk.pos.z > 39.0f && m.sk.pos.z < 42.5f);
  CHECK(m.cam_bad == 0);
  /* ... and the camera comes back level, exactly. */
  sim_run(&m, 2.0f, inp(false, false, false, true));
  printf("loop: 2 s on: camera up %.4f %.4f %.4f roll %.3f\n", m.cam.up.x,
         m.cam.up.y, m.cam.up.z, m.cam.roll);
  CHECK(m.cam.up.x == 0.0f && m.cam.up.y == 1.0f && m.cam.up.z == 0.0f &&
        m.cam.roll == 0.0f);
  /* No centring: rolling in straight 0.7 m off the lane's middle, the
   * rider follows the band's twist round and comes out 0.7 m off the exit
   * lane's middle too; rolling in angled (1.2 m/s sideways), the drift
   * carries them across the band and off its edge: a fall. */
  for (int k = 0; k < 2; k++) {
    sim_reset(&m, -3.0f, k ? 37.0f : 37.7f, -0.5f * M_PI_F);
    m.sk.vel = v3(13.5f, 0.0f, k ? 1.2f : 0.0f);
    m.sk.fwd = v3_normalize(m.sk.vel);
    tube_run_t q = tube_run(&m, 3.5f, inp(false, false, false, false));
    printf("loop: in %s: up to %.2f m, out at x %.1f z %.2f, bails %u\n",
           k ? "angled 1.2 m/s sideways" : "straight 0.7 m off the middle",
           q.max_y, m.sk.pos.x, m.sk.pos.z, m.sk.bails);
    if (!k)
      CHECK(m.sk.bails == 0 && m.sk.pos.x > 8.0f &&
            fabsf(m.sk.pos.z - 40.7f) < 0.15f);
    else
      CHECK(m.sk.bails == 1 && q.detached);
  }
  /* Too slow: comes off past the side, falls, lands upside down: a bail. */
  sim_reset(&m, -3.0f, 37.0f, -0.5f * M_PI_F);
  m.sk.vel = v3(10.5f, 0.0f, 0.0f);
  r = tube_run(&m, 4.0f, inp(false, false, false, false));
  printf("loop: in at 10.5 m/s: came off at up to %.2f m (board up.y %.2f), "
         "bails %u (reason %d)\n", r.max_y, r.min_up_y, m.sk.bails,
         m.sk.bail_reason);
  CHECK(r.detached && r.max_y > 4.0f && r.max_y < 5.8f && m.sk.bails == 1);
  /* The speed at which it's made: the rule, v^2 / r against g at the
   * top, less what rolling loses on the way. */
  float made = 0.0f;
  for (float v = 10.0f; v < 14.0f && made == 0.0f; v += 0.25f) {
    sim_reset(&m, -4.0f, 37.0f, -0.5f * M_PI_F);
    m.sk.vel = v3(v, 0.0f, 0.0f);
    tube_run_t q = tube_run(&m, 3.5f, inp(false, false, false, false));
    if (getenv("TUBE_SCAN"))
      printf("  %.2f m/s: top %.2f, x %.1f z %.1f, bails %u\n", v, q.max_y,
             m.sk.pos.x, m.sk.pos.z, m.sk.bails);
    if (m.sk.bails == 0 && m.sk.pos.x > 4.0f) made = v;
  }
  printf("loop: made from %.2f m/s (no losses: %.2f)\n", made,
         m_sqrtf(5.0f * GRAVITY * 3.0f));
  CHECK(made > 12.0f && made < 13.5f);

  /* The full pipe: carving across it at speed goes up the wall, over the
   * ceiling and down the other side, on the board all the way. */
  sim_reset(&m, -8.0f, 56.0f, -0.5f * M_PI_F);
  m.sk.vel = v3(5.0f, 0.0f, 11.5f);
  m.sk.fwd = v3_normalize(m.sk.vel);
  r = tube_run(&m, 1.5f, inp(false, false, false, false));
  printf("pipe: across at 11.5 m/s: up to %.2f m (ceiling 4.44), board up.y "
         "down to %.2f, bails %u\n", r.max_y, r.min_up_y, m.sk.bails);
  /* ... the camera level all the way (it stays on the pipe's axis) */
  CHECK(m.sk.bails == 0 && r.max_y > 4.3f && r.min_up_y < -0.95f &&
        !r.detached && m.cam_bad == 0 && r.cam_min_up == 1.0f);
  /* Slower, it comes off the wall short of the ceiling. */
  sim_reset(&m, -8.0f, 56.0f, -0.5f * M_PI_F);
  m.sk.vel = v3(5.0f, 0.0f, 8.5f);
  m.sk.fwd = v3_normalize(m.sk.vel);
  r = tube_run(&m, 3.0f, inp(false, false, false, false));
  printf("pipe: across at 8.5 m/s: up to %.2f m, bails %u\n", r.max_y,
         m.sk.bails);
  CHECK(r.max_y < 4.3f && r.detached && m.sk.bails == 1);
  /* Carving up from rolling along it (LEFT held), at speed. */
  sim_reset(&m, -11.0f, 56.0f, -0.5f * M_PI_F);
  m.sk.vel = v3(12.0f, 0.0f, 0.0f);
  r = tube_run(&m, 1.2f, inp(false, false, true, false));
  printf("pipe: carving at 12 m/s: up to %.2f m, board up.y down to %.2f, "
         "bails %u\n", r.max_y, r.min_up_y, m.sk.bails);
  CHECK(r.max_y > 2.5f && m.sk.bails == 0 && m.cam_bad == 0);

  /* Riding along the pipe's side wall (half way up, square to the
   * floor) without turning: nothing presses the board on (no bend along
   * the axis, gravity along the wall), so its wheels don't grip and it
   * slides down the wall (TUBE_GRIP_FULL). Moving up it, it climbs. */
  for (int k = 0; k < 2; k++) {
    sim_reset(&m, -8.0f, 56.0f, -0.5f * M_PI_F);
    m.sk.pos = v3(-8.0f, 2.19f, 56.0f + 2.25f); /* the south wall, axis height */
    m.sk.up = v3(0.0f, 0.0f, -1.0f);
    m.sk.fwd = v3(1.0f, 0.0f, 0.0f);
    m.sk.vel = v3(8.0f, k ? 6.0f : 0.0f, 0.0f);
    m.sk.surface = SURF_NONE;
    {
      park_hit_t hits[PARK_MAX_HITS];
      int n = park_surfaces(m.sk.pos, hits, PARK_MAX_HITS);
      for (int i = 0; i < n; i++)
        if (park_surface_kind(hits[i].id) == SURFK_PIPE &&
            fabsf(hits[i].dist) < 0.05f && hits[i].normal.z < -0.9f)
          m.sk.surface = hits[i].id;
    }
    CHECK(m.sk.surface != SURF_NONE);
    float y_lo = m.sk.pos.y, y_hi = m.sk.pos.y;
    for (int t = 0; t < TICK_HZ / 2; t++) {
      sim_run(&m, 1.0f / TICK_HZ, inp(false, false, false, false));
      if (m.sk.pos.y < y_lo) y_lo = m.sk.pos.y;
      if (m.sk.pos.y > y_hi) y_hi = m.sk.pos.y;
    }
    printf("pipe wall, along it at 8 m/s%s: half a second on, from 2.19 m "
           "down to %.2f, up to %.2f\n", k ? " and up it at 6" : "", y_lo,
           y_hi);
    /* slid down (with the old fixed grip it held its height); carried
     * up by its speed */
    if (!k) CHECK(y_lo < 1.7f);
    else CHECK(y_hi > 2.9f);
  }

  /* Quirks: rolling in at 12.5 m/s, pushing all the way to the loop's
   * foot: a rider with 1.5x the push speed holds the speed against the
   * friction (pushing is up to 1.5 x PUSH_MAX_SPEED) and makes it; the
   * neutral one can't push at that speed, slows and doesn't. */
  rider_t fast = k_rider_neutral; /* only the push speed of a fast one */
  for (int i = 0; i < CHARACTER_COUNT; i++)
    if (k_characters[i].rider.push_speed > fast.push_speed)
      fast.push_speed = k_characters[i].rider.push_speed;
  CHECK(fast.push_speed > 1.2f);
  for (int k = 0; k < 2; k++) {
    sim_reset(&m, -14.0f, 37.0f, -0.5f * M_PI_F);
    skater_set_rider(&m.sk, k ? &fast : &k_rider_neutral);
    m.sk.vel = v3(12.5f, 0.0f, 0.0f);
    tube_run_t q = {0.0f, 1.0f, 1.0f, false, -1};
    for (int t = 0; t < 8 * TICK_HZ; t++) { /* push until the loop's foot */
      tube_run_t s1 = tube_run(&m, 1.0f / TICK_HZ,
                               inp(m.sk.pos.x < -0.5f && m.sk.pos.y < 0.01f &&
                                       m.sk.bails == 0, false, false, false));
      if (s1.max_y > q.max_y) q.max_y = s1.max_y;
    }
    printf("loop: pushing in, %s: top %.2f m, out at x %.1f, bails %u\n",
           k ? "fast rider" : "neutral", q.max_y, m.sk.pos.x, m.sk.bails);
    if (k) CHECK(m.sk.bails == 0 && q.max_y > 5.8f && m.sk.pos.x > 4.0f);
    else CHECK(q.max_y < 5.8f && m.sk.pos.x < 0.0f); /* not made */
  }

  /* The lofted ramp: 1.5 m high at its west end, 4 m at its east. At
   * 7 m/s (2.5 m of climb) the west end is cleared, the board out over its
   * coping into the air; the east end is climbed part way and ridden back
   * down, never leaving it. */
  for (int k = 0; k < 2; k++) {
    sim_reset(&m, k ? 25.0f : 7.0f, 38.0f, M_PI_F);
    m.sk.vel = v3(0.0f, 0.0f, 7.0f);
    r = tube_run(&m, 3.0f, inp(false, false, false, false));
    bool aired = m.max_air_y > 0.0f;
    printf("loft: %s end at 7 m/s: up to %.2f m, %s, bails %u, back at z "
           "%.1f\n", k ? "high" : "low", r.max_y,
           aired ? "aired" : "stayed on", m.sk.bails, m.sk.pos.z);
    if (k) CHECK(!aired && r.max_y > 2.0f && r.max_y < 3.0f &&
                 m.sk.bails == 0 && m.sk.pos.z < 43.0f);
    else CHECK(aired && r.max_y > 1.5f);
  }
}

/* The lab's loops from their roll-ins, played through the game: push
 * off the deck for half a second, then coast. The small and big loops are
 * made (over the top, out along the exit lane, no bail); the slow one
 * isn't (comes off near its top and bails). The mini ramp carries a
 * slow rider back and forth. */
/* The city's storm drain (levels/city.lvl): from the drain yard, a push
 * down the funnel into the tunnel, round its eased bends (never up and
 * over the top), through the chamber and the full pipe, out of the bell-mouth into the valley's head,
 * whatever the push, no bails; inside a tunnel there's no ground and the
 * tunnel has its own visibility row, which hides most of the city, and
 * the plaza's rows hide the tunnels. */
static void test_storm_drain(void) {
  static const int k_push[] = {TICK_HZ, 2 * TICK_HZ, 3 * TICK_HZ};
  for (int k = 0; k < 3; k++) {
    game_init(0);
    CHECK(game_start_level("city:drain"));
    const skater_t *sk = game_skater();
    bool under = false, chamber = false, out = false;
    float min_y = 0.0f, min_up = 1.0f;
    for (int t = 0; t < 40 * TICK_HZ && !sk->bails && !out; t++) {
      game_update(t >= 2 && t < k_push[k] ? BTN_OK : 0);
      if (sk->pos.y < min_y) min_y = sk->pos.y;
      const bool u = park_underground(sk->pos);
      under |= u;
      chamber |= u && sk->pos.x > 42.0f && sk->pos.x < 58.0f;
      /* in a bend: never far up the wall (the bends are eased) */
      const bool full = sk->pos.x > 86.0f && sk->pos.z > 93.3f && sk->pos.z < 115.3f;
      if (u && (sk->pos.x < 19.0f || sk->pos.x > 64.0f) && !full && sk->up.y < min_up)
        min_up = sk->up.y;
      out = sk->pos.x < 56.0f && sk->pos.z > 123.0f && sk->pos.z < 147.0f;
    }
    printf("%sstorm drain, %.1f s push: %s the chamber, %s, lowest %.2f, "
           "steepest in a bend %.2f, bails %u", k ? ", " : "",
           k_push[k] / (float)TICK_HZ, chamber ? "through" : "not through",
           out ? "out" : "not out", min_y, min_up, sk->bails);
    /* out through the bell-mouth onto the pit's floor (-20.38), never
     * below it */
    CHECK(under && chamber && out && sk->bails == 0);
    CHECK(min_y > -20.5f && min_up > -0.2f);
  }
  printf("\n");
  const level_t *lv = &k_level_city;
  park_set_level(lv);
  /* in the steep straight (x 30): open, no ground; solid above */
  float y = 0.0f;
  for (float t = -12.0f; t < -2.0f; t += 0.05f)
    if (!park_solid(v3(30.0f, t, 73.73f), 0.0f) && y == 0.0f) y = t + 1.5f;
  const vec3_t in = v3(30.0f, y, 73.73f);
  CHECK(y < -5.0f && park_underground(in) && !park_solid(in, 0.3f));
  CHECK(park_solid(v3(30.0f, -1.0f, 73.73f), 0.0f));
  CHECK(!park_underground(v3(30.0f, 0.5f, 73.73f)));
  CHECK(lv->pvs_under != NULL);
  if (!lv->pvs_under) return;
  const int cells = lv->pvs_w * lv->pvs_h;
#define CELL(x, z) ((int)(((z) - lv->z0) / lv->pvs_cell) * lv->pvs_w + \
                    (int)(((x) - lv->x0) / lv->pvs_cell))
#define BIT(row, c) ((row)[(c) >> 3] >> ((c) & 7) & 1)
  const int cell = CELL(in.x, in.z);
  CHECK(lv->pvs_under[cell] != 255);
  const uint8_t *row = lv->pvs + (2 * cells + lv->pvs_under[cell]) * lv->pvs_stride;
  const uint8_t *plaza = lv->pvs + CELL(-20.0f, -20.0f) * lv->pvs_stride;
  const uint8_t *above = lv->pvs + cell * lv->pvs_stride;
  int seen = 0, seen_above = 0, tunnels = 0, tunnels_seen = 0;
  for (int c = 0; c < lv->n_chunks; c++) {
    const lvl_chunk_t *ch = &lv->chunks[c];
    seen += BIT(row, c);
    seen_above += BIT(above, c);
    /* (past the first bend: down the funnel, its start shows) */
    /* (tunnel pieces: small spheres; the valley's head hill is in the box too) */
    if (ch->cy < -3.0f && ch->cx > 20.0f && ch->cx < 96.0f && ch->cz > 60.0f &&
        ch->cz < 125.0f && ch->radius < 12.0f) {
      tunnels++;
      tunnels_seen += BIT(plaza, c);
    }
  }
#undef BIT
  printf("in the tunnel: %d of %d chunks visible (%d from the ground above "
         "it); the plaza sees %d of %d tunnel chunks\n", seen, lv->n_chunks,
         seen_above, tunnels_seen, tunnels);
  CHECK(seen > 0 && seen < lv->n_chunks / 4);
  CHECK(tunnels > 4 && tunnels_seen == 0);
  /* Anywhere in the tunnel, the chunks round the eye (their spheres
   * holding it) are in its row: the bell-mouth went missing once (the
   * converter took its walls for another stretch's, where the tunnel
   * passes near itself in plan). */
  int probes = 0, own_missing = 0;
  for (float x = -4.0f; x <= 100.0f; x += 2.0f)
    for (float z = 46.0f; z <= 140.0f; z += 2.0f)
      for (float y = -24.0f; y < -1.0f; y += 1.5f) {
        const vec3_t e = v3(x, y, z);
        if (!park_underground(e) || park_solid(e, 0.0f)) continue;
        const int ec = CELL(x, z);
        if (lv->pvs_under[ec] == 255) continue;
        const uint8_t *r = lv->pvs + (2 * cells + lv->pvs_under[ec]) * lv->pvs_stride;
        probes++;
        for (int c = 0; c < lv->n_chunks; c++) {
          const lvl_chunk_t *ch = &lv->chunks[c];
          const float dx = x - ch->cx, dy = y - ch->cy, dz = z - ch->cz;
          if (ch->radius < 12.0f && dx * dx + dy * dy + dz * dz < ch->radius * ch->radius &&
              !(r[c >> 3] >> (c & 7) & 1)) {
            own_missing++;
            if (own_missing <= 3)
              printf("in the tunnel at %.0f %.0f %.0f: chunk %d round it culled\n", x, y, z, c);
          }
        }
      }
  CHECK(probes > 200 && own_missing == 0);
#undef CELL
}

static void test_lab_loops(void) {
  static const struct {
    const char *spawn;
    float x, top; /* the loop's middle (x) and top (y) */
    float out_x; /* past this, along the exit lane: made */
    bool made;
  } k_runs[] = {{"lab:loopsmall", -6.0f, 4.0f, 0.0f, true},
                {"lab:loopslow", -6.0f, 6.0f, 0.0f, false},
                {"lab:loopbig", 2.0f, 9.0f, 10.0f, true},
                {"lab:loop", 0.0f, 6.0f, 6.0f, true}};
  for (int k = 0; k < 4; k++) {
    game_init(0);
    CHECK(game_start_level(k_runs[k].spawn));
    const skater_t *sk = game_skater();
    const float z0 = sk->pos.z;
    float top = 0.0f, foot_v = 0.0f, max_x = -100.0f;
    uint32_t bails = 0;
    for (int t = 0; t < 10 * TICK_HZ; t++) {
      game_update(t < TICK_HZ / 2 ? BTN_OK : 0);
      if (sk->pos.x > -12.0f && sk->pos.x < -8.0f && sk->pos.y < 0.01f)
        foot_v = skater_speed(sk);
      if (fabsf(sk->pos.x - k_runs[k].x) < 0.6f * k_runs[k].top &&
          sk->pos.y > top)
        top = sk->pos.y;
      if (sk->pos.z > z0 + 1.5f && sk->pos.y < 0.5f && sk->pos.x > max_x)
        max_x = sk->pos.x;
      bails = sk->bails;
      if (bails) break;
    }
    const bool made = bails == 0 && top > k_runs[k].top - 0.2f &&
                      max_x > k_runs[k].out_x;
    printf("%s: %.1f m/s on the flat, up to %.2f m (top %.1f), out to x "
           "%.1f, bails %u: %s\n", k_runs[k].spawn, foot_v, top,
           k_runs[k].top, max_x, bails, made ? "made" : "not made");
    CHECK(made == k_runs[k].made);
    if (!k_runs[k].made) CHECK(bails == 1 && top > k_runs[k].top * 0.6f);
  }
  /* The full pipe from its roll-in (as tests/replays/pipe.txt): carving
   * round it costs speed (friction, the load's rolling resistance: no
   * auto-pump hold); the entry speed and a second, two and three in, each
   * as the speed it would be at the floor. */
  {
    game_init(0);
    CHECK(game_start_level("lab:pipe"));
    const skater_t *sk = game_skater();
    float v_in = 0.0f, v_at[3] = {0};
    int t_in = -1;
    for (int t = 0; t < 8 * TICK_HZ; t++) {
      buttons_t b = t < TICK_HZ / 2 ? BTN_OK : 0;
      if (t_in >= 0 && t - t_in < 3 * TICK_HZ / 4) b |= BTN_RIGHT;
      game_update(b);
      /* the speed it would have at the floor (energy, not height) */
      const float sp = skater_speed(sk),
                  vf = sqrtf(sp * sp + 2.0f * GRAVITY * sk->pos.y);
      if (t_in < 0 && sk->pos.x > -14.0f) t_in = t, v_in = vf;
      for (int k = 0; k < 3; k++)
        if (t_in >= 0 && t - t_in == (k + 1) * TICK_HZ) v_at[k] = vf;
    }
    printf("full pipe: in at %.1f m/s, then (as if at the floor) %.1f %.1f "
           "%.1f m/s at 1 2 3 s, "
           "bails %u\n", v_in, v_at[0], v_at[1], v_at[2], sk->bails);
    CHECK(v_in > 12.0f && v_at[2] < v_in - 2.0f);
  }
  /* The mini ramp: pushed across from the middle, up one side and the
   * other, at least 1 m up each, no bail. */
  game_init(0);
  CHECK(game_start_level("lab:mini"));
  const skater_t *sk = game_skater();
  float lo = 0.0f, hi = 0.0f;
  for (int t = 0; t < 6 * TICK_HZ; t++) {
    game_update(0);
    if (t == 0) { /* face +z, rolling at 6 m/s */
      game_debug_place(sk->pos.x, 0.0f, sk->pos.z, M_PI_F);
      ((skater_t *)sk)->vel = v3(0.0f, 0.0f, 6.0f);
    }
    if (sk->pos.z < 46.0f && sk->pos.y > lo) lo = sk->pos.y;
    if (sk->pos.z > 46.0f && sk->pos.y > hi) hi = sk->pos.y;
  }
  printf("mini ramp: up to %.2f m (north) %.2f m (south), bails %u\n", lo,
         hi, sk->bails);
  CHECK(lo > 1.0f && hi > 1.0f && sk->bails == 0);
}

/* Pushing builds speed up to the cap, friction slows a coasting board, and
 * braking stops it. Open ground, heading +z. */
static void test_skater_push_coast_brake(void) {
  sim_t m;
  sim_reset(&m, 12.0f, -26.0f, M_PI_F);
  sim_run(&m, 4.0f, inp(true, false, false, false));
  float v_push = skater_speed(&m.sk);
  CHECK(v_push > PUSH_MAX_SPEED - 0.5f && v_push <= PUSH_MAX_SPEED + 0.01f);
  CHECK(m.sk.grounded && m.sk.surface == SURF_GROUND);
  CHECK(m.sk.vel.z > 0.0f);
  sim_run(&m, 2.0f, inp(false, false, false, false));
  float v_coast = skater_speed(&m.sk);
  CHECK(v_coast < v_push - 0.3f && v_coast > v_push - 1.5f);
  sim_run(&m, 2.0f, inp(false, false, false, true));
  CHECK(skater_speed(&m.sk) == 0.0f);
  /* DOWN swings the board across the motion while it brakes (most of
   * the way: the swing slows as the speed goes). */
  printf("brake: board ends %.0f deg across the motion\n",
         acosf(fabsf(m.sk.fwd.z)) * 57.3f);
  CHECK(fabsf(m.sk.fwd.z) < 0.5f);
  CHECK(m.sk.wall_hits == 0);
  CHECK(m.cam_bad == 0 && m.below_ground == 0);
}

/* Hold LEFT at ~3 m/s on flat ground: the board turns a full circle and
 * comes back close to where the carve started, keeping most of its speed. */
static void test_skater_carve_circle(void) {
  sim_t m;
  sim_reset(&m, 14.0f, 14.0f, 0.0f);
  sim_run(&m, 1.0f, inp(true, false, false, false));
  sim_run(&m, 0.3f, inp(false, false, false, false));
  vec3_t start = m.sk.pos;
  float v0 = skater_speed(&m.sk), turned = 0.0f, prev = heading(&m.sk);
  float far = 0.0f;
  int ticks = 0;
  while (turned < 2.0f * M_PI_F && ticks < 10 * TICK_HZ) {
    sim_run(&m, TICK_DT, inp(false, true, false, false));
    float h = heading(&m.sk);
    turned += m_wrap_pi(h - prev);
    prev = h;
    float d = v3_length(v3_sub(m.sk.pos, start));
    if (d > far) far = d;
    ticks++;
  }
  printf("carve: %.1f m/s, full circle in %.2f s, %.2f m across, ends "
         "%.2f m from the start at %.1f m/s\n",
         v0, (float)ticks / TICK_HZ, far,
         v3_length(v3_sub(m.sk.pos, start)), skater_speed(&m.sk));
  CHECK(v0 > 3.0f && v0 < 5.0f);
  CHECK(turned >= 2.0f * M_PI_F);
  CHECK(ticks < 4 * TICK_HZ);
  CHECK(far > 1.5f && far < 4.5f);                         /* a real circle */
  CHECK(v3_length(v3_sub(m.sk.pos, start)) < 0.9f);        /* ... closed */
  /* Friction plus the grip scrubbing off the slip as the board turns. */
  CHECK(skater_speed(&m.sk) > 0.65f * v0);
  CHECK(m.sk.grounded && m.sk.wall_hits == 0);
  CHECK(m.cam_bad == 0 && m.below_ground == 0);
}

/* Push straight at the quarter pipe: ride up the transition, leave the
 * coping going up, come back down into the transition (a clean landing that
 * keeps the speed) and roll back out across the flat. */
static void test_skater_ramp_air(void) {
  sim_t m;
  sim_reset(&m, 0.0f, 10.0f, 0.0f);
  sim_run(&m, 3.0f, inp(true, false, false, false));
  bool rode_ramp = false, took_off = false;
  for (int i = 0; i < 3 * TICK_HZ && !took_off; i++) {
    sim_run(&m, TICK_DT, inp(false, false, false, false));
    rode_ramp |= m.sk.grounded && m.sk.surface == SURF_RAMP;
    took_off = !m.sk.grounded;
  }
  CHECK(rode_ramp && took_off);
  CHECK(m.sk.surface == SURF_RAMP); /* left from the ramp ... */
  CHECK(m.sk.pos.y > PARK_QP_R - 0.1f); /* ... at the coping */
  CHECK(m.sk.vel.y > 2.0f);
  for (int i = 0; i < 3 * TICK_HZ && !m.sk.grounded; i++)
    sim_run(&m, TICK_DT, inp(false, false, false, false));
  printf("ramp: took off at %.1f m/s, %.2f m above the coping; landed at "
         "%.1f m/s, kept %.1f m/s\n",
         m.sk.takeoff_speed, m.max_air_y - PARK_QP_R, m.sk.land_speed_in,
         m.sk.land_speed_out);
  CHECK(m.max_air_y > PARK_QP_R + 0.4f);
  CHECK(m.sk.grounded && m.sk.surface == SURF_RAMP);
  CHECK(m.sk.landings == 1 && m.sk.bails == 0);
  /* a re-entry with no trick: the auto-pump takes a little off */
  CHECK(m.sk.pumps == 1 && m.sk.pump_gain < 0.0f);
  CHECK(m.sk.land_speed_out > 0.9f * m.sk.land_speed_in);
  CHECK(m.sk.land_speed_out < (1.0f - PUMP_PLAIN_LOSS) * m.sk.land_speed_in);
  sim_run(&m, 1.5f, inp(false, false, false, false));
  CHECK(m.sk.grounded && m.sk.surface == SURF_GROUND);
  CHECK(m.sk.vel.z > 5.0f); /* rolling back out, fakie */
  CHECK(v3_dot(m.sk.vel, m.sk.fwd) < 0.0f);
  CHECK(m.cam_bad == 0 && m.below_ground == 0);
}

/* Riding into the side of the ledge and of the quarter pipe: blocked. */
static void test_skater_walls(void) {
  sim_t m;
  /* Ledge spans x -5.1 .. -3.9; ride at it along +x. */
  sim_reset(&m, -12.0f, 1.0f, -0.5f * M_PI_F);
  int inside = 0;
  for (int i = 0; i < 4 * TICK_HZ; i++) {
    sim_run(&m, TICK_DT, inp(true, false, false, false));
    inside += m.sk.pos.x > PARK_LEDGE_X - 0.6f - BOARD_RADIUS + 0.01f;
  }
  CHECK(inside == 0 && m.sk.wall_hits > 0);
  CHECK(m.sk.grounded && m.sk.surface == SURF_GROUND);
  /* Quarter pipe side wall at x = 3, beside the transition at z = -7.5. */
  sim_reset(&m, 12.0f, -7.5f, 0.5f * M_PI_F);
  inside = 0;
  for (int i = 0; i < 4 * TICK_HZ; i++) {
    sim_run(&m, TICK_DT, inp(true, false, false, false));
    inside += m.sk.pos.x < PARK_QP_HALF_W + BOARD_RADIUS - 0.01f;
  }
  CHECK(inside == 0 && m.sk.wall_hits > 0);
  CHECK(m.cam_bad == 0 && m.below_ground == 0);
}

/* Plays a replay file through the game (no rendering) and records the
 * skater after each frame. Returns the frame count, 0 on failure. */
#define MAX_REPLAY_FRAMES 500
static skater_t s_replay_sk[MAX_REPLAY_FRAMES];

static uint32_t run_replay(const char *path) {
  replay_t r;
  char err[256];
  if (!replay_load(path, &r, err, sizeof err)) {
    fprintf(stderr, "%s: %s\n", path, err);
    return 0;
  }
  title_init(r.seed);
  if (r.start[0]) game_start_level(r.start);
  uint32_t n = r.total_frames < MAX_REPLAY_FRAMES ? r.total_frames
                                                 : MAX_REPLAY_FRAMES;
  for (uint32_t f = 0; f < n; f++) {
    buttons_t held = replay_buttons_at(&r, f);
    for (int t = 0; t < TICKS_PER_FRAME; t++) game_update(held);
    s_replay_sk[f] = *game_skater();
  }
  replay_free(&r);
  return n;
}

static vec3_t unit(vec3_t v) { return v3_normalize(v); }

/* tests/replays/slide90.txt: DOWN alone at ~6 m/s swings the board across
 * the motion and brakes hard, much harder than coasting or the 180. */
static void test_replay_slide90(void) {
  uint32_t n = run_replay("tests/replays/slide90.txt");
  CHECK(n == 108);
  if (n != 108) return;
  const skater_t *before = &s_replay_sk[65]; /* DOWN from frame 66 */
  float v0 = skater_speed(before);
  uint32_t stop = 0, square = 0;
  float max_cross = 0.0f;
  for (uint32_t f = 66; f < n && !stop; f++) {
    const skater_t *k = &s_replay_sk[f];
    if (skater_speed(k) == 0.0f) stop = f;
    if (skater_speed(k) > 0.5f) {
      float c = fabsf(v3_dot(k->fwd, unit(k->vel)));
      if (!square && c < 0.2f) square = f;
      if (square && c > max_cross) max_cross = c;
    }
  }
  float secs = (float)(stop - 65) / RENDER_HZ;
  printf("slide90: %.2f m/s to a stop in %.2f s (%.1f m/s^2), square "
         "across after %.2f s\n",
         v0, secs, v0 / secs, (float)(square - 65) / RENDER_HZ);
  CHECK(stop > 0 && square > 0);
  CHECK(v0 / secs > 5.0f);   /* hard braking ... */
  CHECK(square - 65 <= 20);  /* ... the board across within 0.67 s ... */
  CHECK(max_cross < 0.2f);   /* ... and held there */
  CHECK(!s_replay_sk[n - 1].fakie);
}

/* The powerslide pivot isn't free: it slows as the board gets across the
 * motion, and needs speed (at a standstill, no faster than a carve). */
static void test_slide_pivot_resists(void) {
  sim_t m;
  sim_reset(&m, 12.0f, 20.0f, 0.0f);
  m.sk.vel = v3(0.0f, 0.0f, -6.0f);
  float h0 = heading(&m.sk);
  sim_run(&m, 3.0f / TICK_HZ, inp(false, true, false, true));
  float in_line = m_wrap_pi(heading(&m.sk) - h0) * TICK_HZ / 3.0f;
  /* Square across the motion. */
  sim_reset(&m, 12.0f, 20.0f, 0.0f);
  m.sk.vel = v3(6.0f, 0.0f, 0.0f);
  h0 = heading(&m.sk);
  sim_run(&m, 3.0f / TICK_HZ, inp(false, true, false, true));
  float across = m_wrap_pi(heading(&m.sk) - h0) * TICK_HZ / 3.0f;
  /* Standing still. */
  sim_reset(&m, 12.0f, 20.0f, 0.0f);
  h0 = heading(&m.sk);
  sim_run(&m, 3.0f / TICK_HZ, inp(false, true, false, true));
  float still = m_wrap_pi(heading(&m.sk) - h0) * TICK_HZ / 3.0f;
  printf("slide pivot: %.2f rad/s in line, %.2f across, %.2f standing\n",
         in_line, across, still);
  CHECK(near_eq(in_line, SLIDE_PIVOT_RATE, 0.25f));
  CHECK(across < 0.75f * in_line);
  CHECK(near_eq(still, CARVE_RATE, 0.05f));
  /* Held DOWN + LEFT at speed: the board stops square across the motion,
   * never spins round into fakie. */
  sim_reset(&m, 12.0f, 20.0f, 0.0f);
  m.sk.vel = v3(0.0f, 0.0f, -6.0f);
  float worst = 1.0f;
  for (int i = 0; i < 2 * TICK_HZ && skater_speed(&m.sk) > 0.5f; i++) {
    sim_run(&m, TICK_DT, inp(false, true, false, true));
    float along = v3_dot(m.sk.fwd, unit(m.sk.vel));
    if (along < worst) worst = along;
  }
  CHECK(worst > -1e-3f && !m.sk.fakie);
}

/* In the air, turning the board must not change the velocity at all. */
static void test_air_spin_keeps_velocity(void) {
  skater_t a, b;
  skater_reset(&a, 10.0f, 10.0f, 0.3f);
  a.grounded = false;
  a.pos.y = 4.0f;
  a.vel = v3(1.3f, 2.0f, -3.7f);
  a.slide_dir = 1.0f;
  b = a;
  for (int i = 0; i < 30; i++) {
    skater_step(&a, inp(false, false, false, false));
    skater_step(&b, inp(false, i < 20, i >= 20, true));
    CHECK(!a.grounded && !b.grounded);
    CHECK(memcmp(&a.vel, &b.vel, sizeof a.vel) == 0);
    CHECK(memcmp(&a.pos, &b.pos, sizeof a.pos) == 0);
  }
  CHECK(v3_dot(a.fwd, b.fwd) < 0.9f); /* the board did turn */
}

/* Random inputs: the camera never enters geometry and the board never
 * sinks below the ground. 40 runs of 6 s, each starting somewhere in front
 * of the quarter pipe, roughly facing it, so they hit the transition, its
 * sides, the air and the ledge. Deterministic (fixed LCG seed). */
static uint32_t s_lcg = 12345u;
static uint32_t lcg(void) { return (s_lcg = s_lcg * 1664525u + 1013904223u) >> 8; }
static float lcg_unit(void) { return (float)(lcg() & 0xFFFF) / 65535.0f; }

static void test_skater_fuzz(void) {
  sim_t m;
  uint32_t landings = 0, bails = 0, walls = 0, ramp_ticks = 0;
  int cam_bad = 0, below = 0;
  for (int run = 0; run < 40; run++) {
    sim_reset(&m, -3.0f + 6.0f * lcg_unit(), 1.0f + 10.0f * lcg_unit(),
              -0.7f + 1.4f * lcg_unit());
    for (int i = 0; i < 24; i++) {
      uint32_t b = lcg();
      /* Push hard for 3 s to get up to speed, then mostly pushing, with
       * steering and braking now and then. */
      bool run_up = i < 12;
      skater_input_t in = inp(run_up || (b & 3u) != 0,
                              !run_up && (b & 12u) == 4u,
                              !run_up && (b & 12u) == 8u,
                              !run_up && (b & 112u) == 112u);
      for (int t = 0; t < TICK_HZ / 4; t++) {
        sim_run(&m, TICK_DT, in);
        ramp_ticks += m.sk.grounded && m.sk.surface == SURF_RAMP;
      }
      CHECK(v3_length(m.sk.vel) < 15.0f);
    }
    landings += m.sk.landings;
    bails += m.sk.bails;
    walls += m.sk.wall_hits;
    cam_bad += m.cam_bad;
    below += m.below_ground;
  }
  printf("fuzz: %u landings (%u bails), %u wall-hit ticks, %u ticks on the "
         "ramp\n",
         (unsigned)landings, (unsigned)bails, (unsigned)walls,
         (unsigned)ramp_ticks);
  CHECK(landings > 10 && ramp_ticks > 500);
  CHECK(cam_bad == 0 && below == 0);
}

/* The colliders in park.c must match the meshes where game.c draws them. */
static void test_park_matches_meshes(void) {
  const color_t ramp_face = RGB565(96, 136, 176);
  int on_arc = 0, bad = 0;
  const mesh_t *qp = &mesh_quarter_pipe;
  for (int t = 0; t < qp->n_tris; t++) {
    if (qp->tris[t].color != ramp_face) continue;
    for (int k = 0; k < 3; k++) {
      vec3_t v = qp->verts[qp->tris[t].v[k]];
      v.z += PARK_QP_Z;
      park_hit_t h;
      /* Arc vertices lie on the collider's circle (dist 0). */
      if (!park_surface(SURF_RAMP, v3(v.x * 0.999f, v.y, v.z), &h) ||
          fabsf(h.dist) > 1e-4f)
        bad++;
      on_arc++;
    }
  }
  CHECK(on_arc > 0 && bad == 0);
  float top = 0.0f;
  for (int i = 0; i < qp->n_verts; i++)
    if (qp->verts[i].y > top) top = qp->verts[i].y;
  CHECK(top == PARK_QP_R);
  struct {
    const mesh_t *mesh;
    int id;
    float x, z;
  } boxes[] = {{&mesh_ledge, SURF_LEDGE, PARK_LEDGE_X, PARK_LEDGE_Z},
               {&mesh_rail, SURF_RAIL, PARK_RAIL_X, PARK_RAIL_Z}};
  for (int b = 0; b < 2; b++) {
    const mesh_t *me = boxes[b].mesh;
    float ytop = 0.0f;
    bad = 0;
    for (int i = 0; i < me->n_verts; i++) {
      vec3_t v = me->verts[i];
      if (v.y > ytop) ytop = v.y;
      park_hit_t h;
      /* Every vertex is within the collider's footprint ... */
      if (!park_surface(boxes[b].id, v3(v.x + boxes[b].x, v.y,
                                        v.z + boxes[b].z), &h))
        bad++;
    }
    park_hit_t h;
    CHECK(bad == 0);
    /* ... and the top is the collider's top. */
    CHECK(park_surface(boxes[b].id, v3(boxes[b].x, ytop, boxes[b].z), &h) &&
          h.dist == 0.0f);
  }
  /* The skater's board rests on its contact point. */
  float lowest = 1.0f;
  for (int i = 0; i < mesh_board.n_verts; i++)
    if (mesh_board.verts[i].y < lowest) lowest = mesh_board.verts[i].y;
  CHECK(lowest == 0.0f);
}

/* ---- flick tricks ---- */

/* Feeds `frames` rendered frames of held buttons (TICKS_PER_FRAME ticks
 * each) into the recogniser; returns how many ticks completed from -> to,
 * and the last flick time in *flick_s. */
static int flick_frames(flick_t *f, buttons_t held, int frames, int from,
                        int to, float *flick_s) {
  int hits = 0;
  for (int i = 0; i < frames * TICKS_PER_FRAME; i++) {
    flick_push(f, held);
    hits += flick_gesture(f, from, to, flick_s);
  }
  return hits;
}

static void test_flick_recogniser(void) {
  flick_t f;
  float fs = -1.0f;
  /* 2 for 3 frames, straight onto 8: one match, the quickest flick. */
  flick_reset(&f);
  CHECK(flick_frames(&f, BTN_NUM(2), 3, 2, 8, &fs) == 0);
  CHECK(flick_frames(&f, BTN_NUM(8), 3, 2, 8, &fs) == 1);
  CHECK(fs == TICK_DT);
  CHECK(flick_pop_speed(fs) == POP_SPEED_MAX);
  /* Through neutral (no key) for 2 frames, and through 5: still a match,
   * slower, so a lower pop. */
  flick_reset(&f);
  flick_frames(&f, BTN_NUM(2), 2, 2, 8, &fs);
  flick_frames(&f, 0, 1, 2, 8, &fs);
  flick_frames(&f, BTN_NUM(5), 1, 2, 8, &fs);
  CHECK(flick_frames(&f, BTN_NUM(8), 1, 2, 8, &fs) == 1);
  CHECK(fs == 5.0f * TICK_DT);
  CHECK(flick_pop_speed(fs) < POP_SPEED_MAX &&
        flick_pop_speed(fs) > POP_SPEED_MIN);
  /* Too slow: 0.3 s of neutral between 2 and 8 is nothing. */
  flick_reset(&f);
  flick_frames(&f, BTN_NUM(2), 3, 2, 8, &fs);
  flick_frames(&f, 0, 9, 2, 8, &fs);
  CHECK(flick_frames(&f, BTN_NUM(8), 3, 2, 8, &fs) == 0);
  /* Just inside the window (5 neutral frames = 11 ticks), just outside (6). */
  flick_reset(&f);
  flick_frames(&f, BTN_NUM(2), 1, 2, 8, &fs);
  flick_frames(&f, 0, 5, 2, 8, &fs);
  CHECK(flick_frames(&f, BTN_NUM(8), 1, 2, 8, &fs) == 1);
  CHECK(fs <= FLICK_WINDOW && flick_pop_speed(fs) > POP_SPEED_MIN - 1e-4f);
  flick_reset(&f);
  flick_frames(&f, BTN_NUM(2), 1, 2, 8, &fs);
  flick_frames(&f, 0, 6, 2, 8, &fs);
  CHECK(flick_frames(&f, BTN_NUM(8), 1, 2, 8, &fs) == 0);
  /* Another key on the way spoils it: 2, 4, 7 isn't 2->7. */
  flick_reset(&f);
  flick_frames(&f, BTN_NUM(2), 2, 2, 7, &fs);
  flick_frames(&f, BTN_NUM(4), 1, 2, 7, &fs);
  CHECK(flick_frames(&f, BTN_NUM(7), 2, 2, 7, &fs) == 0);
  /* Rolling: 8 pressed while 2 is still held reads as arriving at 8, and
   * an arrow held throughout changes nothing. */
  flick_reset(&f);
  flick_frames(&f, BTN_LEFT | BTN_NUM(2), 2, 2, 8, &fs);
  CHECK(flick_frames(&f, BTN_LEFT | BTN_NUM(2) | BTN_NUM(8), 1, 2, 8, &fs) ==
        1);
  CHECK(f.stick == 8);
  CHECK(flick_frames(&f, BTN_LEFT | BTN_NUM(8), 2, 2, 8, &fs) == 0);
  /* Wrong order is the other gesture. */
  flick_reset(&f);
  flick_frames(&f, BTN_NUM(8), 2, 2, 8, &fs);
  CHECK(flick_frames(&f, BTN_NUM(2), 2, 2, 8, &fs) == 0);
  CHECK(flick_mirror(2) == 8 && flick_mirror(7) == 3 && flick_mirror(4) == 6 &&
        flick_mirror(0) == 0);
}

/* Skater + tricks, ticked the way game_update() does it. */
typedef struct {
  skater_t sk;
  tricks_t tr;
  float max_y;
} trick_sim_t;

static void trick_sim_reset(trick_sim_t *m, float speed, bool fakie) {
  memset(m, 0, sizeof *m);
  /* Open ground, nose toward -z; rolling forward, or backward if fakie. */
  skater_reset(&m->sk, 12.0f, 20.0f, 0.0f);
  m->sk.vel = v3(0.0f, 0.0f, fakie ? speed : -speed);
  m->sk.fakie = fakie;
  tricks_reset(&m->tr, &m->sk);
}

static void trick_sim_frames(trick_sim_t *m, buttons_t held, int frames) {
  for (int i = 0; i < frames * TICKS_PER_FRAME; i++) {
    skater_input_t in = {0};
    in.left = (held & BTN_LEFT) != 0;
    in.right = (held & BTN_RIGHT) != 0;
    tricks_input(&m->tr, &m->sk, held, &in);
    skater_step(&m->sk, in);
    tricks_after_step(&m->tr, &m->sk);
    if (m->sk.pos.y > m->max_y) m->max_y = m->sk.pos.y;
  }
}

/* Plays from -> to (2 frames each), then rolls on until landed (up to
 * 2 s); returns the first trick of the air, or -1 if nothing popped. */
static int trick_sim_flick(trick_sim_t *m, int from, int to, int gap) {
  trick_sim_frames(m, BTN_NUM(from), 2);
  trick_sim_frames(m, 0, gap);
  trick_sim_frames(m, BTN_NUM(to), 2);
  int first = m->tr.combo_n ? m->tr.combo[0] : -1;
  for (int i = 0; i < 60 && !m->sk.grounded; i++) trick_sim_frames(m, 0, 1);
  return first;
}

static void test_tricks_gestures(void) {
  static const struct {
    int from, to, trick;
  } k[] = {{2, 8, TRICK_OLLIE},    {8, 2, TRICK_NOLLIE},
           {2, 7, TRICK_KICKFLIP}, {2, 9, TRICK_HEELFLIP},
           {2, 1, TRICK_POP_SHOVE}, {2, 3, TRICK_FS_SHOVE},
           {8, 1, TRICK_NOLLIE_KICKFLIP}, {8, 3, TRICK_NOLLIE_HEELFLIP}};
  trick_sim_t m;
  for (int fakie = 0; fakie < 2; fakie++) {
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
      /* Regular: as listed. Fakie: the stick turned 180 degrees. */
      int from = fakie ? flick_mirror(k[i].from) : k[i].from;
      int to = fakie ? flick_mirror(k[i].to) : k[i].to;
      trick_sim_reset(&m, 4.0f, fakie);
      int got = trick_sim_flick(&m, from, to, 0);
      CHECK(got == k[i].trick);
      CHECK(m.sk.pops == 1 && m.sk.landings == 1);
      CHECK(m.sk.land_quality == LAND_CLEAN);
      CHECK(m.tr.fakie == (fakie != 0));
      CHECK(m.tr.total == k_tricks[k[i].trick].score);
      if (got != k[i].trick)
        fprintf(stderr, "  %s %d->%d gave %d\n", fakie ? "fakie" : "regular",
                from, to, got);
    }
  }
  /* Fakie, the unmirrored gestures are other tricks: the stick is turned
   * 180 degrees, so 2->7 reads as 8->3 (nollie heelflip), 8->1 as 2->9
   * (heelflip), and 2->8 as 8->2 (nollie: it pops the nose, now the
   * trailing end). */
  trick_sim_reset(&m, 4.0f, true);
  CHECK(trick_sim_flick(&m, 2, 7, 0) == TRICK_NOLLIE_HEELFLIP);
  trick_sim_reset(&m, 4.0f, true);
  CHECK(trick_sim_flick(&m, 8, 1, 0) == TRICK_HEELFLIP);
  trick_sim_reset(&m, 4.0f, true);
  CHECK(trick_sim_flick(&m, 2, 8, 0) == TRICK_NOLLIE);
  /* 4->6 is no gesture: nothing pops. */
  trick_sim_reset(&m, 4.0f, false);
  CHECK(trick_sim_flick(&m, 4, 6, 0) == -1 && m.sk.pops == 0);
  /* Too slow: nothing pops. */
  trick_sim_reset(&m, 4.0f, false);
  CHECK(trick_sim_flick(&m, 2, 7, 10) == -1 && m.sk.pops == 0 &&
        m.sk.grounded);
  /* Standing still works too. */
  trick_sim_reset(&m, 0.0f, false);
  CHECK(trick_sim_flick(&m, 2, 8, 0) == TRICK_OLLIE && m.sk.landings == 1);
}

/* A quicker flick pops higher. */
static void test_tricks_pop_height(void) {
  trick_sim_t fast, slow;
  trick_sim_reset(&fast, 4.0f, false);
  trick_sim_flick(&fast, 2, 8, 0);
  trick_sim_reset(&slow, 4.0f, false);
  trick_sim_flick(&slow, 2, 8, 4);
  printf("ollie: quickest flick %.2f m high, slow flick %.2f m\n",
         fast.max_y, slow.max_y);
  CHECK(fast.max_y > 0.6f && fast.max_y < 0.7f);
  CHECK(slow.max_y > 0.28f && slow.max_y < fast.max_y - 0.15f);
}

/* Landing before the catch is a bail (combo lost); a slow flick's
 * kickflip is caught just in time (SKETCHY); combos multiply. */
static void test_tricks_catch_and_combo(void) {
  trick_sim_t m;
  /* An indy held all the way down: the board is still in the hand on
   * landing. */
  trick_sim_reset(&m, 4.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 2);
  for (int i = 0; i < 60 && !m.sk.grounded && !skater_bailing(&m.sk); i++)
    trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(6), 1);
  CHECK(skater_bailing(&m.sk) && m.sk.land_quality == LAND_BAD);
  CHECK(m.sk.bails == 1 && m.sk.bail_reason == BAIL_LOOSE);
  CHECK(m.tr.combo_n == 2 && m.tr.combo[1] == TRICK_INDY);
  CHECK(!m.tr.combo_open && m.tr.combos_lost == 1);
  CHECK(m.tr.total == 0 && m.tr.last_award == 0 &&
        m.tr.last_quality == LAND_BAD);

  /* A kickflip off the slowest flick that still counts. */
  trick_sim_reset(&m, 4.0f, false);
  CHECK(trick_sim_flick(&m, 2, 7, 5) == TRICK_KICKFLIP);
  printf("kickflip, slowest flick: caught %.2f s before landing (%s)\n",
         m.sk.land_catch_age,
         m.sk.land_quality == LAND_CLEAN     ? "clean"
         : m.sk.land_quality == LAND_SKETCHY ? "sketchy"
                                             : "bad");
  CHECK(m.sk.land_quality != LAND_CLEAN);

  /* Kickflip, then a grab once it's caught, let go before landing: two
   * tricks, x2. */
  trick_sim_reset(&m, 4.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(7), 1);
  trick_sim_frames(&m, 0, 2);
  CHECK(m.tr.cur == TRICK_KICKFLIP);
  /* 0 + 8 pressed while the board still flips: no grab until it's
   * caught, then a nose grab. */
  int frames = 0;
  while (m.tr.cur >= 0 && frames < 30) {
    trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(8), 1);
    CHECK(!m.tr.grabbing || m.tr.cur < 0);
    frames++;
  }
  trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(8), 5);
  CHECK(m.tr.grabbing && m.tr.combo_n == 2 &&
        m.tr.combo[1] == TRICK_NOSE_GRAB);
  for (int i = 0; i < 60 && !m.sk.grounded; i++) trick_sim_frames(&m, 0, 1);
  CHECK(m.sk.grounded && m.sk.land_quality == LAND_CLEAN);
  float grab = m.tr.combo_score[1];
  float base = (float)k_tricks[TRICK_NOSE_GRAB].score;
  CHECK(grab > base && grab < base + GRAB_SCORE_PER_S);
  CHECK(m.tr.total == (uint32_t)((150.0f + grab) * 2.0f + 0.5f));
  printf("combo: KICKFLIP + NOSE GRAB = %u\n", (unsigned)m.tr.total);

  /* An air with no tricks scores nothing and shows no popup. */
  trick_sim_reset(&m, 4.0f, false);
  m.sk.grounded = false;
  m.sk.pos.y = 0.5f;
  trick_sim_frames(&m, 0, 30);
  CHECK(m.sk.grounded && m.tr.total == 0 && m.tr.popup_t <= 0.0f);
}

/* tests/replays/ollie.txt and kickflip.txt land clean and score. */
static void test_replay_tricks(void) {
  CHECK(run_replay("tests/replays/ollie.txt") == 90);
  CHECK(game_skater()->pops == 1 && game_skater()->landings == 1);
  CHECK(game_skater()->land_quality == LAND_CLEAN);
  CHECK(game_tricks()->total == 50);
  CHECK(run_replay("tests/replays/kickflip.txt") == 75);
  CHECK(game_skater()->pops == 1 && game_skater()->land_quality == LAND_CLEAN);
  CHECK(game_tricks()->combo_n == 1 &&
        game_tricks()->combo[0] == TRICK_KICKFLIP);
  CHECK(game_tricks()->total == 150);
}

/* Grabs: 0 plus a direction in the rider's stance, mirrored in fakie; 0
 * alone does nothing; the score grows while held; flicks are ignored while
 * 0 is held in the air. */
static void test_grabs(void) {
  static const struct {
    int dir, trick;
  } k[] = {{8, TRICK_NOSE_GRAB}, {2, TRICK_TAIL_GRAB}, {6, TRICK_INDY},
           {4, TRICK_MELON},     {9, TRICK_MUTE},      {1, TRICK_STALEFISH}};
  trick_sim_t m;
  for (int fakie = 0; fakie < 2; fakie++) {
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
      int dir = fakie ? flick_mirror(k[i].dir) : k[i].dir;
      int pop_from = fakie ? 8 : 2, pop_to = fakie ? 2 : 8;
      trick_sim_reset(&m, 4.0f, fakie);
      trick_sim_frames(&m, BTN_NUM(pop_from), 2);
      trick_sim_frames(&m, BTN_NUM(pop_to), 1);
      trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(dir), 10);
      CHECK(!m.sk.grounded && m.tr.grabbing && m.tr.grab_id == k[i].trick);
      CHECK(m.tr.combo_n == 2 && m.tr.combo[1] == k[i].trick);
      float early = m.tr.combo_score[1];
      trick_sim_frames(&m, BTN_NUM(0), 2); /* the direction can go */
      CHECK(m.tr.grabbing && m.tr.combo_score[1] > early);
      for (int f = 0; f < 60 && !m.sk.grounded; f++) trick_sim_frames(&m, 0, 1);
      CHECK(m.sk.land_quality == LAND_CLEAN);
      CHECK(m.tr.total > 2u * (50u + k_tricks[k[i].trick].score));
    }
  }
  /* 0 alone: no grab, and the board stays under the feet. */
  trick_sim_reset(&m, 4.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 1);
  trick_sim_frames(&m, 0, 1);
  trick_sim_frames(&m, BTN_NUM(0), 10);
  CHECK(!m.tr.grabbing && m.tr.combo_n == 1);
  /* With 0 held, a kickflip flick in the air is not a kickflip. */
  trick_sim_reset(&m, 4.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 1);
  trick_sim_frames(&m, 0, 9); /* the ollie's pitch is over */
  trick_sim_frames(&m, BTN_NUM(0), 1);
  trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(2), 1);
  trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(7), 1);
  CHECK(m.tr.cur != TRICK_KICKFLIP);
  /* An ollie doesn't hold up a grab (the feet never leave the board). */
  trick_sim_reset(&m, 4.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 1);
  trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(6), 1);
  CHECK(m.tr.grabbing && m.tr.grab_id == TRICK_INDY);
}

/* The rig: in each grab pose the hand holds the board exactly, the bones
 * keep their lengths, and knees bend forward. */
static void test_rig_poses(void) {
  rig_t r;
  rig_out_t o;
  for (int p = 0; p < POSE_COUNT; p++) {
    rig_reset(&r);
    for (int i = 0; i < 30; i++) rig_update(&r, p, false, 0.0f, 0.1f);
    rig_build(&r, &k_rig_body_base, &o);
    if (k_poses[p].grab_hand >= 0)
      CHECK(v3_length(v3_sub(o.hand[k_poses[p].grab_hand], o.grab_pt)) <
            1e-4f);
    for (int i = 0; i < 2; i++) {
      vec3_t hip = v3(o.part[RIG_THIGH0 + i].m[0][3],
                      o.part[RIG_THIGH0 + i].m[1][3],
                      o.part[RIG_THIGH0 + i].m[2][3]);
      vec3_t knee = v3(o.part[RIG_SHIN0 + i].m[0][3],
                       o.part[RIG_SHIN0 + i].m[1][3],
                       o.part[RIG_SHIN0 + i].m[2][3]);
      CHECK(near_eq(v3_length(v3_sub(knee, hip)), RIG_THIGH, 1e-3f));
      CHECK(near_eq(v3_length(v3_sub(o.ankle[i], knee)), RIG_SHIN, 1e-3f));
      CHECK(knee.x >= hip.x - 0.02f && knee.x >= o.ankle[i].x - 0.02f);
    }
  }
  /* Blending is gradual: one tick into a grab, the hand isn't there. */
  rig_reset(&r);
  rig_update(&r, POSE_GRAB_INDY, false, 0.0f, POSE_GRAB_BLEND_TIME);
  rig_build(&r, &k_rig_body_base, &o);
  CHECK(r.cur.attach > 0.0f && r.cur.attach < 0.5f);
}

/* The push: the speed comes at the kick, not at the key press, and the
 * pushing foot is the back one regular, the front one (by the board) in
 * fakie: the cycle is mirrored. */
static void test_push_cycle(void) {
  skater_t sk;
  skater_reset(&sk, 12.0f, 20.0f, 0.0f);
  int ticks = 0, first_move = -1, last_accel = -1;
  float prev = 0.0f;
  for (; ticks < (int)(PUSH_CYCLE * TICK_HZ) + 1; ticks++) {
    skater_step(&sk, inp(ticks == 0, false, false, false));
    float v = skater_speed(&sk);
    if (v > 0.0f && first_move < 0) first_move = ticks;
    if (v > prev + 1e-4f) last_accel = ticks;
    prev = v;
  }
  printf("push: speed from tick %d to %d (%.2f m/s), cycle over at %.2f s\n",
         first_move, last_accel, prev, PUSH_CYCLE);
  CHECK(sk.pushes == 1 && sk.push_t < 0.0f);
  /* Tick k is at push_t = k / TICK_HZ: the kick is the ticks with
   * PUSH_STEP_TIME <= push_t < PUSH_STEP_TIME + PUSH_TIME. */
  int kick_ticks = last_accel - first_move + 1;
  CHECK(first_move >= PUSH_STEP_TIME * TICK_HZ &&
        first_move < PUSH_STEP_TIME * TICK_HZ + 1.0f);
  CHECK(kick_ticks >= PUSH_TIME * TICK_HZ - 1.0f &&
        kick_ticks <= PUSH_TIME * TICK_HZ + 1.0f);
  /* less rolling resistance and drag over the kick */
  CHECK(near_eq(prev, PUSH_ACCEL * TICK_DT * (float)kick_ticks, 0.25f));

  float kick = PUSH_STEP_TIME + 0.5f * PUSH_TIME;
  rig_pose_t reg = rig_push_pose(kick, false), fak = rig_push_pose(kick, true);
  CHECK(reg.foot[1].y < 0.1f && reg.foot[0].y > 0.12f); /* back foot down */
  CHECK(fak.foot[0].y < 0.1f && fak.foot[1].y > 0.12f); /* the other one */
  CHECK(reg.foot[1].z > -0.1f && fak.foot[0].z < 0.1f);
  CHECK(near_eq(reg.foot[1].z, -fak.foot[0].z, 1e-6f));
  CHECK(reg.twist > 0.0f && fak.twist < 0.0f); /* facing the way it rolls */
  /* The cycle starts and ends standing on the board. */
  rig_pose_t a = rig_push_pose(0.0f, false), b = rig_push_pose(PUSH_CYCLE,
                                                               false);
  CHECK(a.foot[1].y > 0.12f && b.foot[1].y > 0.12f);
}

/* Off the quarter pipe: at full push speed, straight or at an angle, the
 * skater gets air; a grab pressed on the way up starts and counts, and the
 * camera swings round to the side (and stays out of the geometry). */
static void test_qp_air_grabs(void) {
  static const float k_deg[] = {-15.0f, 0.0f, 15.0f};
  static const float k_speed[] = {7.5f, 8.0f, PUSH_MAX_SPEED};
  for (int a = 0; a < 3; a++) {
    for (int v = 0; v < 3; v++) {
      skater_t sk;
      tricks_t tr;
      chase_cam_t cam;
      skater_reset(&sk, 0.0f, -2.5f, DEG2RAD(k_deg[a]));
      sk.vel = v3_scale(sk.fwd, k_speed[v]);
      tricks_reset(&tr, &sk);
      cam_reset(&cam, &sk);
      int air = 0, cam_bad = 0;
      bool grabbed = false, counted = false;
      float swing = 0.0f;
      for (int t = 0; t < 5 * TICK_HZ; t++) {
        buttons_t h = !sk.grounded && sk.vel.y > 0.0f
                          ? (buttons_t)(BTN_NUM(0) | BTN_NUM(6))
                          : 0;
        skater_input_t in = {0};
        tricks_input(&tr, &sk, h, &in);
        skater_step(&sk, in);
        tricks_after_step(&tr, &sk);
        cam_update(&cam, &sk);
        cam_bad += park_solid(cam.eye, CAM_MARGIN - 0.01f);
        air += !sk.grounded;
        grabbed |= tr.grabbing;
        counted |= tr.combo_n > 0;
        if (cam.vert > swing) swing = cam.vert;
        if (air && (sk.grounded || skater_bailing(&sk))) break;
      }
      CHECK(air > 30 && grabbed && counted);
      CHECK(swing > 0.8f && cam_bad == 0);
      /* Back into the transition: clean. At top speed and an angle the
       * air carries the skater past the end of the 6 m wide ramp, down
       * onto the flat with the board vertical: a bail. */
      bool side_exit = sk.surface == SURF_GROUND;
      if (side_exit)
        printf("qp air %.0f deg %.1f m/s: past the ramp's end (x %.1f)\n",
               k_deg[a], k_speed[v], sk.pos.x);
      CHECK(side_exit ? skater_bailing(&sk) && sk.bail_reason == BAIL_TILT &&
                            (sk.pos.x > PARK_QP_HALF_W ||
                             sk.pos.x < -PARK_QP_HALF_W)
                      : sk.grounded && sk.land_quality == LAND_CLEAN);
      CHECK(!side_exit || (k_deg[a] != 0.0f && k_speed[v] > 8.0f));
    }
  }
}

/* tests/replays/ollie_indy.txt, kickflip_grab.txt, push3.txt. */
static void test_replay_grabs_and_pushes(void) {
  CHECK(run_replay("tests/replays/ollie_indy.txt") == 90);
  const tricks_t *tr = game_tricks();
  CHECK(tr->combo_n == 2 && tr->combo[0] == TRICK_OLLIE &&
        tr->combo[1] == TRICK_INDY);
  CHECK(game_skater()->land_quality == LAND_CLEAN && tr->total > 2u * 130u);
  printf("ollie_indy: %u points\n", (unsigned)tr->total);
  CHECK(run_replay("tests/replays/kickflip_grab.txt") == 90);
  CHECK(tr->combo_n == 2 && tr->combo[0] == TRICK_KICKFLIP &&
        tr->combo[1] == TRICK_NOSE_GRAB);
  CHECK(game_skater()->land_quality == LAND_CLEAN);
  printf("kickflip_grab: %u points\n", (unsigned)tr->total);
  /* A grab in the air off the quarter pipe (not just off an ollie). */
  CHECK(run_replay("tests/replays/ramp_grab.txt") == 175);
  CHECK(tr->combo_n == 1 && tr->combo[0] == TRICK_INDY);
  CHECK(game_skater()->landings == 1 &&
        game_skater()->land_quality == LAND_CLEAN && tr->total > 80u);
  printf("ramp_grab: %u points\n", (unsigned)tr->total);
  uint32_t n = run_replay("tests/replays/push3.txt");
  CHECK(n == 84);
  CHECK(game_skater()->pushes == 3);
  /* No speed for PUSH_STEP_TIME (0.22 s, 14 ticks) after the press at
   * frame 2: it comes on frame 9. */
  CHECK(skater_speed(&s_replay_sk[8]) == 0.0f);
  CHECK(skater_speed(&s_replay_sk[9]) > 0.0f);
  printf("push3: %.2f m/s after three pushes\n",
         skater_speed(&s_replay_sk[n - 1]));
}

/* Same seed + same inputs must give the same frames. */
/* ------------------------------------------- grinds, manuals, bails ---- */

/* In the air beside the rail (k_park_segs[0]: x 4.5, top 0.7, z -2..4),
 * board bottom at height y, x across, moving at vel, nose turned `yaw`
 * from -z, regular or fakie. */
static void grind_sim_reset(trick_sim_t *m, float x, float y, vec3_t vel,
                            float yaw, bool fakie) {
  memset(m, 0, sizeof *m);
  skater_reset(&m->sk, x, 3.5f, yaw);
  m->sk.pos.y = y;
  m->sk.vel = vel;
  m->sk.grounded = false;
  m->sk.fakie = fakie;
  tricks_reset(&m->tr, &m->sk);
  m->tr.fakie = fakie;
}

/* Ticks with `held` until the board locks onto a segment or 0.5 s pass;
 * returns the grind trick, or -1. */
static int grind_sim_lock(trick_sim_t *m, buttons_t held) {
  for (int i = 0; i < TICK_HZ / 2 && m->sk.grind < 0; i++) {
    skater_input_t in = {0};
    tricks_input(&m->tr, &m->sk, held, &in);
    skater_step(&m->sk, in);
    tricks_after_step(&m->tr, &m->sk);
  }
  return m->sk.grind >= 0 ? m->tr.ride_id : -1;
}

/* The lock-on windows, and the grind picked by the board's angle and the
 * stick (in the rider's stance, mirrored fakie). */
static void test_grind_lock(void) {
  const vec3_t along = {0.0f, 0.0f, -5.0f};
  trick_sim_t m;
  static const struct {
    float yaw;
    bool fakie;
    int key, trick;
  } k[] = {
      {0.0f, false, 0, TRICK_5050},
      {0.0f, false, 2, TRICK_5_0},
      {0.0f, false, 8, TRICK_NOSEGRIND},
      {0.0f, false, 6, TRICK_5050}, /* other keys: the plain one */
      {M_PI_F, true, 0, TRICK_5050},
      {M_PI_F, true, 8, TRICK_5_0}, /* fakie: 8 is the tail */
      {0.5f * M_PI_F, false, 0, TRICK_BOARDSLIDE},
      {-0.5f * M_PI_F, false, 0, TRICK_BOARDSLIDE},
      {0.5f * M_PI_F, false, 2, TRICK_LIPSLIDE},
      {0.3f, false, 0, TRICK_5050},          /* within 45: along */
      {0.3f * M_PI_F, false, 0, TRICK_BOARDSLIDE}, /* past 45: across */
  };
  for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
    grind_sim_reset(&m, 4.1f, 0.66f, along, k[i].yaw, k[i].fakie);
    int got = grind_sim_lock(&m, k[i].key ? BTN_NUM(k[i].key) : 0);
    CHECK(got == k[i].trick);
    if (got != k[i].trick)
      fprintf(stderr, "  grind case %d gave %d\n", (int)i, got);
    /* Squared up on the rail, moving along it at the speed it had. */
    CHECK(near_eq(m.sk.pos.x, PARK_RAIL_X, 1e-4f) &&
          near_eq(m.sk.pos.y, 0.7f, 1e-4f));
    CHECK(near_eq(m.sk.vel.z, -5.0f, 0.05f) && m.sk.vel.x == 0.0f);
    float fz = m.sk.fwd.z < 0.0f ? -m.sk.fwd.z : m.sk.fwd.z;
    CHECK(k_tricks[got < 0 ? 0 : got].perp ? fz < 1e-4f : fz > 0.9999f);
    CHECK(m.tr.combo_open && m.sk.bails == 0);
  }
  /* Outside the windows: nothing locks. */
  static const struct {
    float x, y;
    vec3_t vel;
  } miss[] = {
      {3.85f, 0.66f, {0.0f, 0.0f, -5.0f}},  /* 0.65 m off to the side */
      {4.1f, 0.85f, {0.0f, -0.1f, -5.0f}},  /* 0.15 m above */
      {4.1f, 0.40f, {0.0f, -0.1f, -5.0f}},  /* 0.3 m below */
      {4.1f, 0.62f, {0.0f, 2.0f, -5.0f}},   /* still rising fast */
      {4.1f, 0.66f, {3.5f, 0.0f, -3.5f}},   /* 45 degrees across it */
      {4.1f, 0.66f, {0.0f, 0.0f, -0.6f}},   /* too slow along it */
  };
  for (size_t i = 0; i < sizeof miss / sizeof miss[0]; i++) {
    grind_sim_reset(&m, miss[i].x, miss[i].y, miss[i].vel, 0.0f, false);
    skater_input_t in = {0};
    tricks_input(&m.tr, &m.sk, 0, &in);
    skater_step(&m.sk, in);
    CHECK(m.sk.grind < 0);
  }
  /* A board still flipping locks on and bails. */
  grind_sim_reset(&m, 4.1f, 0.66f, along, 0.0f, false);
  m.tr.cur = TRICK_KICKFLIP;
  m.tr.t = 0.1f;
  grind_sim_lock(&m, 0);
  CHECK(skater_bailing(&m.sk) && m.sk.bail_reason == BAIL_LOOSE);
  /* The coping is for lip tricks later: never locked onto. */
  grind_sim_reset(&m, 0.0f, 0.0f, along, 0.5f * M_PI_F, false);
  m.sk.pos = v3(0.0f, 2.0f, -8.0f + 0.2f);
  m.sk.vel = v3(-4.0f, 0.0f, 0.0f);
  for (int i = 0; i < 10; i++) {
    skater_input_t in = {0};
    skater_step(&m.sk, in);
    CHECK(m.sk.grind < 0);
  }
}

/* On the rail: the speed bleeds slowly, the score grows, it rolls off the
 * end and lands clean; or pops off with an ollie, to the side it came
 * from, and doesn't lock straight back on. */
static void test_grind_ride(void) {
  trick_sim_t m;
  grind_sim_reset(&m, 4.1f, 0.66f, v3(0.0f, 0.0f, -5.0f), 0.0f, false);
  CHECK(grind_sim_lock(&m, 0) == TRICK_5050);
  float v0 = skater_speed(&m.sk);
  trick_sim_frames(&m, 0, 15); /* 0.5 s */
  float bleed = (v0 - skater_speed(&m.sk)) / 0.5f;
  CHECK(m.sk.grind == 0 && bleed > 0.3f && bleed < 1.0f);
  CHECK(near_eq(m.tr.combo_score[0], 100.0f + 150.0f * 0.5f, 2.0f));
  for (int i = 0; i < 90 && m.sk.landings == 0; i++) trick_sim_frames(&m, 0, 1);
  CHECK(m.sk.grind < 0 && m.sk.landings == 1 && m.sk.pos.z < -2.0f);
  CHECK(m.sk.land_quality == LAND_CLEAN && m.sk.bails == 0);
  CHECK(!m.tr.combo_open && m.tr.total > 0 && m.tr.combo_n == 1);
  printf("50-50: %.2f m/s^2 bleed, rolled off the end for %u points\n",
         bleed, (unsigned)m.tr.total);

  /* Pop off with an ollie, halfway. */
  grind_sim_reset(&m, 4.1f, 0.66f, v3(0.0f, 0.0f, -5.0f), 0.0f, false);
  grind_sim_lock(&m, 0);
  trick_sim_frames(&m, 0, 5);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 1);
  CHECK(m.sk.grind < 0 && !m.sk.grounded && m.sk.vel.y > 2.0f);
  CHECK(m.sk.vel.x < -1.0f); /* back out to the side it came from (-x) */
  int locks = (int)m.sk.grinds;
  for (int i = 0; i < 60 && m.sk.landings == 0; i++) trick_sim_frames(&m, 0, 1);
  CHECK((int)m.sk.grinds == locks && m.sk.land_quality == LAND_CLEAN);
  CHECK(m.tr.combo_n == 2 && m.tr.combo[0] == TRICK_5050 &&
        m.tr.combo[1] == TRICK_OLLIE && m.tr.total > 0);
}

/* The balance meter: left alone it fails in 1.2-3 s (a bail, the combo
 * lost); steering against it keeps a manual going far longer; the harder
 * it gets the more it drifts. */
static void test_balance(void) {
  float lo = 99.0f, hi = 0.0f;
  for (uint32_t seed = 1; seed <= 20; seed++) {
    for (int steer = 0; steer < 2; steer++) {
      trick_sim_t m;
      memset(&m, 0, sizeof m);
      m.sk.rng = seed * 2654435761u;
      skater_reset(&m.sk, 0.0f, 25.0f, 0.5f * M_PI_F);
      tricks_reset(&m.tr, &m.sk);
      int t = 0;
      for (; t < 12 * TICK_HZ && !skater_bailing(&m.sk); t++) {
        m.sk.vel = v3_scale(m.sk.fwd, 2.0f); /* keep rolling, on flat */
        buttons_t held = BTN_NUM(2);
        float e = m.sk.bal.x + 0.3f * m.sk.bal.v;
        if (steer && e > 0.15f) held |= BTN_LEFT;
        if (steer && e < -0.15f) held |= BTN_RIGHT;
        skater_input_t in = {0};
        in.left = (held & BTN_LEFT) != 0;
        in.right = (held & BTN_RIGHT) != 0;
        tricks_input(&m.tr, &m.sk, held, &in);
        skater_step(&m.sk, in);
        tricks_after_step(&m.tr, &m.sk);
      }
      float on = (float)t / TICK_HZ - MANUAL_HOLD_TIME;
      if (!steer) {
        CHECK(skater_bailing(&m.sk) && m.sk.bail_reason == BAIL_BALANCE);
        CHECK(m.tr.combos_lost == 1 && m.tr.total == 0);
        if (on < lo) lo = on;
        if (on > hi) hi = on;
      } else {
        CHECK(on > 8.0f);
      }
    }
  }
  printf("balance: left alone, fails after %.2f..%.2f s\n", lo, hi);
  CHECK(lo > 1.2f && hi < 3.0f);
}

/* Manuals: holding 2 (or 8) on the ground for MANUAL_HOLD_TIME starts
 * one (mirrored fakie); letting go ends it and scores; LEFT/RIGHT don't
 * carve on it; landing holding 2 goes straight into one and keeps the
 * combo; flicking out of one pops and keeps the combo. */
static void test_manuals(void) {
  trick_sim_t m;
  for (int fakie = 0; fakie < 2; fakie++) {
    for (int nose = 0; nose < 2; nose++) {
      int key = nose ? 8 : 2;
      if (fakie) key = flick_mirror(key);
      trick_sim_reset(&m, 3.0f, fakie);
      trick_sim_frames(&m, BTN_NUM(key), 8); /* 0.27 s */
      CHECK(m.sk.manual == 0 && m.tr.combo_n == 0);
      trick_sim_frames(&m, BTN_NUM(key), 2);
      CHECK(m.sk.manual == (nose ? -1 : 1) && m.sk.grounded);
      CHECK(m.tr.ride_id == (nose ? TRICK_NOSE_MANUAL : TRICK_MANUAL));
      vec3_t f = m.sk.fwd;
      trick_sim_frames(&m, BTN_NUM(key) | BTN_LEFT, 10);
      CHECK(v3_dot(f, m.sk.fwd) > 0.9999f); /* balance, not carving */
      trick_sim_frames(&m, 0, 3); /* let go: ends after 0.2 s */
      CHECK(m.sk.manual != 0);
      trick_sim_frames(&m, 0, 5);
      CHECK(m.sk.manual == 0 && !m.tr.combo_open && m.tr.total > 0);
      CHECK(m.tr.last_quality == LAND_CLEAN && m.sk.bails == 0);
    }
  }
  /* A kickflip, holding 2 for the landing: manual, combo still open; then
   * 2 -> 8 pops an ollie out of it, which lands clean: three tricks. */
  trick_sim_reset(&m, 4.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(7), 2);
  trick_sim_frames(&m, 0, 8);
  for (int i = 0; i < 40 && m.sk.landings == 0; i++)
    trick_sim_frames(&m, BTN_NUM(2), 1);
  CHECK(m.sk.manual == 1 && m.tr.combo_open && m.tr.combo_n == 2 &&
        m.tr.combo[1] == TRICK_MANUAL && m.tr.total == 0);
  trick_sim_frames(&m, BTN_NUM(2), 10);
  trick_sim_frames(&m, BTN_NUM(8), 2);
  CHECK(!m.sk.grounded && m.sk.manual == 0 && m.tr.combo_open);
  for (int i = 0; i < 40 && m.sk.landings == 1; i++) trick_sim_frames(&m, 0, 1);
  CHECK(m.sk.landings == 2 && m.sk.land_quality == LAND_CLEAN);
  CHECK(m.tr.combo_n == 3 && m.tr.combo[2] == TRICK_OLLIE &&
        !m.tr.combo_open);
  CHECK(near_eq((float)m.tr.total, 3.0f * tricks_combo_base(&m.tr), 1.0f));
  /* The camera swings round to the rider's front in a manual (toe side,
   * +x here, facing -z), and back after it, staying clear. */
  trick_sim_reset(&m, 3.0f, false);
  chase_cam_t cam;
  cam_reset(&cam, &m.sk);
  float most = 0.0f;
  for (int i = 0; i < 90; i++) {
    trick_sim_frames(&m, i < 45 ? BTN_NUM(2) : 0, 1);
    for (int t = 0; t < TICKS_PER_FRAME; t++) cam_update(&cam, &m.sk);
    CHECK(!park_solid(cam.eye, CAM_MARGIN - 0.01f));
    if (i == 44) {
      most = cam.manual;
      /* Off to the +x side by about sin(50 deg) of the distance. */
      CHECK(cam.eye.x - m.sk.pos.x > 0.6f * CAM_DIST);
    }
  }
  CHECK(most > 0.9f && cam.manual < 0.05f && cam.manual_side > 0.0f);
  /* Another key ends a manual at once (4 is no gesture from 2). */
  trick_sim_reset(&m, 3.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 12);
  CHECK(m.sk.manual == 1);
  trick_sim_frames(&m, BTN_NUM(4), 1);
  CHECK(m.sk.manual == 0 && !m.tr.combo_open);
}

/* Steps a skater alone, no input, until it respawns (or 3 s). Returns
 * seconds bailing. */
static float run_until_respawn(skater_t *sk) {
  int t = 0;
  for (; t < 3 * TICK_HZ && skater_bailing(sk); t++) {
    skater_input_t in = {0};
    skater_step(sk, in);
    CHECK(sk->pos.y > -0.01f && sk->board_pos.y > -0.01f);
  }
  return (float)t / TICK_HZ;
}

/* The bail causes, the tumble and the respawn at the last safe spot. */
static void test_bails(void) {
  trick_sim_t m;
  /* An ollie spun a quarter turn lands across the motion: a bail. */
  trick_sim_reset(&m, 5.0f, false);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 2);
  for (int i = 0; i < 40 && m.sk.landings == 0; i++)
    trick_sim_frames(&m, i < 8 ? BTN_LEFT : 0, 1); /* ~76 degrees */
  CHECK(skater_bailing(&m.sk) && m.sk.bail_reason == BAIL_YAW);
  CHECK(m.tr.last_quality == LAND_BAD && m.tr.total == 0);
  /* ... but 30 degrees off is fine, and a half turn (fakie) too. */
  for (int k = 0; k < 2; k++) {
    trick_sim_reset(&m, 5.0f, false);
    trick_sim_frames(&m, BTN_NUM(2), 2);
    trick_sim_frames(&m, BTN_NUM(8), 2);
    int spin = k ? 38 : 6; /* ticks x 5 rad/s / 60: ~180 / ~30 degrees */
    for (int i = 0; i < 80 && m.sk.landings == 0; i++) {
      skater_input_t in = {0};
      in.left = i < spin;
      tricks_input(&m.tr, &m.sk, 0, &in);
      skater_step(&m.sk, in);
      tricks_after_step(&m.tr, &m.sk);
    }
    CHECK(m.sk.landings == 1 && m.sk.bails == 0);
  }

  /* Hitting a wall head-on at speed bails; slowly or glancing, not. */
  static const struct {
    float speed, deg;
    bool bail;
  } k_wall[] = {{6.0f, 0.0f, true}, {4.0f, 20.0f, true},
                {3.0f, 0.0f, false}, {7.0f, 60.0f, false}};
  for (size_t i = 0; i < sizeof k_wall / sizeof k_wall[0]; i++) {
    /* Toward the ledge's +x side (x = -3.9) from x = -3, at z 1. */
    skater_t sk;
    memset(&sk, 0, sizeof sk);
    float yaw = 0.5f * M_PI_F + DEG2RAD(k_wall[i].deg);
    skater_reset(&sk, -3.0f, PARK_LEDGE_Z, yaw);
    sk.vel = v3_scale(sk.fwd, k_wall[i].speed);
    for (int t = 0; t < TICK_HZ && !sk.wall_hits; t++) {
      skater_input_t in = {0};
      skater_step(&sk, in);
    }
    CHECK(sk.wall_hits > 0 && (sk.bails > 0) == k_wall[i].bail);
    if (k_wall[i].bail) CHECK(sk.bail_reason == BAIL_WALL);
  }

  /* Respawn: BAIL_TIME after the bail, standing still where it was rolling
   * on flat ground SAFE_SPOT_EVERY .. 2x before; the counters carry on. */
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  skater_reset(&sk, 8.0f, PARK_LEDGE_Z, 0.5f * M_PI_F);
  sk.vel = v3_scale(sk.fwd, 6.0f);
  static vec3_t track[4 * TICK_HZ];
  int t = 0;
  for (; t < 4 * TICK_HZ && !sk.bails; t++) {
    track[t] = sk.pos;
    skater_input_t in = {0};
    skater_step(&sk, in);
  }
  CHECK(sk.bails == 1);
  vec3_t board0 = sk.board_pos;
  float bailing = run_until_respawn(&sk);
  CHECK(near_eq(bailing, BAIL_TIME, 1.5f / TICK_HZ));
  CHECK(v3_length(v3_sub(sk.board_pos, board0)) > 0.5f || sk.respawns);
  CHECK(sk.respawns == 1 && sk.bails == 1 && sk.grounded &&
        !skater_bailing(&sk) && skater_speed(&sk) == 0.0f);
  /* 0.5 .. 1 s of the run-up back (it slows a little). */
  CHECK(sk.pos.x > track[t - 1].x + 2.5f && sk.pos.x < track[t - 1].x + 6.0f);
  printf("bail: respawned %.1f m back from the wall\n",
         sk.pos.x - track[t - 1].x);
  CHECK(near_eq(sk.pos.z, PARK_LEDGE_Z, 1e-3f) && sk.fwd.x < -0.999f);
  /* It can ride off again. */
  for (int i = 0; i < TICK_HZ; i++) {
    skater_input_t in = {0};
    in.push = true;
    skater_step(&sk, in);
  }
  CHECK(skater_speed(&sk) > 1.0f && sk.bails == 1);
}

/* Through the game: the quick-reset key respawns at once, mid-air too, and
 * the combo in progress is dropped without a bail. */
static void test_quick_reset(void) {
  game_init(5);
  for (int f = 0; f < 50; f++) game_frame(BTN_OK);
  game_frame(BTN_NUM(2));
  game_frame(BTN_NUM(8));
  CHECK(!game_skater()->grounded && game_tricks()->combo_open);
  game_frame(BTN_EXE);
  CHECK(game_skater()->grounded && game_skater()->respawns == 1 &&
        game_skater()->bails == 0 && skater_speed(game_skater()) == 0.0f);
  CHECK(!game_tricks()->combo_open && game_tricks()->total == 0);
  /* Holding it doesn't keep resetting. */
  game_frame(BTN_EXE);
  CHECK(game_skater()->respawns == 1);
}

/* The new replays (shots: tests/golden/). */
static void test_replay_grinds_bails(void) {
  const tricks_t *tr;
  CHECK(run_replay("tests/replays/grind_rail.txt") == 140);
  tr = game_tricks();
  CHECK(tr->combo_n == 2 && tr->combo[0] == TRICK_OLLIE &&
        tr->combo[1] == TRICK_5050);
  CHECK(game_skater()->grinds == 1 && game_skater()->bails == 0 &&
        tr->last_quality == LAND_CLEAN && tr->total > 600u);
  printf("grind_rail: %u points\n", (unsigned)tr->total);

  CHECK(run_replay("tests/replays/kickflip_boardslide.txt") == 150);
  tr = game_tricks();
  CHECK(tr->combo_n == 3 && tr->combo[0] == TRICK_KICKFLIP &&
        tr->combo[1] == TRICK_BOARDSLIDE && tr->combo[2] == TRICK_OLLIE);
  CHECK(game_skater()->bails == 0 && tr->last_quality == LAND_CLEAN);
  printf("kickflip_boardslide: %u points\n", (unsigned)tr->total);

  CHECK(run_replay("tests/replays/manual_link.txt") == 110);
  tr = game_tricks();
  CHECK(tr->combo_n == 3 && tr->combo[0] == TRICK_KICKFLIP &&
        tr->combo[1] == TRICK_MANUAL && tr->combo[2] == TRICK_KICKFLIP);
  CHECK(game_skater()->pops == 2 && game_skater()->bails == 0 &&
        tr->last_quality == LAND_CLEAN && tr->airs_landed == 1);
  printf("manual_link: %u points\n", (unsigned)tr->total);

  uint32_t n = run_replay("tests/replays/bail_grab.txt");
  CHECK(n == 124);
  int bail_f = -1, respawn_f = -1;
  for (uint32_t f = 0; f < n; f++) {
    if (bail_f < 0 && s_replay_sk[f].bails) bail_f = (int)f;
    if (respawn_f < 0 && s_replay_sk[f].respawns) respawn_f = (int)f;
  }
  CHECK(bail_f > 0 && s_replay_sk[bail_f].bail_reason == BAIL_LOOSE);
  CHECK(respawn_f - bail_f >= 44 && respawn_f - bail_f <= 46);
  CHECK(game_tricks()->total == 0 && game_tricks()->combos_lost == 1);

  n = run_replay("tests/replays/slide.txt");
  CHECK(n == 210 && game_skater()->bails == 1 &&
        game_skater()->bail_reason == BAIL_WALL &&
        game_skater()->respawns == 1);
}

static void test_game_deterministic(void) {
  static color_t a[FB_H][FB_W], b[FB_H][FB_W];
  buttons_t inputs[] = {0, BTN_RIGHT, BTN_RIGHT, BTN_DOWN, BTN_OK, 0};
  for (int pass = 0; pass < 2; pass++) {
    game_init(1234);
    for (size_t i = 0; i < sizeof inputs / sizeof inputs[0]; i++)
      game_update(inputs[i]);
    CHECK(render_game(pass ? b : a));
  }
  CHECK(memcmp(a, b, sizeof a) == 0);
}


/* ------------------------------------------------------ milestone 7 ---- */

/* The save record: round trip, and every kind of damage loads as fresh. */
static void test_save(void) {
  save_t a, b;
  save_clear(&a);
  a.done = 0x5u;
  a.best[0] = 3120;
  a.best[2] = 41;
  a.best_combo = 1999;
  a.best_session = 77777;
  uint8_t buf[SAVE_BYTES];
  save_encode(&a, buf);
  CHECK(save_decode(&b, buf, SAVE_BYTES) && memcmp(&a, &b, sizeof a) == 0);
  /* Any flipped byte, a short or long record, nothing at all: fresh. */
  int rejected = 0;
  for (int i = 0; i < SAVE_BYTES; i++) {
    uint8_t bad[SAVE_BYTES];
    memcpy(bad, buf, sizeof bad);
    bad[i] ^= 0x40;
    rejected += !save_decode(&b, bad, SAVE_BYTES) && b.done == 0 &&
                b.best_combo == 0;
  }
  CHECK(rejected == SAVE_BYTES);
  CHECK(!save_decode(&b, buf, SAVE_BYTES - 1) && b.done == 0);
  CHECK(!save_decode(&b, buf, 0));
  /* Options round trip. */
  a.options = SAVE_OPT_CAMCORDER;
  save_encode(&a, buf);
  CHECK(save_decode(&b, buf, SAVE_BYTES) && b.options == SAVE_OPT_CAMCORDER);
  a.options = 0;
  save_encode(&a, buf);
  /* A version 1 record (no options) still loads, with the default
   * options (camcorder on). */
  {
    uint8_t v1[SAVE_BYTES_V1];
    memcpy(v1, buf, SAVE_BYTES_V1 - 4); /* header + all but the options */
    v1[4] = 1, v1[5] = 0;
    v1[6] = (uint8_t)(SAVE_BYTES_V1 - 12), v1[7] = 0;
    uint32_t crc = save_crc32(v1, SAVE_BYTES_V1 - 4);
    for (int i = 0; i < 4; i++)
      v1[SAVE_BYTES_V1 - 4 + i] = (uint8_t)(crc >> (8 * i));
    b.options = 99;
    CHECK(save_decode(&b, v1, SAVE_BYTES_V1) && b.done == 0x5u &&
          b.best_session == 77777 && b.options == SAVE_OPT_CAMCORDER);
    CHECK(save_check(v1, SAVE_BYTES_V1) == SAVE_OK);
    CHECK(!save_decode(&b, v1, SAVE_BYTES)); /* wrong length for v1 */
  }
  /* Through the platform: missing, garbage, then a real one. */
  s_save_len = 0;
  CHECK(save_load(&b) == SAVE_MISSING && b.done == 0);
  memset(s_save_store, 0xA5, sizeof s_save_store);
  s_save_len = PLATFORM_SAVE_MAX;
  CHECK(save_load(&b) == SAVE_CORRUPT && b.done == 0);
  CHECK(save_store(&a) && s_save_len == SAVE_BYTES);
  CHECK(save_load(&b) == SAVE_OK && b.done == 0x5u && b.best[0] == 3120);
  /* The game starts fine on a corrupt save. */
  s_save_store[10] ^= 1;
  title_init(0);
  CHECK(game_save()->done == 0 && game_state() == 0);
  s_save_len = 0;
}

/* Title screen -> free skate -> pause menu -> resume; BACK on the title
 * quits. */
static void test_title_and_pause(void) {
  s_save_len = 0;
  /* The key that launched the app, still held at startup, selects
   * nothing on the title (it used to start free skate). */
  title_init(0);
  for (int i = 0; i < 10; i++) CHECK(game_update(BTN_OK | BTN_EXE));
  CHECK(game_state() == 0);
  title_init(0);
  CHECK(game_state() == 0); /* title */
  CHECK(game_update(0));
  CHECK(game_update(BTN_OK));          /* SKATE */
  CHECK(game_state() == 1);
  CHECK(park_level() == &k_level_city);
  game_frame(0);
  game_frame(BTN_BACK);                /* pause */
  CHECK(game_state() == 2);
  vec3_t p = game_skater()->pos;
  game_frame(0);
  game_frame(BTN_OK);                  /* RESUME */
  CHECK(game_state() == 1);
  CHECK(game_skater()->pos.x == p.x && game_skater()->pos.z == p.z);
  /* Pause -> quit to title (the last item), then BACK quits the app. */
  game_frame(0);
  game_frame(BTN_BACK);
  game_frame(0);
  game_frame(BTN_UP);
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 0);
  game_update(0);
  CHECK(!game_update(BTN_BACK));
  /* The fly-through runs to its end without input. It advances a frame's
   * worth per rendered frame, so render. */
  title_init(0);
  game_debug_fly("city");
  int frames = 0;
  while (!game_debug_fly_done() && frames < 12000) {
    game_frame(0);
    game_render();
    frames++;
  }
  CHECK(game_debug_fly_done() && frames > 100);
  /* The report card: LEFT/RIGHT turn its pages, OK goes to the title. */
  CHECK(game_debug_fly_page() == 0);
  game_frame(BTN_RIGHT);
  game_frame(0);
  CHECK(game_debug_fly_page() == 1);
  game_frame(BTN_LEFT);
  game_frame(0);
  game_frame(BTN_LEFT);
  game_frame(0);
  CHECK(game_debug_fly_page() == 2);
  game_frame(BTN_OK);
  game_frame(0);
  CHECK(game_state() == 0);
  park_set_level(&k_level_lab);
}

/* Chunk visibility (level.h pvs, tools/gen-level.py chunk_pvs) never
 * hides anything that shows: from random cameras all over the city (under
 * their cell's ceiling, clear of solids, looking any way), the image with
 * it is the image without it, and it does hide chunks. Allowed: in a few
 * views, a near surface's crack (a T-junction seam in a baked mesh: a
 * pixel or two, or a one-pixel line of up to 12 along a row or column)
 * showing something else behind it, a tunnel under the ground or the fog
 * (seam pixels, counted apart). (30000 views,
 * 2026-12-02: one view, one seam pixel.) Views where the queue overflows
 * without it are skipped (that image is the wrong one). */
static void test_pvs_conservative(void) {
  static color_t with[FB_H][FB_W], without[FB_H][FB_W];
  const level_t *lv = &k_level_city;
  CHECK(lv->pvs != NULL);
  if (!lv->pvs) return;
  title_init(0);
  game_set_camcorder(false);
  game_debug_fly("city");
  game_debug_shadow_cap(false); /* else what's hidden changes it */
  game_debug_lod_snap(true); /* each view alone, not faded from the last */
  park_set_level(lv);
  uint32_t rng = 12345u;
#define RND() (rng = rng * 1664525u + 1013904223u, (float)(rng >> 8) / 16777216.0f)
  int tested = 0, culled_views = 0, same = 0, overflowed = 0, bad = 0;
  int seams = 0;
  uint32_t tris_with = 0, tris_without = 0;
  for (int k = 0; k < 20000 && tested < 3000; k++) {
    const float x = lv->x0 + RND() * (lv->x1 - lv->x0);
    const float z = lv->z0 + RND() * (lv->z1 - lv->z0);
    const int i = (int)((x - lv->x0) / lv->pvs_cell),
              j = (int)((z - lv->z0) / lv->pvs_cell);
    if (i >= lv->pvs_w || j >= lv->pvs_h) continue;
    const float ceil = (float)lv->pvs_ceil[j * lv->pvs_w + i];
    /* Under the ceiling, or (one view in three) in the high tier. */
    const float top = k % 3 == 2 ? ceil + lv->pvs_hi : ceil;
    vec3_t eye = v3(x, 0.5f + RND() * (top - 0.5f), z);
    if (park_in_hole(eye)) eye.y -= RND() * 4.0f;
    if (park_solid(eye, CAM_MARGIN)) continue;
    const float yaw = RND() * 6.2831853f, pitch = (RND() - 0.6f) * 1.2f;
    const float e[3] = {eye.x, eye.y, eye.z};
    const float l[3] = {eye.x + m_sinf(yaw) * m_cosf(pitch),
                        eye.y + m_sinf(pitch),
                        eye.z + m_cosf(yaw) * m_cosf(pitch)};
    game_debug_view(e, l);
    game_debug_pvs(true);
    /* once to settle the sun's visibility (lens flares go by the last
     * frame's), so both images below see the same */
    CHECK(render_game(with));
    CHECK(render_game(with));
    const uint32_t tw = r_stats()->tris_queued;
    game_debug_pvs(false);
    CHECK(render_game(without));
    const uint32_t two = r_stats()->tris_queued;
    if (r_stats()->tris_dropped || r_stats()->decals_dropped) {
      /* Without it the queue overflowed: that image is the wrong one. */
      overflowed++;
      continue;
    }
    tested++;
    tris_with += tw;
    tris_without += two;
    if (tw < two) culled_views++;
    int diff = 0, cracks = 0;
    for (int y = 0; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) {
        if (with[y][x] == without[y][x]) continue;
        diff++;
        /* a hairline crack: a changed pixel whose neighbours above and
         * below (a crack along a row: a T-junction where a baked shadow
         * splits a face), or left and right, are the same in both */
        bool crack = false;
        for (int axis = 0; !crack && axis < 2; axis++) {
          bool ok = true;
          for (int sg = -1; ok && sg <= 1; sg += 2) {
            const int ny = y + (axis == 0 ? sg : 0), nx = x + (axis ? sg : 0);
            if (ny >= 0 && ny < FB_H && nx >= 0 && nx < FB_W)
              ok = with[ny][nx] == without[ny][nx];
          }
          crack = ok;
        }
        cracks += crack;
      }
    if (!diff) {
      same++;
    } else if (cracks == diff && diff <= 12) {
      seams++;
      if (getenv("SEAM_TRACE"))
        printf("seam %d px: eye %.2f %.2f %.2f look %.2f %.2f %.2f\n", diff,
               e[0], e[1], e[2], l[0], l[1], l[2]); /* a seam shows what's behind it: here a tunnel or not */
    } else {
      if (diff > 2) bad++;
      if (tested - same <= 5 || getenv("PVS_TRACE"))
        fprintf(stderr, "pvs changed %d px: eye %.9g %.9g %.9g look %.9g %.9g "
                "%.9g\n", diff, e[0], e[1], e[2], l[0], l[1], l[2]);
    }
  }
#undef RND
  game_debug_pvs(true);
  game_debug_shadow_cap(true);
  game_debug_lod_snap(false);
  CHECK(tested >= 3000);
  CHECK(bad == 0);
  CHECK(tested - same - seams <= tested / 1000);
  /* (13 views in 3000 to 2026-12-07; 30 since the spillway: the same
   * cracks in the park, with more behind them that the rows cull) */
  CHECK(seams <= tested / 50);
  CHECK(culled_views > tested / 4);
  printf("pvs: %d random views, %d the same image (%d differ by a seam "
         "pixel); it culled in %d, "
         "triangles queued %u -> %u (%d more views overflowed the queue "
         "without it)\n", tested, same, seams, culled_views, tris_without, tris_with,
         overflowed);
  park_set_level(&k_level_lab);
}

/* The rasteriser's fog level without a divide per pixel (thresholds
 * found at r_begin, walked per pixel) matches the divide for every depth,
 * for several fog ranges. */
static void test_fog_thresholds(void) {
  static const float k_fog[][2] = {{20, 64}, {26, 80}, {40, 150}, {10, 32},
                                   {13, 40}, {0.5f, 3}, {20, 20.5f}};
  for (unsigned i = 0; i < sizeof k_fog / sizeof k_fog[0]; i++) {
    r_camera_t cam = {.eye = v3(0, 2, 0), .target = v3(0, 1, -10),
                      .fovy_deg = 60.0f, .near = CAM_NEAR,
                      .fog_start = k_fog[i][0], .fog_end = k_fog[i][1],
                      .light_dir = v3(0, -1, 0), .ambient = 0.5f};
    r_begin(&cam);
    CHECK(r_debug_fog_mismatches(i + 1, 200000) == 0);
  }
}

/* Adaptive draw distance (tuning.h ADAPT_*): slow frames pull fog and LOD
 * in, down to ADAPT_MIN, and fast ones bring them back to exactly the
 * zone's (the same image as before). */
static void test_adaptive_reach(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W];
  title_init(0);
  game_set_camcorder(false);
  game_debug_fly("city");
  for (int f = 0; f < 600; f++) {
    game_frame(0);
    game_render();
  }
  CHECK(render_game(ref) && game_debug_reach() == 1.0f);
  const uint32_t tris = r_stats()->tris_queued;
  game_debug_frame_time(ADAPT_SLOW_US + 5000);
  CHECK(render_game(fb) && game_debug_reach() < 1.0f);
  for (int i = 0; i < 40; i++) render_game(fb);
  CHECK(game_debug_reach() == ADAPT_MIN);
  CHECK(r_stats()->tris_queued < tris);
  CHECK(memcmp(ref, fb, sizeof fb) != 0);
  game_debug_frame_time(ADAPT_FAST_US + 1000); /* in between: holds */
  render_game(fb);
  CHECK(game_debug_reach() == ADAPT_MIN);
  game_debug_frame_time(0);
  for (int i = 0; i < 200; i++) render_game(fb);
  CHECK(game_debug_reach() == 1.0f);
  CHECK(memcmp(ref, fb, sizeof fb) == 0);
  game_debug_frame_time(-1);
  park_set_level(&k_level_lab);
}

/* The camcorder filter through bands of h rows, as the game runs it:
 * camfx_prepare (the glitch), an overlay drawn (a panel, if hud: marked in
 * the mask), then camfx_row per row into a 2x frame; work keeps the
 * prepared rows. */
static void filter_frame(const color_t src[FB_H][FB_W],
                         color_t work[FB_H][FB_W],
                         color_t out[SCREEN_H][SCREEN_W], int h, bool hud) {
  static uint8_t mask[FB_H * SURF_MASK_W];
  memcpy(work, src, sizeof(color_t) * FB_H * FB_W);
  for (int y0 = 0; y0 < FB_H; y0 += h) {
    surface_t band = {&work[y0][0], y0, y0 + h <= FB_H ? h : FB_H - y0, mask};
    memset(mask, 0, sizeof mask);
    camfx_prepare(&band);
    if (hud) fill_rect(&band, 30, 40, 50, 12, RGB565(240, 40, 30));
    for (int r = 0; r < band.h; r++) {
      const uint8_t *m = mask + r * SURF_MASK_W;
      bool any = false;
      for (int b = 0; b < SURF_MASK_W; b++) any |= m[b] != 0;
      camfx_row(&work[y0 + r][0], any ? m : NULL, y0 + r,
                &out[(y0 + r) * SCREEN_SCALE][0]);
    }
  }
}

/* The camcorder filter (camcorder.c) on its own: the same image whatever
 * the band height (with a tracking glitch on screen too), deterministic for
 * a tick, new grain each tick, darker corners, scanlines; the glitch only
 * moves rows sideways; overlays (the mask) come through untouched. */
static void test_camcorder_filter(void) {
  static color_t src[FB_H][FB_W], work[FB_H][FB_W], work2[FB_H][FB_W];
  static color_t ref[SCREEN_H][SCREEN_W] __attribute__((aligned(4)));
  static color_t fb[SCREEN_H][SCREEN_W] __attribute__((aligned(4)));
  camfx_init();
  /* A tick with a glitch on screen, and one without. */
  uint32_t t_wob = 0, t_calm = 0;
  bool found_wob = false, found_calm = false;
  for (uint32_t t = 0; t < 120 * TICK_HZ && !(found_wob && found_calm); t++) {
    camfx_frame(t);
    int n = 0;
    for (int y = 0; y < FB_H; y++) n += camfx_wobble_row(y) != 0;
    if (n > 4 && !found_wob) t_wob = t, found_wob = true;
    if (n == 0 && !found_calm) t_calm = t, found_calm = true;
  }
  CHECK(found_wob && found_calm);
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++)
      src[y][x] = (color_t)((y * 977 + x * 131) * 2654435761u >> 16);
  const uint32_t ticks[2] = {t_calm, t_wob};
  for (int i = 0; i < 2; i++) {
    for (int h = 1; h <= FB_H; h++) {
      camfx_frame(ticks[i]);
      filter_frame((const color_t(*)[FB_W])src, work, h == 1 ? ref : fb, h,
                   true);
      if (h > 1) CHECK(memcmp(ref, fb, sizeof fb) == 0);
    }
    CHECK(camfx_stats()->px == FB_W * FB_H);
    CHECK((camfx_stats()->rows_shifted > 0) == (i == 1));
  }
  /* Scanlines: every second panel row is the one above dimmed by
   * VHS_SCANLINE quarters; columns come in pairs. */
  {
    int bad = 0;
    for (int y = 0; y < FB_H; y++)
      for (int x = 0; x < SCREEN_W; x++) {
        const uint32_t p = fb[2 * y][x];
        uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
        const uint32_t k = VHS_SCANLINE;
        r -= k * (r / 4), g -= k * (g / 4), b -= k * (b / 4);
        bad += fb[2 * y + 1][x] != (r << 11 | g << 5 | b) ||
               p != fb[2 * y][x ^ 1];
      }
    CHECK(bad == 0);
  }
  /* The overlay comes through as drawn. */
  for (int y = 40; y < 52; y++)
    for (int x = 30; x < 80; x++)
      CHECK(fb[2 * y][2 * x] == RGB565(240, 40, 30) || camfx_wobble_row(y));
  /* The glitch only moves rows sideways: each prepared row is the source
   * row shifted by camfx_wobble_row (the gap filled), except the line of
   * snow (at most 2 rows). */
  camfx_frame(t_wob);
  int shift[FB_H], moved = 0;
  for (int y = 0; y < FB_H; y++) moved += (shift[y] = camfx_wobble_row(y)) != 0;
  filter_frame((const color_t(*)[FB_W])src, work, fb, FB_H, false);
  int bad_rows = 0;
  for (int y = 0; y < FB_H; y++) {
    int sh = shift[y], bad = 0;
    for (int x = 0; x < FB_W; x++) {
      int sx = x - sh;
      bad += sx >= 0 && sx < FB_W && work[y][x] != src[y][sx];
    }
    bad_rows += bad > 0;
  }
  CHECK(moved > 4 && bad_rows <= 2);
  /* New grain each tick, the same for the same tick. */
  camfx_frame(t_calm);
  filter_frame((const color_t(*)[FB_W])src, work, ref, FB_H, false);
  camfx_frame(t_calm + 2);
  filter_frame((const color_t(*)[FB_W])src, work2, fb, FB_H, false);
  CHECK(memcmp(ref, fb, sizeof fb) != 0);
  camfx_frame(t_calm);
  filter_frame((const color_t(*)[FB_W])src, work2, fb, FB_H, false);
  CHECK(memcmp(ref, fb, sizeof fb) == 0);
  /* Vignette: a flat grey frame comes out darker in the corners. */
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) work2[y][x] = RGB565(128, 128, 128);
  camfx_frame(t_calm);
  filter_frame((const color_t(*)[FB_W])work2, work, fb, FB_H, false);
  uint32_t mid = 0, corner = 0;
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) {
      mid += fb[2 * (56 + y)][2 * (76 + x)] >> 11;
      corner += fb[2 * y][2 * x] >> 11;
      corner += fb[2 * (FB_H - 1 - y)][2 * (FB_W - 1 - x)] >> 11;
    }
  CHECK(corner / 2 < mid * 3 / 4);
}

/* Pause -> CAMCORDER (just above QUIT TO TITLE) -> OK, then resume. */
static void toggle_camcorder(void) {
  game_frame(0);
  game_frame(BTN_BACK);
  game_frame(0);
  game_frame(BTN_UP);
  game_frame(0);
  game_frame(BTN_UP);
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 2); /* toggled in place: still in the menu */
  game_frame(BTN_BACK);     /* resume */
  CHECK(game_state() == 1);
  game_frame(0);
}

/* The camcorder filter is on by default (no save, or a version 1 save);
 * the pause menu's CAMCORDER item toggles it and the choice is saved and
 * kept over the default at the next start. On, the frame shows REC and
 * asks for scanlines; off, it's the plain image. */
static void test_camcorder_option(void) {
  static color_t off[FB_H][FB_W], on[FB_H][FB_W];
  save_t sv;
  s_save_len = 0;
  title_init(0); /* fresh: on */
  CHECK(game_save()->options & SAVE_OPT_CAMCORDER);
  CHECK(game_update(0));
  CHECK(game_update(BTN_OK)); /* SKATE */
  game_frame(0);
  CHECK(render_game(on) && presented_scan() == VHS_SCANLINE);
  /* The red REC dot, bottom left (it blinks: on in the first half
   * second of each). */
  int red = 0;
  for (int y = FB_H - 12; y < FB_H; y++)
    for (int x = 0; x < 10; x++) red += on[y][x] == RGB565(240, 40, 30);
  CHECK(red > 0);
  toggle_camcorder(); /* off, saved */
  CHECK(!(game_save()->options & SAVE_OPT_CAMCORDER));
  CHECK(save_load(&sv) == SAVE_OK && !(sv.options & SAVE_OPT_CAMCORDER));
  CHECK(render_game(off) && presented_scan() == 0);
  CHECK(memcmp(off, on, sizeof on) != 0);
  /* Saved off stays off at the next start. */
  title_init(0);
  CHECK(!(game_save()->options & SAVE_OPT_CAMCORDER));
  game_update(0);
  game_update(BTN_OK);
  game_frame(0);
  CHECK(render_game(off) && presented_scan() == 0);
  toggle_camcorder(); /* on again, saved */
  CHECK(save_load(&sv) == SAVE_OK && (sv.options & SAVE_OPT_CAMCORDER));
  CHECK(render_game(on) && presented_scan() == VHS_SCANLINE);
  title_init(0);
  CHECK(game_save()->options & SAVE_OPT_CAMCORDER);
  /* game_set_camcorder (desktop replays): off for the run, not saved. */
  game_set_camcorder(false);
  game_update(0);
  game_update(BTN_OK);
  game_frame(0);
  CHECK(render_game(off) && presented_scan() == 0);
  CHECK(save_load(&sv) == SAVE_OK && (sv.options & SAVE_OPT_CAMCORDER));
  s_save_len = 0;
  park_set_level(&k_level_lab);
}

static int city_challenge(const char *name);

/* City challenges some test has completed the way a player would (scripted
 * riders or replays): every one must be (test_all_challenges_proved). */
static uint32_t s_chal_proved;
static void proved(const char *name, bool done) {
  int ch = city_challenge(name);
  CHECK(ch >= 0 && done);
  if (ch >= 0 && done) s_chal_proved |= 1u << ch;
}

/* Challenge markers: riding through one only shows a banner (no card);
 * stopping in it opens the intro card; cancelled, it stays shut until the
 * rider moves again; the pause menu's START CHALLENGE (first, only in a
 * marker) opens the same card, and BACK from it returns to the menu. */
static void test_markers(void) {
  int ch = city_challenge("COMBO STARTER");
  CHECK(ch >= 0);
  const lvl_challenge_t *c = &k_level_city.challenges[ch];
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  /* 12 m west of the marker, heading east (yaw -90 degrees), pushing. */
  game_debug_place(c->mx - 12.0f, c->my, c->mz, -M_PI_F * 0.5f);
  int frames_in = 0, max_x_frames = 0;
  for (int f = 0; f < 150 && game_skater()->pos.x < c->mx + 6.0f; f++) {
    game_frame(f < 60 ? BTN_OK : 0);
    CHECK(game_state() == 1); /* never a card */
    frames_in += game_marker() == ch;
    max_x_frames = f;
  }
  CHECK(frames_in > 2 && game_skater()->pos.x >= c->mx + 6.0f);
  CHECK(game_marker() == -1);
  printf("markers: rode through in %d frames (%d inside), no card",
         max_x_frames, frames_in);
  /* Stopping in it: the card. */
  game_debug_place(c->mx, c->my, c->mz, 0.0f);
  game_frame(0);
  CHECK(game_state() == 3);
  game_frame(BTN_BACK); /* cancel: skate on, standing in it */
  CHECK(game_state() == 1);
  for (int f = 0; f < 30; f++) game_frame(0);
  CHECK(game_state() == 1 && game_marker() == ch);
  /* Pause: START CHALLENGE first; BACK from its card returns to the menu,
   * OK starts it. */
  game_frame(BTN_BACK);
  CHECK(game_state() == 2);
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 3);
  game_frame(0);
  game_frame(BTN_BACK);
  CHECK(game_state() == 2);
  game_frame(0);
  game_frame(BTN_OK);
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 1 && game_chal()->active == ch);
  /* Outside a marker the pause menu starts with RESUME. */
  title_init(0);
  game_start_level("city");
  game_frame(0);
  CHECK(game_marker() == -1);
  game_frame(BTN_BACK);
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 1);
  printf("; stopped: card; pause: START CHALLENGE\n");
  park_set_level(&k_level_lab);
}

/* tests/replays/challenge_stairs.txt: from the title, through the menus,
 * into STAIR KICKFLIP, completed, and saved. */
static void test_replay_challenge(void) {
  s_save_len = 0;
  s_save_writes = 0;
  uint32_t n = run_replay("tests/replays/challenge_stairs.txt");
  CHECK(n > 150);
  int ch = -1;
  for (int i = 0; i < k_level_city.n_challenges; i++)
    if (!strcmp(k_level_city.challenges[i].name, "STAIR KICKFLIP")) ch = i;
  CHECK(ch >= 0);
  CHECK(game_save()->done == 1u << ch);
  proved("STAIR KICKFLIP", game_save()->done == 1u << ch);
  CHECK(game_chal()->active == -1); /* over */
  CHECK(game_tricks()->total == 150 && game_skater()->bails == 0);
  save_t sv;
  CHECK(s_save_writes >= 1 && save_load(&sv) == SAVE_OK &&
        sv.done == 1u << ch);
  /* It was on (with the clock running) until the landing. */
  int on = 0;
  for (uint32_t f = 0; f < n; f++) on += s_replay_sk[f].pos.y > 0.5f;
  CHECK(on > 60);
  printf("challenge_stairs: STAIR KICKFLIP done, saved (%lu writes)\n",
         (unsigned long)s_save_writes);
  park_set_level(&k_level_lab);
}

/* Challenge logic without the menus: each kind, checked on the skater and
 * trick state it reads. */
static void test_challenge_kinds(void) {
  CHECK(chal_trick_matches(CH_ANY_GRAB, TRICK_INDY));
  CHECK(!chal_trick_matches(CH_ANY_GRAB, TRICK_KICKFLIP));
  CHECK(chal_trick_matches(CH_ANY_FLIP, TRICK_HEELFLIP));
  CHECK(!chal_trick_matches(CH_ANY_FLIP, TRICK_OLLIE));
  CHECK(chal_trick_matches(TRICK_OLLIE, TRICK_OLLIE));
  /* Every city challenge refers to things that exist. */
  const level_t *lv = &k_level_city;
  for (int i = 0; i < lv->n_challenges; i++) {
    const lvl_challenge_t *c = &lv->challenges[i];
    CHECK(c->area < lv->n_areas && c->spawn < lv->n_spawns);
    CHECK(c->gap < lv->n_gaps && c->seg < lv->n_segs);
    CHECK(c->time_s >= 15);
  }
  CHECK(lv->n_challenges <= SAVE_CHALLENGES);
  /* a clean challenge (VALLEY RUN): a bail fails it at once, with time to
   * spare (the card says BAILED) */
  int run = -1;
  for (int i = 0; i < lv->n_challenges; i++)
    if (lv->challenges[i].clean) run = i;
  CHECK(run >= 0);
  if (run >= 0) {
    static skater_t sk;
    static tricks_t tr;
    chal_t c;
    park_set_level(lv);
    skater_reset(&sk, 52.0f, 135.0f, 0.0f);
    memset(&tr, 0, sizeof tr);
    chal_reset(&c, lv, &sk, &tr);
    chal_start(&c, run, &sk, &tr);
    CHECK(chal_step(&c, &sk, &tr) == CHAL_NONE);
    sk.bails++;
    CHECK(chal_step(&c, &sk, &tr) == CHAL_FAILED && c.time_left > 1.0f);
    park_set_level(&k_level_lab);
  }
}

/* The city's colliders under random riding from every spawn: the camera
 * never enters geometry, the board never sinks into it. Covers slopes,
 * stairs, boxes and the long rails. */
static void test_city_fuzz(void) {
  sim_t m;
  int cam_bad = 0, below = 0, inside = 0;
  uint32_t landings = 0, bails = 0, grinds = 0;
  const level_t *lv = &k_level_city;
  for (int run = 0; run < 48; run++) {
    const lvl_spawn_t *sp = &lv->spawns[run % lv->n_spawns];
    sim_reset(&m, sp->x, sp->z, sp->yaw + (lcg_unit() - 0.5f));
    park_set_level(lv);
    skater_reset(&m.sk, sp->x, sp->z, sp->yaw + (lcg_unit() - 0.5f));
    m.sk.pos.y = m.sk.safe_pos[0].y = m.sk.safe_pos[1].y = sp->y;
    cam_reset(&m.cam, &m.sk);
    for (int i = 0; i < 32; i++) {
      uint32_t b = lcg();
      skater_input_t in = inp((b & 3u) != 0, (b & 12u) == 4u, (b & 12u) == 8u,
                              (b & 112u) == 112u);
      if ((b & 0x300u) == 0x300u && m.sk.grounded) in.pop = 3.4f;
      for (int t = 0; t < TICK_HZ / 4; t++) {
        sim_run(&m, TICK_DT, in);
        in.pop = 0.0f;
        /* the board is never deep inside a solid */
        if (m.sk.grounded && park_solid(v3_add(m.sk.pos, v3(0, 0.3f, 0)), 0.0f) &&
            park_solid(v3_add(m.sk.pos, v3(0, 0.6f, 0)), 0.0f)) {
          inside++;
          if (getenv("SIM_TRACE"))
            printf("inside: run %d pos %.2f %.2f %.2f surface %d up %.2f %.2f "
                   "%.2f\n", run, m.sk.pos.x, m.sk.pos.y, m.sk.pos.z,
                   m.sk.surface, m.sk.up.x, m.sk.up.y, m.sk.up.z);
        }
      }
    }
    if (getenv("SIM_TRACE") && (m.cam_bad || m.below_ground))
      printf("city fuzz run %d from %s: camera %d, below %d\n", run,
             sp->name, m.cam_bad, m.below_ground);
    cam_bad += m.cam_bad;
    below += m.below_ground;
    landings += m.sk.landings;
    bails += m.sk.bails;
    grinds += m.sk.grinds;
  }
  printf("city fuzz: %lu landings, %lu bails, %lu grinds; camera inside %d, "
         "below ground %d, board inside %d\n", (unsigned long)landings,
         (unsigned long)bails, (unsigned long)grinds, cam_bad, below, inside);
  CHECK(cam_bad == 0 && below == 0 && inside == 0);
  CHECK(landings > 20);
  park_set_level(&k_level_lab);
}

/* Lamp poles and tree trunks are solid: riding into one head-on bails
 * (never through it), brushing its side only deflects. */
static void test_poles_block(void) {
  const struct { float px, pz, sx, sz, offset; bool head_on; } k[] = {
      {-22.0f, 22.0f, -15.0f, 22.0f, 0.0f, true},  /* plaza lamp */
      {-22.0f, 22.0f, -15.0f, 22.0f, 0.35f, false},
      {-34.0f, -4.0f, -28.0f, -4.0f, 0.0f, true},  /* plaza tree */
      {-34.0f, -4.0f, -28.0f, -4.0f, -0.42f, false},
  };
  for (int i = 0; i < (int)(sizeof k / sizeof k[0]); i++) {
    sim_t m;
    sim_reset(&m, 0, 0, 0);
    park_set_level(&k_level_city);
    /* heading west (yaw +90 degrees), pushing */
    skater_reset(&m.sk, k[i].sx, k[i].sz + k[i].offset, M_PI_F * 0.5f);
    cam_reset(&m.cam, &m.sk);
    float min_x = 1e9f;
    for (int t = 0; t < 4 * TICK_HZ && !skater_bailing(&m.sk); t++) {
      sim_run(&m, TICK_DT, inp(true, false, false, false));
      if (m.sk.pos.x < min_x) min_x = m.sk.pos.x;
    }
    CHECK(m.sk.wall_hits > 0);
    if (k[i].head_on) {
      CHECK(m.sk.bails == 1 && m.sk.bail_reason == BAIL_WALL);
      CHECK(min_x > k[i].px); /* stopped on the near side */
    } else {
      CHECK(m.sk.bails == 0 && min_x < k[i].px - 3.0f); /* rode past */
    }
    CHECK(m.cam_bad == 0);
  }
  park_set_level(&k_level_lab);
}

/* Riding up the west bank onto the upper tier and off its edge. */
static void test_city_bank(void) {
  sim_t m;
  sim_reset(&m, 0, 0, 0);
  park_set_level(&k_level_city);
  skater_reset(&m.sk, -14.0f, 2.0f, 0.0f); /* facing north, at the bank */
  cam_reset(&m.cam, &m.sk);
  bool sloped = false;
  for (int i = 0; i < 20; i++) {
    sim_run(&m, 0.25f, inp(i < 16, false, false, false));
    sloped |= park_surface_kind(m.sk.surface) == SURFK_SLOPE;
  }
  CHECK(sloped);
  /* on the tier (1 m), having ridden the slope */
  CHECK(m.sk.grounded && near_eq(m.sk.pos.y, 1.0f, 0.02f) && m.sk.pos.z < -12.5f);
  CHECK(m.sk.bails == 0 && m.cam_bad == 0);
  park_set_level(&k_level_lab);
}

/* Triangle queue in play: the challenge riders render every few frames
 * (the chase camera sees views the fly-through doesn't) and keep the peak. */
static uint32_t s_play_queue_peak, s_play_frames_drawn, s_play_decal_peak;
static void play_frame(buttons_t held, int f) {
  static color_t fb[FB_H][FB_W];
  game_frame(held);
  if (f % 3) return;
  render_game(fb);
  const r_stats_t *st = r_stats();
  CHECK(st->tris_dropped == 0);
  CHECK(st->decals_dropped == 0);
  if (st->tris_queued > s_play_queue_peak) {
    s_play_queue_peak = st->tris_queued;
    if (getenv("PEAK_TRACE")) {
      const skater_t *sk = game_skater();
      float e[3], l[3];
      game_debug_cam_view(e, l);
      printf("queue peak %lu: rider %.1f %.1f %.1f, eye %.1f,%.1f,%.1f look %.1f,%.1f,%.1f\n",
             (unsigned long)st->tris_queued, sk->pos.x, sk->pos.y, sk->pos.z,
             e[0], e[1], e[2], l[0], l[1], l[2]);
    }
  }
  if (st->d_queued > s_play_decal_peak) s_play_decal_peak = st->d_queued;
  s_play_frames_drawn++;
}

/* City challenge index by name, or -1. */
static int city_challenge(const char *name) {
  for (int i = 0; i < k_level_city.n_challenges; i++)
    if (!strcmp(k_level_city.challenges[i].name, name)) return i;
  return -1;
}

/* A frame of play with `held`, plus a flick a -> b spread over the next
 * frames if asked: returns buttons for frame k of the flick. */
static buttons_t flick_keys(int k, int a, int b) {
  return k == 0 ? BTN_NUM(a) : k == 1 ? BTN_NUM(b) : 0;
}

/* Drives a challenge with a simple rider: push (OK) while `push(f)`, flick
 * `from -> to` when `pop(f)` first holds, hold `extra` keys while
 * `hold(f)`, steer against the balance meter on grinds and manuals.
 * Returns the frame it completed on, or -1. */
typedef struct {
  int ch;
  float push_until_x, pop_at_x; /* along the run (x) */
  int from, to;
  buttons_t air_keys;           /* held while airborne after the pop */
  int frames;
} drive_t;

static int drive_challenge(const drive_t *d) {
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(d->ch);
  int flick = -1, done_at = -1;
  for (int f = 0; f < d->frames; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    if (sk->pos.x < d->push_until_x && sk->grounded) held |= BTN_OK;
    if (flick < 0 && d->pop_at_x > 0.0f && sk->pos.x >= d->pop_at_x &&
        sk->grounded)
      flick = 0;
    if (flick >= 0 && flick < 2) held |= flick_keys(flick++, d->from, d->to);
    else if (flick >= 2) flick++;
    if (flick > 3 && !sk->grounded && sk->grind < 0) held |= d->air_keys;
    if (sk->grind >= 0 || (sk->grounded && sk->manual)) {
      if (sk->bal.x > 0.05f) held |= BTN_LEFT;
      if (sk->bal.x < -0.05f) held |= BTN_RIGHT;
    }
    play_frame(held, f);
    if (getenv("DRIVE_TRACE"))
      printf("%d: x %.2f y %.2f z %.2f v %.2f g%d grind %d bal %.2f bails %u "
             "keys %x\n", f, sk->pos.x, sk->pos.y, sk->pos.z,
             v3_length(sk->vel), sk->grounded, sk->grind, sk->bal.x,
             sk->bails, held);
    if (game_save()->done >> d->ch & 1u) {
      done_at = f;
      break;
    }
  }
  park_set_level(&k_level_lab);
  return done_at;
}

/* BIG JUMP from its spawn with `pushes` pushes (each started as soon as
 * the last is over, on the deck), then straight down the roll-in. Returns
 * the frame it completed on (-1: not), where the jump came down and how
 * many bails. */
static int big_jump_run(int pushes, float *land_x, int *bails) {
  int ch = city_challenge("BIG JUMP");
  CHECK(ch >= 0);
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  int started = 0, done_at = -1;
  bool was_pushing = false, flying = false;
  *land_x = 0.0f;
  for (int f = 0; f < 400 && done_at < 0; f++) {
    const skater_t *sk = game_skater();
    bool pushing = sk->push_t >= 0.0f;
    if (pushing && !was_pushing) started++;
    was_pushing = pushing;
    buttons_t held = started < pushes && !pushing && sk->pos.x < 128.0f
                         ? BTN_OK : 0;
    game_frame(held);
    if (!sk->grounded && sk->pos.x > 145.0f) flying = true;
    if (flying && sk->grounded && *land_x == 0.0f) *land_x = sk->pos.x;
    if (game_save()->done >> ch & 1u) done_at = f;
  }
  CHECK(started == pushes);
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
  return done_at;
}

/* ------------------------------------------------ challenge riders ---- */

/* Scripted riders for the challenge tests: each frame's keys from what
 * the skater is doing, the way a player would ride. */
typedef struct {
  int phase, t;     /* what it's doing, and frames at it */
  int links;        /* manuals linked in the current line */
  int lines;        /* lines landed */
  int pushes;       /* pushes started this line */
  bool was_pushing;
  float ax, az, bx, bz; /* the corridor's ends; lines go back and forth */
  bool to_b;
} bot_t;

enum { BOT_PUSH, BOT_POP, BOT_AIR, BOT_MANUAL, BOT_OUT, BOT_ROLL, BOT_TURN };

/* Number key `d` in the rider's stance. */
static buttons_t bot_key(const skater_t *sk, int d) {
  return BTN_NUM(sk->fakie ? flick_mirror(d) : d);
}

/* LEFT/RIGHT against the balance meter (grinds and manuals). */
static buttons_t bot_balance(const skater_t *sk) {
  if (sk->bal.x > 0.05f) return BTN_LEFT;
  if (sk->bal.x < -0.05f) return BTN_RIGHT;
  return 0;
}

/* Heading error (rad, + = to the left) toward (x, z). */
static float bot_aim_err(const skater_t *sk, float x, float z) {
  float want = m_atan2f(-(x - sk->pos.x), -(z - sk->pos.z));
  float err = want - heading(sk);
  while (err > M_PI_F) err -= 2.0f * M_PI_F;
  while (err < -M_PI_F) err += 2.0f * M_PI_F;
  return err;
}

/* LEFT/RIGHT to steer toward (x, z), with a dead band. */
static buttons_t bot_steer(const skater_t *sk, float x, float z, float band) {
  float err = bot_aim_err(sk, x, z);
  return err > band ? BTN_LEFT : err < -band ? BTN_RIGHT : 0;
}

static void bot_to(bot_t *b, int phase) {
  b->phase = phase;
  b->t = 0;
}

/* A line on flat ground, toward the far end of the corridor: push up to
 * speed, kickflip, land into a manual (2 held through the landing),
 * balance it for `manual_frames`, kickflip out of it, up to `links` times
 * (fewer if the end is near), then land clean and roll away (the combo
 * scores). Then a powerslide to a stop, a pivot toward the other end,
 * and again.
 * links = 0: single kickflips. */
static buttons_t line_bot(bot_t *b, const skater_t *sk, int links,
                          int manual_frames) {
  buttons_t held = 0;
  bool pushing = sk->push_t >= 0.0f;
  if (pushing && !b->was_pushing) b->pushes++;
  b->was_pushing = pushing;
  b->t++;
  float tx = b->to_b ? b->bx : b->ax, tz = b->to_b ? b->bz : b->az;
  float dx = tx - sk->pos.x, dz = tz - sk->pos.z;
  float left = sqrtf(dx * dx + dz * dz); /* m to the end */
  switch (b->phase) {
    case BOT_PUSH:
      held |= bot_steer(sk, tx, tz, 0.05f);
      if (skater_speed(sk) < 5.0f && b->pushes < 6) {
        if (!pushing) held |= BTN_OK;
      } else if (!pushing && sk->grounded && b->t > 2) {
        bot_to(b, BOT_POP);
        b->links = 0;
      }
      break;
    case BOT_POP: /* 2 -> 7 from rolling */
      held |= bot_key(sk, b->t == 1 ? 2 : 7);
      if (b->t >= 2) bot_to(b, BOT_AIR);
      break;
    case BOT_AIR:
      if (b->links < links && left > 9.0f)
        held |= bot_key(sk, 2); /* land in a manual */
      if (sk->grounded && b->t > 3) {
        if (sk->manual) {
          held |= bot_key(sk, 2);
          bot_to(b, BOT_MANUAL);
        } else {
          bot_to(b, BOT_ROLL);
        }
      }
      break;
    case BOT_MANUAL:
      held |= bot_key(sk, 2) | bot_balance(sk);
      if (b->t >= manual_frames) bot_to(b, BOT_OUT);
      if (!sk->manual) bot_to(b, BOT_ROLL);
      break;
    case BOT_OUT: /* 2 let go onto 7: kickflip out of the manual */
      held |= bot_key(sk, 7) | bot_balance(sk);
      b->links++;
      bot_to(b, BOT_AIR);
      break;
    case BOT_ROLL:
      held |= bot_steer(sk, tx, tz, 0.05f);
      if (b->t > 10 && (left < 6.0f || b->t > 60)) {
        b->lines++;
        b->pushes = 0;
        b->to_b = !b->to_b;
        bot_to(b, BOT_TURN);
      } else if (b->t > 10 && skater_speed(sk) < 2.5f) {
        b->pushes = 0;
        bot_to(b, BOT_PUSH); /* room left: another line this way */
      }
      break;
    case BOT_TURN: /* powerslide to a stop, pivot toward the other end */
      held |= BTN_DOWN;
      if (skater_speed(sk) < 0.3f) {
        held |= bot_steer(sk, tx, tz, 0.0f);
        if (fabsf(bot_aim_err(sk, tx, tz)) < 0.12f) {
          b->pushes = 0;
          bot_to(b, BOT_PUSH);
          held &= ~(buttons_t)(BTN_DOWN | BTN_LEFT | BTN_RIGHT);
        }
      }
      break;
  }
  return held;
}

/* A session in a round bowl: in through the centre, pushing on the flat
 * (the auto-pump does the rest); each air off a wall a kickflip, then
 * an indy (0 + 6) held until coming down. Returns the frame it completed
 * on (-1: not), the score (*result), the airs and the bails. */
static int run_bowl_bot(int ch, float cx, float cz, int frames,
                        uint32_t *result, int *airs, int *bails) {
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  int done_at = -1, air_t = 0;
  *result = 0;
  *airs = 0;
  for (int f = 0; f < frames && done_at < 0; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    bool air = !sk->grounded && sk->grind < 0 && !skater_bailing(sk);
    air_t = air ? air_t + 1 : 0;
    if (air_t == 1) (*airs)++;
    if (sk->grounded) {
      bool flat = sk->up.y > 0.95f;
      if (flat && skater_speed(sk) < 9.0f && sk->push_t < 0.0f)
        held |= BTN_OK;
      /* on the flat, heading for the centre until past it */
      float dx = cx - sk->pos.x, dz = cz - sk->pos.z;
      if (flat && dx * sk->vel.x + dz * sk->vel.z > 0.0f &&
          dx * dx + dz * dz > 1.0f)
        held |= bot_steer(sk, cx, cz, 0.05f);
    } else if (air) {
      if (air_t <= 2 && sk->vel.y > 0.0f)
        held |= bot_key(sk, air_t == 1 ? 2 : 7); /* kickflip */
      else if (air_t > 14 && sk->vel.y > -4.0f)
        held |= BTN_NUM(0) | BTN_NUM(6); /* indy */
    }
    if (getenv("BOT_TRACE"))
      printf("%d: x %.1f y %.1f z %.1f v %.1f g%d air %d bails %u total "
             "%u keys %x\n", f, sk->pos.x, sk->pos.y, sk->pos.z,
             skater_speed(sk), sk->grounded, air_t, sk->bails,
             game_tricks()->total, held);
    play_frame(held, f);
    if (game_chal()->active == ch) *result = game_chal()->result;
    if (game_save()->done >> ch & 1u) done_at = f;
  }
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
  return done_at;
}

/* A handrail down a stair set, the way a player rides it: steer onto
 * its line along (x = rx) heading +z, pushing, ollie (2 -> 8) when z
 * reaches pop_z, balance to the end, roll away. Returns the frame it
 * completed on (-1: not) and the bails. */
static int run_rail_bot(int ch, float rx, float pop_z, int frames,
                        int *bails) {
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  int done_at = -1, flick = -1;
  for (int f = 0; f < frames && done_at < 0; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    if (flick < 0 && sk->grounded) {
      /* onto the line 2 m before the pop, then along it */
      float tz = sk->pos.z < pop_z - 2.5f ? pop_z - 2.0f : pop_z + 10.0f;
      held |= bot_steer(sk, rx, tz, 0.02f);
      if (skater_speed(sk) < 4.0f && sk->push_t < 0.0f) held |= BTN_OK;
      if (sk->pos.z >= pop_z) flick = 0;
    }
    if (flick >= 0 && flick < 2) held |= bot_key(sk, flick++ == 0 ? 2 : 8);
    if (sk->grind >= 0) held |= bot_balance(sk);
    if (getenv("BOT_TRACE"))
      printf("%d: x %.2f y %.2f z %.2f v %.1f g%d grind %d bal %.2f bails %u "
             "keys %x\n", f, sk->pos.x, sk->pos.y, sk->pos.z, skater_speed(sk),
             sk->grounded, sk->grind, sk->bal.x, sk->bails, held);
    play_frame(held, f);
    if (game_save()->done >> ch & 1u) done_at = f;
  }
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
  return done_at;
}

/* Runs challenge `ch` with line_bot between (ax, az) and (bx, bz) for up
 * to `frames`; returns the frame it completed on (-1: not), the points
 * (score) or best combo so far (*result) and the bails. */
static int run_line_bot(int ch, float ax, float az, float bx, float bz,
                        int links, int manual_frames, int frames,
                        uint32_t *result, int *bails) {
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  bot_t b = {0};
  b.ax = ax, b.az = az, b.bx = bx, b.bz = bz;
  b.to_b = true;
  int done_at = -1;
  *result = 0;
  for (int f = 0; f < frames && done_at < 0; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = line_bot(&b, sk, links, manual_frames);
    if (getenv("BOT_TRACE"))
      printf("%d: ph %d x %.1f y %.1f z %.1f v %.1f g%d man %d bal %.2f "
             "bails %u total %u res %u keys %x\n", f, b.phase, sk->pos.x,
             sk->pos.y, sk->pos.z, skater_speed(sk), sk->grounded, sk->manual,
             sk->bal.x, sk->bails, game_tricks()->total, game_chal()->result,
             held);
    play_frame(held, f);
    if (game_chal()->active == ch) *result = game_chal()->result;
    if (game_save()->done >> ch & 1u) done_at = f;
  }
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
  return done_at;
}

/* The storm drain's challenges: OVER THE TOP (ride the drain, carve hard
 * once in the full pipe; going straight through, never) and DRAIN RUN (a
 * good push makes it in time; a nudge doesn't). */
static void test_drain_challenges(void) {
  const int over = city_challenge("OVER THE TOP");
  CHECK(over >= 0);
  for (int k = 0; k < 2; k++) {
    s_save_len = 0;
    title_init(0);
    game_debug_challenge(over);
    int done_at = -1, steer = -1;
    for (int f = 0; f < 60 * RENDER_HZ && done_at < 0; f++) {
      const skater_t *sk = game_skater();
      buttons_t held = sk->pos.z < 30.0f && sk->grounded ? BTN_OK : 0;
      if (steer < 0 && sk->pos.x > 86.0f && sk->pos.z > 95.0f) steer = f;
      if (k == 0 && steer >= 0 && f - steer < 15) held |= BTN_RIGHT;
      game_frame(held);
      if (game_save()->done >> over & 1u) done_at = f;
    }
    printf("drain: over the top %s: %d", k ? "(straight)" : "(carving)",
           done_at);
    if (k == 0) proved("OVER THE TOP", done_at > 0);
    else CHECK(done_at < 0);
    printf(", ");
  }
  const int run = city_challenge("DRAIN RUN");
  CHECK(run >= 0);
  int at[2];
  for (int k = 0; k < 2; k++) {
    s_save_len = 0;
    title_init(0);
    game_debug_challenge(run);
    at[k] = -1;
    for (int f = 0; f < 40 * RENDER_HZ && at[k] < 0; f++) {
      const skater_t *sk = game_skater();
      const float until = k == 0 ? 30.0f : 22.3f;
      game_frame(sk->pos.z < until && sk->grounded ? BTN_OK : 0);
      if (game_save()->done >> run & 1u) at[k] = f;
    }
  }
  printf("drain run: %.1f s (a nudge: %d)\n", at[0] / (float)RENDER_HZ, at[1]);
  proved("DRAIN RUN", at[0] > 0);
  CHECK(at[1] < 0);
  park_set_level(&k_level_lab);
}

/* Each skatepark challenge can be done the way a player would. */
static void test_park_challenges(void) {
  /* BIG JUMP: two pushes on the roll-in deck, drop, fly the gap. */
  /* BIG JUMP: one push on the roll-in deck is enough; so are more (as
   * many as fit on the deck), without overshooting the landing. */
  int f = -1;
  printf("park: BIG JUMP lands at x");
  for (int pushes = 1; pushes <= 3; pushes++) {
    float land_x;
    int bails;
    int done = big_jump_run(pushes, &land_x, &bails);
    printf(" %.1f (%d push%s)", land_x, pushes, pushes > 1 ? "es" : "");
    CHECK(done > 0 && bails == 0);
    /* on the table (149.5..153.5) or its landing (to 159.5), with room */
    CHECK(land_x > 150.0f && land_x < 158.0f);
    if (pushes == 1) f = done;
    if (pushes == 1) proved("BIG JUMP", done > 0);
  }
  printf(", done at frame %d with one push", f);
  /* LONG RAIL: run up along the rail's line, ollie on, balance to the
   * far end. */
  drive_t rail = {city_challenge("LONG RAIL"), 117.0f, 118.6f, 2, 8, 0, 400};
  f = drive_challenge(&rail);
  proved("LONG RAIL", f > 0);
  printf(", LONG RAIL at %d", f);
  /* BOWL GRAB: drop in from the deck, push across the flat, air out of
   * the far wall, indy (0 + 6) on the way up, let go before landing. */
  int ch = city_challenge("BOWL GRAB");
  CHECK(ch >= 0);
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  f = -1;
  float max_y = 0.0f;
  for (int i = 0; i < 600 && f < 0; i++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    bool flat = sk->grounded && sk->up.y > 0.95f;
    if (flat && (sk->pos.y > -0.5f || sk->vel.z > 0.0f)) held |= BTN_OK;
    if (!sk->grounded && sk->grind < 0 && sk->pos.y > 0.2f && sk->vel.y > -3.0f)
      held |= BTN_NUM(0) | BTN_NUM(6);
    if (sk->pos.y > max_y) max_y = sk->pos.y;
    if (getenv("DRIVE_DUMP")) printf("held %d %u\n", i, held);
    play_frame(held, i);
    if (game_save()->done >> ch & 1u) f = i;
  }
  CHECK(f > 0);
  proved("BOWL GRAB", f > 0);
  printf(", BOWL GRAB at %d (%.1f m above the ground)", f, max_y);
  /* PARK SESSION: combo lines on the flat inside the gate (toward the
   * funbox and back). */
  uint32_t r;
  int bails;
  f = run_line_bot(city_challenge("PARK SESSION"), 118.0f, 0.0f, 144.0f,
                   0.0f, 2, 30, 30 * 120, &r, &bails);
  proved("PARK SESSION", f > 0);
  CHECK(bails == 0);
  printf(", PARK SESSION at %d (%.0f s of 120)\n", f, f / 30.0f);
  park_set_level(&k_level_lab);
}

/* ------------------------------------------------- roads and jumps ---- */

static int city_gap(const char *name) {
  for (int i = 0; i < k_level_city.n_gaps; i++)
    if (!strcmp(k_level_city.gaps[i].name, name)) return i;
  return -1;
}

/* A straight ride from (x, y, z) facing yaw (radians; no steering): `pushes`
 * pushes (all of them if < 0: OK held throughout) while push(sk) allows,
 * until done(sk) or `frames`. Reports the frames taken, the speed then,
 * the first landing after an air (*land: x and z), the bails and whether
 * the gap `gap` was cleared. */
typedef bool (*where_fn)(const skater_t *sk);
typedef struct {
  int frames, bails, grinds;
  float speed, top_speed, land_x, land_z, air_y;
  bool gap;
} ride_t;
static ride_t ride_line(float x, float y, float z, float yaw, int pushes,
                        where_fn push, where_fn done, int frames, int gap) {
  ride_t r = {0};
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  game_debug_place(x, y, z, yaw);
  int started = 0;
  bool was_pushing = false, flew = false, landed = false;
  int f;
  for (f = 0; f < frames; f++) {
    const skater_t *sk = game_skater();
    bool pushing = sk->push_t >= 0.0f;
    if (pushing && !was_pushing) started++;
    was_pushing = pushing;
    buttons_t held = 0;
    if ((pushes < 0 || (started < pushes && !pushing)) && push(sk))
      held = BTN_OK;
    game_frame(held);
    if (getenv("RIDE_TRACE") && f % 10 == 0)
      printf("  %d: %.1f %.1f %.1f v %.1f g%d grind %d bails %u\n", f,
             sk->pos.x, sk->pos.y, sk->pos.z, skater_speed(sk), sk->grounded,
             sk->grind, sk->bails);
    float sp = skater_speed(sk);
    if (sp > r.top_speed) r.top_speed = sp;
    if (!sk->grounded && sk->grind < 0) {
      flew = true;
      if (sk->pos.y > r.air_y) r.air_y = sk->pos.y;
    }
    if (flew && !landed && (sk->grounded || sk->grind >= 0)) {
      landed = true;
      r.land_x = sk->pos.x;
      r.land_z = sk->pos.z;
    }
    if (gap >= 0 && game_chal()->last_gap == gap) r.gap = true;
    if (done(sk)) break;
  }
  r.frames = f;
  r.speed = skater_speed(game_skater());
  r.bails = (int)game_skater()->bails;
  r.grinds = (int)game_skater()->grinds;
  return r;
}

static bool always(const skater_t *sk) { (void)sk; return true; }
static bool east_hilltop(const skater_t *sk) { return sk->pos.z < -42.0f; }
static bool west_hilltop(const skater_t *sk) { return sk->pos.z > 42.0f; }
static bool east_hill_foot(const skater_t *sk) { return sk->pos.z > -19.0f; }
static bool west_on_top(const skater_t *sk) { return sk->pos.z > 40.0f; }
static bool west_run_out(const skater_t *sk) { return sk->pos.z < 2.0f; }
static bool on_launch_deck(const skater_t *sk) { return sk->pos.x < -188.0f; }
static bool launch_done(const skater_t *sk) { return sk->pos.x > -140.0f; }
static bool before_rail_gap(const skater_t *sk) { return sk->pos.x < 156.0f; }
static bool rail_gap_done(const skater_t *sk) { return sk->pos.x > 180.0f; }

/* The roads' hills feel right: pushing (OK held) gets up each climb in
 * a few seconds; rolling from a stop at the top of each descent arrives
 * fast. The jumps: HILL GAP (west road) and the LAUNCH (mega area) are
 * cleared from a standing start at the top, with a push or two; the
 * RAIL GAP (skatepark) at pushing speed. No bails anywhere. */
/* The road drops: from a hilltop's straight, `pushes` pushes then coast
 * off its end over the kicker and down the landing ramp, until past
 * `end_x` (or 15 s). Reports where it first landed (0: never flew), the
 * longest air, whether it got past end_x, the bails, the gap scored. */
static void road_drop(float x, float y, float z, float yaw, int pushes,
                      float end_x, float *land_x, float *air_s, bool *past,
                      int *bails, const char **gap) {
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  game_debug_place(x, y, z, yaw);
  int air_t = 0, best = 0;
  float dir = end_x > x ? 1.0f : -1.0f;
  *land_x = 0.0f;
  *gap = "-";
  *past = false;
  for (int f = 0; f < 30 * 15 && !*past; f++) {
    const skater_t *sk = game_skater();
    bool air = !sk->grounded && sk->grind < 0 && !skater_bailing(sk);
    buttons_t held = 0;
    if (air) {
      air_t++;
    } else {
      if (air_t > 3 && *land_x == 0.0f) *land_x = sk->pos.x;
      if (air_t > best) best = air_t;
      air_t = 0;
      if ((int)sk->pushes < pushes && sk->push_t < 0.0f) held = BTN_OK;
    }
    game_frame(held);
    if (game_chal()->last_gap >= 0)
      *gap = k_level_city.gaps[game_chal()->last_gap].name;
    *past = (game_skater()->pos.x - end_x) * dir > 0.0f;
  }
  *air_s = (float)best / 30.0f;
  *bails = (int)game_skater()->bails;
}

/* PARK DROP and MEGA DROP: off the end of each road's hilltop, through
 * the hedge, down a landing ramp into the area below. No run-up bails
 * (one or two pushes don't get over the kicker); from three it flies,
 * lands on the ramp, rolls on into the area and scores the gap. */
static void test_road_drops(void) {
  static const struct {
    const char *name;
    float x, y, z, yaw, ramp0, ramp1; /* ramp: its x range */
  } k_drops[] = {
      {"PARK DROP", 80.0f, 2.5f, -46.0f, -0.5f * M_PI_F, 111.0f, 127.0f},
      {"MEGA DROP", -80.0f, 4.0f, 43.0f, 0.5f * M_PI_F, -127.0f, -111.0f},
  };
  for (int d = 0; d < 2; d++) {
    printf("%s:", k_drops[d].name);
    float end_x = d == 0 ? 130.0f : -128.0f;
    for (int pushes = 1; pushes <= 5; pushes++) {
      float land_x, air;
      int bails;
      bool past;
      const char *gap;
      road_drop(k_drops[d].x, k_drops[d].y, k_drops[d].z, k_drops[d].yaw,
                pushes, end_x, &land_x, &air, &past, &bails, &gap);
      printf(" %d: %.1f s air, lands x %.1f, %s%s;", pushes, air, land_x,
             gap, bails ? ", BAIL" : "");
      CHECK(bails == 0);
      /* the PARK DROP comes down inside the park's fence */
      if (d == 0) CHECK(game_skater()->pos.z > -49.6f);
      if (pushes >= 3) {
        CHECK(past && !strcmp(gap, k_drops[d].name));
        CHECK(land_x >= k_drops[d].ramp0 && land_x <= k_drops[d].ramp1);
      }
    }
    printf("\n");
  }
  /* The quarter pipe in the mega area's back wall, beside the MEGA
   * DROP's landing: rolling down the arch pipe and out of its bottom end
   * into it, the rider rides up it and comes back down, back toward the
   * pipe. */
  for (int run = 0; run < 2; run++) {
    /* from 20 m or 55 m up the pipe: the second fast enough to air */
    float x0 = run ? -185.0f : -150.0f;
    s_save_len = 0;
    title_init(0);
    game_start_level("city");
    game_debug_place(x0, 4.0f * (-130.0f - x0) / 60.0f, 37.5f,
                     -0.5f * M_PI_F);
    float top = 0.0f;
    bool back = false;
    for (int f = 0; f < 30 * 15 && !back; f++) {
      const skater_t *sk = game_skater();
      buttons_t held = (int)sk->pushes < 3 && sk->push_t < 0.0f ? BTN_OK : 0;
      game_frame(held);
      if (sk->pos.x > -117.0f && sk->pos.y > top) top = sk->pos.y;
      back = top > 0.0f && sk->pos.x < -125.0f && sk->vel.x < 0.0f;
    }
    printf("back wall quarter pipe, from x %.0f: up %.1f m (coping "
           "3.3), %s, %u bails\n", x0, top,
           back ? "back toward the pipe" : "not back", game_skater()->bails);
    CHECK(back && top > 1.0f && game_skater()->bails == 0);
  }
  park_set_level(&k_level_lab);
}

static void test_city_roads(void) {
  ride_t up = ride_line(77.0f, 0.0f, -6.0f, 0.0f, -1, always, east_hilltop,
                        900, -1);
  printf("roads: east climb (2.5 m, 4.8 deg) pushing %.1f s, %.1f m/s at the "
         "top", up.frames / 30.0f, up.speed);
  CHECK(up.frames < 300 && up.bails == 0 && up.speed > 4.0f);
  ride_t upw = ride_line(-77.0f, 0.0f, 6.0f, M_PI_F, -1, always,
                         west_hilltop, 900, -1);
  printf("; west climb (4 m, 7.6 deg) %.1f s, %.1f m/s", upw.frames / 30.0f,
         upw.speed);
  CHECK(upw.frames < 300 && upw.bails == 0 && upw.speed > 4.0f);
  ride_t down = ride_line(104.5f, 2.5f, -44.0f, M_PI_F, 1, always,
                          east_hill_foot, 600, -1);
  printf("; east descent (7.1 deg) after one push on top: %.1f m/s at the "
         "foot\n", down.speed);
  CHECK(down.bails == 0 && down.speed > 5.5f);

  int hg = city_gap("HILL GAP");
  CHECK(hg >= 0);
  printf("roads: HILL GAP");
  for (int pushes = 1; pushes <= 3; pushes++) {
    ride_t r = ride_line(-104.5f, 4.0f, 47.0f, 0.0f, pushes, west_on_top,
                         west_run_out, 600, hg);
    printf(" %d push%s: %.1f m/s, lands z %.1f, %.1f m up%s;", pushes,
           pushes == 1 ? "" : "es", r.top_speed, r.land_z, r.air_y,
           r.gap ? "" : " (short)");
    CHECK(r.bails == 0);
    CHECK(r.gap);
  }
  printf("\n");

  int lg = city_gap("LAUNCH");
  CHECK(lg >= 0);
  printf("mega: LAUNCH");
  for (int pushes = 1; pushes <= 3; pushes++) {
    ride_t r = ride_line(-195.0f, 5.0f, 15.0f, -0.5f * M_PI_F, pushes,
                         on_launch_deck, launch_done, 600, lg);
    printf(" %d push%s: %.1f m/s, lands x %.1f, %.1f m up%s;", pushes,
           pushes == 1 ? "" : "es", r.top_speed, r.land_x, r.air_y,
           r.gap ? "" : " (short)");
    CHECK(r.bails == 0 && r.gap);
  }
  printf("\n");

  int rg = city_gap("RAIL GAP");
  CHECK(rg >= 0);
  printf("park: RAIL GAP");
  for (int pushes = 2; pushes <= 5; pushes++) {
    ride_t r = ride_line(130.0f, 0.0f, 11.0f, -0.5f * M_PI_F, pushes, before_rail_gap,
                         rail_gap_done, 600, rg);
    printf(" %d pushes: %.1f m/s, lands x %.1f%s;", pushes, r.top_speed,
           r.land_x, r.gap ? "" : " (on the table)");
    CHECK(r.bails == 0);
    if (pushes >= 4) CHECK(r.gap); /* full pushing speed */
  }
  printf("\n");
  park_set_level(&k_level_lab);
}

/* Grabbing on the way up and letting go just past the top, the way a
 * player would: an indy (0 + 6) from 0.15 s into an air until falling at
 * 1 m/s. */
static buttons_t air_grab(const skater_t *sk) {
  if (sk->grounded || sk->grind >= 0 || skater_bailing(sk)) return 0;
  if (sk->air_time > 0.15f && sk->vel.y > -1.0f)
    return BTN_NUM(0) | BTN_NUM(6);
  return 0;
}

/* Big transitions with no pump key: rolled into fast, each air a grab,
 * the auto-pump builds the airs. The big bowl (4.5 m + 0.5 vert): pushes
 * on the ground behind the deck, rolls in through the middle, no
 * steering. The highest the rider gets above the coping in each 10 s,
 * the top speed, bails. */
static void big_bowl_session(float seconds, float peak[3], float *top_speed,
                             int *bails, uint32_t *pumps) {
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  game_debug_place(-215.0f, 0.0f, 6.0f, M_PI_F); /* facing the bowl */
  peak[0] = peak[1] = peak[2] = -99.0f;
  *top_speed = 0.0f;
  for (int f = 0; f < (int)(seconds * 30.0f); f++) {
    const skater_t *sk = game_skater();
    buttons_t held = air_grab(sk);
    if (sk->pos.z < 17.0f && sk->grounded && sk->up.y > 0.99f &&
        sk->pos.y > -0.1f && skater_speed(sk) < 8.0f && sk->pushes < 4)
      held |= BTN_OK;
    game_frame(held);
    int k = f / 300 < 3 ? f / 300 : 2;
    if (sk->pos.y > peak[k]) peak[k] = sk->pos.y;
    if (skater_speed(sk) > *top_speed) *top_speed = skater_speed(sk);
    if (getenv("PUMP_TRACE") && f % 15 == 0)
      printf("  %d: %.1f %.1f %.1f v %.1f g%d up %.2f\n", f, sk->pos.x,
             sk->pos.y, sk->pos.z, skater_speed(sk), sk->grounded, sk->up.y);
  }
  *bails = (int)game_skater()->bails;
  *pumps = game_skater()->pumps;
}

static void test_big_ramps_session(void) {
  float pk[3], top;
  int bails;
  uint32_t pumps;
  big_bowl_session(30.0f, pk, &top, &bails, &pumps);
  printf("big bowl, rolled in, a grab each air: above the coping by %.1f / "
         "%.1f / %.1f m (each 10 s), top %.1f m/s, %u pumps, %d bails\n",
         pk[0], pk[1], pk[2], top, pumps, bails);
  CHECK(bails == 0 && pk[2] > 2.0f && pumps >= 6);

  /* The arch pipe, on its slope: drop in from the north wall's deck at
   * the top end (its lift's spawn), carve from wall to wall down it, a
   * grab on each air. */
  const lvl_spawn_t *top_sp = NULL;
  for (int i = 0; i < k_level_city.n_spawns; i++)
    if (!strcmp(k_level_city.spawns[i].name, "pipetop"))
      top_sp = &k_level_city.spawns[i];
  CHECK(top_sp != NULL);
  if (!top_sp) return;
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  game_debug_place(top_sp->x, top_sp->y, top_sp->z, M_PI_F);
  int pushes = 0, walls = 0, f;
  bool was_pushing = false;
  float tz = 50.0f, best = -99.0f, exit_speed = 0.0f;
  for (f = 0; f < 60 * 30; f++) {
    const skater_t *sk = game_skater();
    if (sk->pos.x > -129.0f) {
      exit_speed = skater_speed(sk);
      break;
    }
    bool pushing = sk->push_t >= 0.0f;
    if (pushing && !was_pushing) pushes++;
    was_pushing = pushing;
    buttons_t held = air_grab(sk);
    if (pushes < 1 && !pushing && sk->pos.y > 8.0f) held |= BTN_OK;
    /* the far wall reached and coming back: aim at the other one */
    if ((tz > 40.0f && sk->pos.z > 44.0f && sk->vel.z < 0.0f) ||
        (tz < 40.0f && sk->pos.z < 34.0f && sk->vel.z > 0.0f)) {
      tz = tz > 40.0f ? 28.0f : 50.0f;
      walls++;
    }
    if (sk->grounded && sk->up.y > 0.99f && sk->pos.x > -190.0f &&
        skater_speed(sk) > 1.0f) {
      /* by the direction of travel (rolling fakie turns the same way) */
      float want = m_atan2f(-5.0f, -(tz - sk->pos.z));
      float err = want - m_atan2f(-sk->vel.x, -sk->vel.z);
      while (err > M_PI_F) err -= 2.0f * M_PI_F;
      while (err < -M_PI_F) err += 2.0f * M_PI_F;
      if (err > 0.08f) held |= BTN_LEFT;
      if (err < -0.08f) held |= BTN_RIGHT;
    }
    game_frame(held);
    if (sk->pos.x > -190.0f && sk->pos.x < -130.0f) {
      float coping = 4.0f * (-130.0f - sk->pos.x) / 60.0f + 5.0f;
      if (sk->pos.y - coping > best) best = sk->pos.y - coping;
    }
    if (getenv("PUMP_TRACE") && f % 15 == 0)
      printf("  %d: %.1f %.1f %.1f v %.1f g%d tz %.0f\n", f, sk->pos.x,
             sk->pos.y, sk->pos.z, skater_speed(sk), sk->grounded, tz);
  }
  bails = (int)game_skater()->bails;
  printf("arch pipe (sloped): %d walls in %.1f s, best air %.1f m above the "
         "coping, out at %.1f m/s, %u pumps, %d bails\n", walls, f / 30.0f,
         best, exit_speed, game_skater()->pumps, bails);
  CHECK(bails == 0 && best > 1.0f);
  park_set_level(&k_level_lab);
}

/* The mega ramp: MEGA GAP straight down the run; GIANT GRAB with an indy
 * held over the giant quarter pipe's coping. */
static void test_mega_challenges(void) {
  drive_t gap = {city_challenge("MEGA GAP"), -273.0f, 0.0f, 0, 0, 0, 400};
  int f = drive_challenge(&gap);
  proved("MEGA GAP", f > 0);
  printf("mega: MEGA GAP done at frame %d", f);
  int ch = city_challenge("GIANT GRAB");
  CHECK(ch >= 0);
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  f = -1;
  float top = 0.0f;
  for (int i = 0; i < 700 && f < 0; i++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    if (sk->pos.x < -273.0f && sk->grounded) held |= BTN_OK;
    /* over the giant quarter (x > -172), rising: grab */
    if (!sk->grounded && sk->pos.x > -172.0f && sk->pos.y > 7.2f &&
        sk->vel.y > -2.0f)
      held |= BTN_NUM(0) | BTN_NUM(6);
    if (sk->pos.x > -172.0f && sk->pos.y > top) top = sk->pos.y;
    play_frame(held, i);
    if (game_save()->done >> ch & 1u) f = i;
  }
  CHECK(f > 0);
  proved("GIANT GRAB", f > 0);
  printf(", GIANT GRAB at %d (%.1f m up)", f, top);
  /* BIG BOWL SESSION: through the middle, a kickflip and an indy on each
   * air; the auto-pump builds the airs. */
  uint32_t r;
  int airs, bails;
  f = run_bowl_bot(city_challenge("BIG BOWL SESSION"), -215.0f, 30.0f,
                   30 * 90, &r, &airs, &bails);
  proved("BIG BOWL SESSION", f > 0);
  CHECK(bails == 0);
  printf(", BIG BOWL SESSION at %d (%.0f s of 90, %d airs)\n", f, f / 30.0f,
         airs);
  park_set_level(&k_level_lab);
}

/* The mega ramp ridden from the tower with `pushes` pushes and no
 * steering, for `seconds`: after turning round on the giant quarter, how
 * far back west the rider gets (min x), the bails, and minus the lowest
 * height while back over the deck or the gap. */
static void mega_rollback(int pushes, float seconds,
                          float *min_back_x, int *bails, float *max_back_y) {
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  const lvl_spawn_t *top = &k_level_city.spawns[k_level_city.lifts[0].spawn];
  game_debug_place(top->x, top->y, top->z, top->yaw);
  int started = 0;
  bool was_pushing = false, turned = false;
  *min_back_x = 1e9f;
  *max_back_y = -1e9f;
  for (int f = 0; f < (int)(seconds * 30.0f); f++) {
    const skater_t *sk = game_skater();
    bool pushing = sk->push_t >= 0.0f;
    if (pushing && !was_pushing) started++;
    was_pushing = pushing;
    buttons_t held = started < pushes && !pushing && sk->pos.x < -270.0f
                         ? BTN_OK : 0;
    game_frame(held);
    if (sk->pos.x > -175.0f && sk->vel.x < 0.0f) turned = true;
    if (turned && sk->pos.x < *min_back_x) *min_back_x = sk->pos.x;
    /* lowest point while back over the deck or the gap (x < -199) */
    if (turned && sk->pos.x < -199.0f && -sk->pos.y > *max_back_y)
      *max_back_y = -sk->pos.y;
    if (getenv("MEGA_TRACE") && f % 6 == 0)
      printf("%d: x %.1f y %.1f z %.1f vx %.1f vy %.1f g%d bails %u\n", f,
             sk->pos.x, sk->pos.y, sk->pos.z, sk->vel.x, sk->vel.y,
             sk->grounded, sk->bails);
  }
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
}

/* Coming back from the giant quarter without steering never takes the
 * rider off the landing deck into the gap: the backstop on the deck's far
 * edge (x -204) sends them back down. No
 * bails: not at the knuckle (the deck's face was a wall there), not on
 * the backstop. */
static void test_mega_rollback(void) {
  printf("mega rollback, furthest back west:");
  for (int run = 0; run < 3; run++) {
    int pushes = 1 + run;
    float min_x, max_y;
    int bails;
    mega_rollback(pushes, 40.0f, &min_x, &bails, &max_y);
    printf(" %d %.1f%s", pushes, min_x, run < 2 ? "," : "\n");
    CHECK(min_x < -190.0f); /* it did come back up the landing */
    /* never past the backstop's coping, never down into the gap */
    CHECK(min_x > -204.0f - BOARD_RADIUS && -max_y > 5.5f);
    CHECK(bails == 0);
  }
}

/* After the challenge riders: the triangle queue's peak in play stays
 * inside the headroom make bench keeps for the fly-through. */
/* The plaza's challenges (STAIR KICKFLIP: test_replay_challenge). The
 * line rider goes back and forth along the open paving north of the
 * plaza spawn (x -14, z 24 .. -4). */
static void test_plaza_challenges(void) {
  uint32_t r;
  int bails;
  /* PLAZA WARM-UP: combo lines do it; single kickflips (no links) can't
   * reach the target in the time. */
  int ch = city_challenge("PLAZA WARM-UP");
  int f = run_line_bot(ch, -14.0f, 24.0f, -14.0f, -4.0f, 2, 30,
                       30 * 120, &r, &bails);
  proved("PLAZA WARM-UP", f > 0);
  CHECK(bails == 0);
  printf("plaza: WARM-UP at %d (%.0f s of %d)", f, f / 30.0f,
         k_level_city.challenges[ch].time_s);
  int single = run_line_bot(ch, -14.0f, 24.0f, -14.0f, -4.0f, 0, 30,
                            30 * 120, &r, &bails);
  CHECK(single < 0 && r < k_level_city.challenges[ch].target);
  printf(" (single kickflips: %lu of %lu)", (unsigned long)r,
         (unsigned long)k_level_city.challenges[ch].target);
  /* COMBO STARTER: kickflip, manual, kickflip... in one combo. */
  f = run_line_bot(city_challenge("COMBO STARTER"), -14.0f, 24.0f, -14.0f,
                   -4.0f, 2, 30, 30 * 120, &r, &bails);
  proved("COMBO STARTER", f > 0);
  CHECK(bails == 0);
  printf(", COMBO STARTER at %d", f);
  /* WEST RAIL: from the platform, onto the handrail's line, ollie on at
   * its top, all the way down. */
  f = run_rail_bot(city_challenge("WEST RAIL"), -27.65f, -27.3f, 600, &bails);
  proved("WEST RAIL", f > 0);
  CHECK(bails == 0);
  printf(", WEST RAIL at %d\n", f);
}

/* Every city challenge was completed by one of the tests above. */
static void test_all_challenges_proved(void) {
  int n = k_level_city.n_challenges;
  for (int i = 0; i < n; i++)
    if (!(s_chal_proved >> i & 1u))
      printf("challenge %s: no test completes it\n",
             k_level_city.challenges[i].name);
  CHECK(s_chal_proved == (1u << n) - 1u);
  printf("challenges: all %d completed by a test\n", n);
}

/* The spillway valley (levels/city.lvl): the city's channel sweep. */
static const lvl_sweep_t *city_channel(void) {
  const level_t *lv = &k_level_city;
  for (int c = 0; c < lv->n_cols; c++)
    if (lv->cols[c].kind == COL_SWEEP && lv->cols[c].sweep->kind == SWEEP_CHANNEL)
      return lv->cols[c].sweep;
  return NULL;
}

/* p in a sweep's frame (park.c sweep_frame, a little past its ends): its
 * path's tangent there, w to its left, s along it. */
static bool sweep_frame_at(const lvl_sweep_t *sw, vec3_t p, float *tx, float *tz,
                           float *w, float *s) {
  for (int i = 0; i < sw->n_pieces; i++) {
    const lvl_piece_t *pc = &sw->pieces[i];
    const float dx = p.x - pc->x, dz = p.z - pc->z;
    float u, ww, ttx, ttz;
    if (pc->k == 0.0f) {
      u = dx * pc->hx + dz * pc->hz;
      ww = dx * pc->hz - dz * pc->hx;
      ttx = pc->hx;
      ttz = pc->hz;
    } else {
      const float sg = pc->k > 0.0f ? 1.0f : -1.0f, R = sg / pc->k;
      const float cx = pc->x + pc->hz * R * sg, cz = pc->z - pc->hx * R * sg;
      const float ax = pc->x - cx, az = pc->z - cz, bx = p.x - cx, bz = p.z - cz;
      const float a = atan2f(az * bx - ax * bz, ax * bx + az * bz);
      u = sg * a * R;
      ww = sg * (R - sqrtf(bx * bx + bz * bz));
      ttx = pc->hx * cosf(a) + pc->hz * sinf(a);
      ttz = -pc->hx * sinf(a) + pc->hz * cosf(a);
    }
    if (u < (i == 0 ? -5.0f : 0.0f) || u > pc->len + (i == sw->n_pieces - 1 ? 5.0f : 0.0f))
      continue;
    *tx = ttx, *tz = ttz, *w = ww, *s = pc->s0 + u;
    return true;
  }
  return false;
}

/* The valley, ridden: from the drain yard a push, the storm drain, then
 * a rider steering down the valley (along its path, back toward its
 * middle) rides all of it into the bowl at its end, no bails, never below
 * its floor; the frames on the way are drawn (the queue peak counts the
 * valley's views). Going straight on, never steering, the rider runs up
 * the first bend's bank and rolls back, never through the surface. */
/* The drop-ins (the city's strips: ramps at any angle, levels/README):
 * a rider put on each one's top, facing down it, a moment's push, kept
 * along it, rides off its foot with no bail, never over its edges. */
static void test_drop_ins(void) {
  const level_t *lv = &k_level_city;
  int n = 0;
  for (int c = 0; c < lv->n_cols; c++) {
    const lvl_sweep_t *sw = lv->cols[c].kind == COL_SWEEP ? lv->cols[c].sweep : NULL;
    if (!sw || sw->kind != SWEEP_STRIP) continue;
    bool seen = false; /* (one collider a piece: each strip once) */
    for (int d = 0; d < c; d++)
      seen |= lv->cols[d].kind == COL_SWEEP && lv->cols[d].sweep == sw;
    if (seen || sw->st[0].y < -20.0f) continue; /* (the channel's features) */
    const lvl_piece_t *p0 = &sw->pieces[0], *pl = &sw->pieces[sw->n_pieces - 1];
    const float L = pl->s0 + pl->len, half = sw->st[0].w[0];
    game_init(0);
    CHECK(game_start_level("city"));
    const float yaw = atan2f(-p0->hx, -p0->hz);
    game_debug_place(p0->x + p0->hx * 0.6f, sw->st[0].y, p0->z + p0->hz * 0.6f, yaw);
    const skater_t *sk = game_skater();
    float s_max = 0.0f, w_max = 0.0f, top = 0.0f;
    bool off = false;
    for (int f = 0; f < 20 * RENDER_HZ && !sk->bails && !off; f++) {
      /* pushed off, and on up to 7 m/s (D5's flat deck) */
      buttons_t held = f < RENDER_HZ / 2 || (sk->grounded && skater_speed(sk) < 7.0f)
                           ? BTN_OK : 0;
      float tx, tz, w, s;
      if (sweep_frame_at(sw, sk->pos, &tx, &tz, &w, &s) && s < L) {
        if (sk->grounded) { /* along it, back toward its middle */
          const float dx = tx + tz * -0.3f * w, dz = tz - tx * -0.3f * w;
          const float cr = sk->fwd.x * dz - sk->fwd.z * dx;
          if (cr < -0.05f) held |= BTN_LEFT;
          else if (cr > 0.05f) held |= BTN_RIGHT;
        }
        if (s > s_max) s_max = s;
        if (fabsf(w) > w_max) w_max = fabsf(w);
      } else if (s_max > L - 1.0f) {
        off = true; /* off its foot */
      }
      game_frame(held);
      if (skater_speed(sk) > top) top = skater_speed(sk);
    }
    /* on over the berm and down into the channel */
    for (int f = 0; f < 3 * RENDER_HZ && off && !sk->bails; f++) game_frame(0);
    printf("%sdrop-in %d: %.0f of %.0f m, %.1f m off its middle (half-width %.1f), "
           "top %.1f m/s, 3 s on at y %.1f, bails %d", n ? ", " : "", n + 1, s_max, L,
           w_max, half, top, sk->pos.y, sk->bails);
    CHECK(off && sk->bails == 0 && w_max < half);
    /* on across the channel, up its south wall (the quarter pipe opposite
     * the drop-ins): an air out of it lands back on it, and the rider rides
     * on back down to the channel's middle (then stops: the north side's
     * banks are another matter) */
    const lvl_sweep_t *ch = city_channel();
    int airs = 0, back = 0;
    float up = 0.0f, coping = 0.0f;
    bool was_ground = sk->grounded, south_air = false;
    if (ch && !sk->grounded) { /* (already up off it) */
      float tx, tz, w, s;
      if (sweep_frame_at(ch, sk->pos, &tx, &tz, &w, &s) && w > 6.0f) {
        south_air = true;
        airs++;
        coping = sk->pos.y;
      }
    }
    for (int f = 0; f < 6 * RENDER_HZ && off && ch && !sk->bails; f++) {
      float tx, tz, w, s;
      const bool in = sweep_frame_at(ch, sk->pos, &tx, &tz, &w, &s);
      if (back && in && sk->grounded && fabsf(w) < 2.0f) break;
      if (was_ground && !sk->grounded && in && w > 6.0f && sk->vel.y > 1.0f) {
        south_air = true;
        airs++;
        coping = sk->pos.y;
      }
      if (south_air && !sk->grounded && sk->pos.y - coping > up) up = sk->pos.y - coping;
      if (south_air && sk->grounded) {
        south_air = false;
        back += in && w > 4.0f;
      }
      was_ground = sk->grounded;
      game_frame(0);
    }
    printf(" (south wall: %d airs, %d back on it, %.1f m up, bails %d)", airs, back, up,
           sk->bails);
    CHECK(sk->bails == 0 && back == airs);
    n++;
  }
  printf("\n");
  CHECK(n >= 1);
}

/* The ground over the storm drain where it's shallow (its top 0.5-1 m
 * down, by the drain yard): ridden across, not into the drain. */
static void test_ground_over_drain(void) {
  float low = 0.0f;
  int bails = 0;
  for (int z = 52; z <= 64; z += 4) {
    game_init(0);
    CHECK(game_start_level("city"));
    game_debug_place(-10.0f, 0.0f, (float)z, atan2f(-1.0f, 0.0f));
    const skater_t *sk = game_skater();
    for (int f = 0; f < 4 * RENDER_HZ && sk->pos.x < 12.0f; f++) {
      game_frame(f % 20 < 10 ? BTN_OK : 0);
      if (sk->pos.y < low) low = sk->pos.y;
    }
    bails += sk->bails;
  }
  printf("ground over the drain: lowest %.2f, bails %d\n", low, bails);
  CHECK(low > -0.05f && bails == 0);
}

static void test_valley(void) {
  const lvl_sweep_t *sw = city_channel();
  CHECK(sw != NULL);
  if (!sw) return;
  const lvl_piece_t *last = &sw->pieces[sw->n_pieces - 1];
  const float L = last->s0 + last->len;
  for (int k = 0; k < 2; k++) {
    game_init(0);
    CHECK(game_start_level("city:drain"));
    const skater_t *sk = game_skater();
    float s_max = 0.0f, min_y = 0.0f, top_speed = 0.0f;
    int bowl_at = -1;
    for (int f = 0; f < 70 * RENDER_HZ && bowl_at < 0 && !sk->bails; f++) {
      buttons_t held = f >= 1 && f < RENDER_HZ ? BTN_OK : 0;
      float tx, tz, w, s;
      const bool in = sk->pos.x < 40.0f && sk->pos.y < -15.0f &&
                      sweep_frame_at(sw, sk->pos, &tx, &tz, &w, &s);
      if (k == 0 && in && sk->grounded) {
        /* aim along the path, back toward its middle */
        const float dx = tx + tz * -0.08f * w, dz = tz - tx * -0.08f * w;
        const float cr = sk->fwd.x * dz - sk->fwd.z * dx;
        if (cr < -0.08f) held |= BTN_LEFT;
        else if (cr > 0.08f) held |= BTN_RIGHT;
      }
      if (k == 0) play_frame(held, f);
      else game_frame(held);
      if (in) {
        if (s > s_max) s_max = s;
        if (sk->pos.y < min_y) min_y = sk->pos.y;
        const float v = skater_speed(sk);
        (void)tx, (void)tz, (void)w;
        if (v > top_speed) top_speed = v;
      }
      if (sk->pos.x < last->x - last->len - 3.0f) bowl_at = f;
    }
    printf("%svalley (%s): %.0f of %.0f m, in the bowl at %.1f s, top speed "
           "%.1f m/s, lowest %.2f, bails %u", k ? ", " : "",
           k ? "straight on" : "steering", s_max, L, bowl_at / (float)RENDER_HZ,
           top_speed, min_y, sk->bails);
    /* steering: all the way, no bail; straight on: up the first bend's
     * bank and back (rolling back into a spill step's riser may bail) */
    CHECK(k || (bowl_at > 0 && sk->bails == 0));
    CHECK(min_y > sw->st[sw->n_stations - 1].y - 0.1f);
  }
  printf("\n");
}

/* A point s m along a sweep's path, w to its left: (x, z), the tangent
 * there (tx, tz) and the stations' height (y: a channel's floor). */
static void sweep_point(const lvl_sweep_t *sw, float s, float w, float *x,
                        float *y, float *z, float *tx, float *tz) {
  int i = 0;
  while (i + 1 < sw->n_pieces && s > sw->pieces[i].s0 + sw->pieces[i].len) i++;
  const lvl_piece_t *pc = &sw->pieces[i];
  const float u = s - pc->s0;
  float cx, cz, hx = pc->hx, hz = pc->hz;
  if (pc->k == 0.0f) {
    cx = pc->x + hx * u, cz = pc->z + hz * u;
  } else {
    const float a = pc->k * u, ca = cosf(a), sa = sinf(a);
    hx = pc->hx * ca + pc->hz * sa, hz = -pc->hx * sa + pc->hz * ca;
    const float ox = pc->x + pc->hz / pc->k, oz = pc->z - pc->hx / pc->k;
    cx = ox - hz / pc->k, cz = oz + hx / pc->k;
  }
  *x = cx + hz * w, *z = cz - hx * w, *tx = hx, *tz = hz;
  int j = 0;
  while (j + 2 < sw->n_stations && sw->st[j + 1].s <= s) j++;
  const lvl_station_t *a = &sw->st[j], *b = &sw->st[j + 1];
  float t = b->s > a->s ? (s - a->s) / (b->s - a->s) : 1.0f;
  t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
  *y = a->y + (b->y - a->y) * t;
}

/* How far (x, y, z) is from city grind segment i. */
static float seg_dist(int i, float x, float y, float z) {
  const lvl_seg_t *g = &k_level_city.segs[i];
  const vec3_t a = v3(g->ax, g->ay, g->az), ab = v3(g->bx - g->ax, g->by - g->ay, g->bz - g->az);
  float t = v3_dot(v3_sub(v3(x, y, z), a), ab) / v3_dot(ab, ab);
  t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
  return v3_length(v3_sub(v3(x, y, z), v3_add(a, v3_scale(ab, t))));
}

/* A rider on the valley's floor s0 m down it, w to the left of its path,
 * facing down it: pushed up to v, kept on the line at w; ollies (2 -> 8)
 * at s_pop (if >= 0) and balances any grind; until s_end. */
typedef struct {
  float s_max, lift, grind_m; /* furthest; highest over the floor; the
                                 longest grind (m) */
  int seg, bails;             /* that grind's segment (-1: none) */
} line_ride_t;
/* ... and from s_pop - 4 m on, steering for w_pop (across onto a
 * feature beside the line: popped at s_pop on the way over). */
static line_ride_t ride_valley_cross(float s0, float w, float v, float s_pop,
                                     float s_end, float w_pop) {
  const lvl_sweep_t *sw = city_channel();
  line_ride_t r = {0.0f, -10.0f, 0.0f, -1, 0};
  float x, y, z, tx, tz;
  sweep_point(sw, s0, w, &x, &y, &z, &tx, &tz);
  game_init(0);
  game_start_level("city");
  game_debug_place(x, y + 0.02f, z, atan2f(-tx, -tz));
  const skater_t *sk = game_skater();
  int flick = -1, seg = -1;
  vec3_t seg_from = sk->pos;
  for (int f = 0; f < 20 * RENDER_HZ && !sk->bails; f++) {
    float ftx, ftz, fw, fs, ax, ay, az, atx, atz;
    if (!sweep_frame_at(sw, sk->pos, &ftx, &ftz, &fw, &fs) || fs > s_end) break;
    if (fs > r.s_max) r.s_max = fs;
    sweep_point(sw, fs, 0.0f, &ax, &ay, &az, &atx, &atz);
    if (sk->pos.y - ay > r.lift) r.lift = sk->pos.y - ay;
    buttons_t held = 0;
    if (sk->grounded && sk->grind < 0 && flick < 0) {
      if (skater_speed(sk) < v && sk->push_t < 0.0f) held |= BTN_OK;
      const float wt = s_pop >= 0.0f && fs >= s_pop - 4.0f ? w_pop : w;
      sweep_point(sw, fs + 5.0f, wt, &ax, &ay, &az, &atx, &atz); /* 5 m on */
      held |= bot_steer(sk, ax, az, 0.02f);
    }
    if (s_pop >= 0.0f && flick < 0 && fs >= s_pop && sk->grounded) flick = 0;
    if (flick >= 0 && flick < 2) held |= bot_key(sk, flick++ == 0 ? 2 : 8);
    if (sk->grind >= 0) {
      held |= bot_balance(sk);
      if (sk->grind != seg) seg = sk->grind, seg_from = sk->pos;
      const float d = v3_length(v3_sub(sk->pos, seg_from));
      if (d > r.grind_m) r.grind_m = d, r.seg = seg;
    } else {
      seg = -1;
      if (flick >= 2 && sk->grounded) flick = 3; /* landed: steer again */
    }
    if (getenv("LINE_TRACE"))
      printf("%d: s %.1f w %.2f y %.2f v %.1f g%d grind %d keys %x\n", f, fs, fw,
             sk->pos.y - ay, skater_speed(sk), sk->grounded, sk->grind, held);
    game_frame(held);
    if (flick == 3 && sk->grounded && sk->grind < 0) flick = -2; /* (once) */
  }
  r.bails = (int)sk->bails;
  return r;
}
static line_ride_t ride_valley_line(float s0, float w, float v, float s_pop,
                                    float s_end) {
  return ride_valley_cross(s0, w, v, s_pop, s_end, w);
}

/* The valley channel's features (levels/city.lvl, phase 3), ridden on
 * their lines by a rider pushed to speed: the kickers off the middle line
 * throw it up, no bail; the funbox carried over its deck; the grinds
 * (the step rail down the spill steps, the floor ledge, the funbox's rail,
 * a spillway divider from its nose, the drain-edge rail) locked onto from
 * an ollie and ridden along. (The middle line's kickers and the drain
 * gaps: test_valley's rider.) */
static void test_valley_features(void) {
  const lvl_sweep_t *sw = city_channel();
  CHECK(sw != NULL);
  if (!sw) return;
  static const struct {
    const char *name;
    float s0, w, v, s_pop, s_end, lift; /* lift: at least this high */
    float rail[3];                      /* a point on its grind (0: none) */
    float grind;                        /* ridden at least this far on it */
  } k[] = {
      {"V3 kicker", 118.0f, 2.4f, 9.0f, -1.0f, 134.0f, 0.5f, {0}, 0.0f},
      {"V5 kicker 2", 228.0f, -1.5f, 9.0f, -1.0f, 244.0f, 0.5f, {0}, 0.0f},
      {"funbox", 210.0f, 2.2f, 6.0f, -1.0f, 233.0f, 0.55f, {0}, 0.0f},
      {"drain gaps", 268.0f, 0.0f, 9.0f, -1.0f, 296.0f, 0.4f, {0}, 0.0f},
      {"step rail", 82.0f, 3.4f, 6.0f, 86.6f, 118.0f, 0.0f, {-27.6f, -24.3f, 152.9f}, 10.0f},
      {"floor ledge", 199.0f, -1.85f, 6.0f, 207.3f, 222.0f, 0.0f, {-144.7f, -38.7f, 159.4f}, 4.0f},
      {"funbox rail", 210.0f, 2.25f, 4.0f, 222.2f, 233.0f, 0.0f, {-157.2f, -39.25f, 165.2f}, 0.8f},
      {"divider", 245.0f, 1.8f, 7.0f, 258.0f, 275.0f, 0.0f, {-192.0f, -42.1f, 179.4f}, 6.0f},
      {"drain rail", 268.0f, 3.95f, 7.0f, 275.2f, 292.0f, 0.0f, {-208.7f, -44.3f, 189.2f}, 8.0f},
  };
  for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
    const line_ride_t r = ride_valley_line(k[i].s0, k[i].w, k[i].v, k[i].s_pop, k[i].s_end);
    /* (its grind: within 0.8 m of the point given: a ledge's either edge) */
    const float off = r.seg >= 0 ? seg_dist(r.seg, k[i].rail[0], k[i].rail[1], k[i].rail[2]) : 99.0f;
    printf("%s%s: to s %.0f, up %.2f, grind %.1f m (%.1f m off), bails %d",
           i ? ", " : "valley features: ", k[i].name, r.s_max, r.lift, r.grind_m,
           k[i].grind > 0.0f ? off : 0.0f, r.bails);
    CHECK(r.bails == 0 && r.s_max >= k[i].s_end - 1.0f);
    CHECK(r.lift >= k[i].lift);
    CHECK(k[i].grind <= 0.0f || (off < 0.8f && r.grind_m >= k[i].grind));
  }
  /* a spillway divider (0.5 m) ollied onto from the lane beside it (w
   * 3.25, between the dividers at 4.875 and 1.625): up onto its top and
   * along it, no bail */
  {
    const line_ride_t r = ride_valley_cross(245.0f, 3.25f, 6.0f, 260.0f, 271.0f, 1.625f);
    printf(", divider from the lane: to s %.0f, up %.2f, grind %.1f m, bails %d", r.s_max,
           r.lift, r.grind_m, r.bails);
    CHECK(r.bails == 0 && r.s_max >= 270.0f && r.lift >= 0.45f);
  }
  printf("\n");
}

/* Down the valley from its head (spawn `valley`) as test_valley's rider
 * (steering along the path, back toward its middle), in challenge ch;
 * with `tricks`, a kickflip off every kicker and an indy when the air
 * hangs. Returns the frame it completed on (-1: not). */
static int run_valley_bot(int ch, bool tricks, int frames, uint32_t *result,
                          int *bails, int *airs) {
  const lvl_sweep_t *sw = city_channel();
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  int done_at = -1, air_t = 0;
  *result = 0;
  *airs = 0;
  for (int f = 0; f < frames && done_at < 0; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = f < RENDER_HZ ? BTN_OK : 0;
    float tx, tz, w, s;
    const bool air = !sk->grounded && sk->grind < 0 && !skater_bailing(sk);
    air_t = air ? air_t + 1 : 0;
    if (air_t == 1 && sk->vel.y > 1.5f) (*airs)++;
    if (sk->grounded && sweep_frame_at(sw, sk->pos, &tx, &tz, &w, &s)) {
      const float dx = tx + tz * -0.08f * w, dz = tz - tx * -0.08f * w;
      const float cr = sk->fwd.x * dz - sk->fwd.z * dx;
      if (cr < -0.08f) held |= BTN_LEFT;
      else if (cr > 0.08f) held |= BTN_RIGHT;
    } else if (tricks && air) {
      static int kick;
      if (air_t == 1) kick = sk->vel.y > 1.5f;
      if (kick && air_t <= 2) held |= bot_key(sk, air_t == 1 ? 2 : 7); /* kickflip */
      else if (kick && air_t > 12 && sk->vel.y > -3.0f)
        held |= BTN_NUM(0) | BTN_NUM(6); /* indy */
    }
    if (getenv("BOT_TRACE"))
      printf("%d: x %.1f y %.1f z %.1f v %.1f g%d air %d bails %u total %u "
             "keys %x\n", f, sk->pos.x, sk->pos.y, sk->pos.z, skater_speed(sk),
             sk->grounded, air_t, sk->bails, game_tricks()->total, held);
    play_frame(held, f);
    if (game_chal()->active == ch) *result = game_chal()->result;
    if (game_save()->done >> ch & 1u) done_at = f;
    if (game_chal()->active != ch && done_at < 0) break; /* failed */
  }
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
  return done_at;
}

/* From a drop-in's top (its challenge's spawn): pushed off along the
 * spawn's heading up to 7 m/s, kept on it; returns the frame challenge
 * ch completed on (-1: not). */
static int run_tower_bot(int ch, int frames, int *bails) {
  const lvl_challenge_t *c = &k_level_city.challenges[ch];
  const lvl_spawn_t *sp = &k_level_city.spawns[c->spawn];
  const float hx = -sinf(sp->yaw), hz = -cosf(sp->yaw);
  s_save_len = 0;
  title_init(0);
  game_debug_challenge(ch);
  int done_at = -1;
  for (int f = 0; f < frames && done_at < 0; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    if (sk->grounded) {
      if (skater_speed(sk) < 7.0f && sk->push_t < 0.0f) held |= BTN_OK;
      /* back onto the line through the spawn, 20 m on */
      const float u = (sk->pos.x - sp->x) * hx + (sk->pos.z - sp->z) * hz + 20.0f;
      held |= bot_steer(sk, sp->x + hx * u, sp->z + hz * u, 0.02f);
    }
    if (getenv("BOT_TRACE"))
      printf("%d: x %.1f y %.1f z %.1f v %.1f g%d bails %u keys %x\n", f, sk->pos.x,
             sk->pos.y, sk->pos.z, skater_speed(sk), sk->grounded, sk->bails, held);
    play_frame(held, f);
    if (game_save()->done >> ch & 1u) done_at = f;
    if (game_chal()->active != ch && done_at < 0) break;
  }
  *bails = (int)game_skater()->bails;
  park_set_level(&k_level_lab);
  return done_at;
}

/* The valley's challenges, done as a player would: VALLEY RUN (top to
 * the bowl, no bail; a bail fails it at once), VALLEY SESSION (tricks
 * off the kickers on the way down), and the drop-ins' big gaps from
 * their towers. */
static void test_valley_challenges(void) {
  uint32_t r;
  int bails, airs;
  int ch = city_challenge("VALLEY RUN");
  int f = run_valley_bot(ch, false, 70 * RENDER_HZ, &r, &bails, &airs);
  proved("VALLEY RUN", f > 0);
  CHECK(bails == 0);
  printf("valley: RUN at %d (%.0f s of %d, %d airs)", f, f / 30.0f,
         k_level_city.challenges[ch].time_s, airs);
  ch = city_challenge("VALLEY SESSION");
  f = run_valley_bot(ch, true, 70 * RENDER_HZ, &r, &bails, &airs);
  proved("VALLEY SESSION", f > 0);
  printf(", SESSION at %d (%.0f s; %lu points, %d airs, %d bails)", f, f / 30.0f,
         (unsigned long)r, airs, bails);
  /* a bail ends VALLEY RUN: the session's rider in the run's challenge */
  static const char *const k_gaps[] = {"SKY GAP", "GIANT GAP", "DOUBLE DROP"};
  for (int i = 0; i < 3; i++) {
    f = run_tower_bot(city_challenge(k_gaps[i]), 30 * RENDER_HZ, &bails);
    proved(k_gaps[i], f > 0);
    CHECK(bails == 0);
    printf(", %s at %d", k_gaps[i], f);
  }
  printf("\n");
}

static void test_play_queue_headroom(void) {
  printf("play: triangle queue peak %lu of R_MAX_TRIS %d, decals %lu of "
         "R_MAX_DECALS %d, over %lu frames\n",
         (unsigned long)s_play_queue_peak, R_MAX_TRIS,
         (unsigned long)s_play_decal_peak, R_MAX_DECALS,
         (unsigned long)s_play_frames_drawn);
  CHECK(s_play_frames_drawn > 200);
  CHECK(s_play_queue_peak <= R_TRIS_HEADROOM * R_MAX_TRIS);
}

/* The lifts: stopping on a pad carries you to the top of its tower (the
 * valley bowl's teleports you back to the drain yard); the pause menu's
 * TELEPORT TO TOP goes to the first one's at once. */
static void test_lift_and_teleport(void) {
  const level_t *lv = &k_level_city;
  /* the mega ramp, the launch, the arch pipe; the storm drain's outfall;
   * the drop-ins' towers D2-D4 and D5's deck */
  CHECK(lv->n_lifts == 8);
  for (int li = 0; li < lv->n_lifts; li++) {
    const lvl_lift_t *l = &lv->lifts[li];
    const lvl_spawn_t *top = &lv->spawns[l->spawn];
    s_save_len = 0;
    title_init(0);
    game_start_level("city");
    /* on the pad: the highest surface under its middle */
    const vec3_t pad = v3((l->x0 + l->x1) * 0.5f, 0.5f, (l->z0 + l->z1) * 0.5f);
    park_hit_t hits[PARK_MAX_HITS];
    float y = -100.0f;
    for (int i = 0, n = park_surfaces(pad, hits, PARK_MAX_HITS); i < n; i++)
      if (hits[i].normal.y > 0.99f && hits[i].point.y > y) y = hits[i].point.y;
    game_debug_place(pad.x, y, pad.z, 0);
    game_frame(0);
    CHECK(game_on_lift());
    int frames = 0;
    while (game_on_lift() && frames < 400) {
      game_frame(BTN_OK); /* no effect while lifted */
      frames++;
    }
    const skater_t *sk = game_skater();
    CHECK(!game_on_lift() && near_eq(sk->pos.y, top->y, 1e-3f) &&
          near_eq(sk->pos.x, top->x, 1e-3f) &&
          near_eq(sk->pos.z, top->z, 1e-3f));
    printf("%s%s %d: %.1f s from %.0f up to %.0f m", li ? ", " : "",
           l->teleport ? "teleport" : "lift", li, frames / 30.0f, y, top->y);
    /* a teleport: a moment's warp, whatever the height */
    CHECK(!l->teleport || frames <= 30);
    /* It stands on the deck (and isn't instantly lifted again). */
    for (int i = 0; i < 10; i++) game_frame(0);
    CHECK(sk->grounded && near_eq(sk->pos.y, top->y, 1e-3f) &&
          !game_on_lift());
  }
  printf("\n");
  const lvl_spawn_t *top = &lv->spawns[lv->lifts[0].spawn];
  /* Teleport: from the plaza, pause, down to TELEPORT TO TOP. */
  title_init(0);
  game_start_level("city");
  game_frame(0);
  game_frame(BTN_BACK);
  game_frame(0);
  game_frame(BTN_DOWN);
  game_frame(0);
  game_frame(BTN_DOWN); /* RESUME, RESTART, TELEPORT TO TOP */
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 1 && near_eq(game_skater()->pos.y, top->y, 1e-3f));
  park_set_level(&k_level_lab);
}

/* Isolated sky-coloured pixels (all four neighbours something else) in
 * rows y0 and below: hairline cracks the sky shows through. */
static int count_cracks(color_t fb[FB_H][FB_W], int y0) {
  const color_t sky = RGB565(150, 190, 230); /* game.c SKY */
  int n = 0;
  for (int y = y0 > 1 ? y0 : 1; y < FB_H - 1; y++)
    for (int x = 1; x < FB_W - 1; x++)
      n += fb[y][x] == sky && fb[y - 1][x] != sky && fb[y + 1][x] != sky &&
           fb[y][x - 1] != sky && fb[y][x + 1] != sky;
  return n;
}

/* The skatepark's bowls are sunk 2 m into the floor: riding in from the
 * open park at any speed and angle drops into them (down the wall when
 * slow, through the air when fast), and nothing ever ends up below a pit's
 * floor or with the camera in the ground. */
static void test_sunken_bowls(void) {
  static const struct {
    float x, z, yaw; /* start, facing the bowl */
  } k_runs[] = {
      {146.0f, 35.0f, -0.5f * M_PI_F}, /* round bowl, from the west */
      {160.0f, 22.0f, M_PI_F},         /* round bowl, from the north */
      {170.5f, 41.0f, 0.84f},          /* round bowl, at an angle */
      {127.0f, 21.0f, M_PI_F},         /* rectangle bowl, from the north */
      {112.8f, 33.0f, -0.5f * M_PI_F}, /* rectangle bowl, from the west */
      {141.0f, 45.0f, 0.6f},           /* rectangle bowl, at a corner */
      {-190.0f, 30.0f, -0.5f * M_PI_F + M_PI_F}, /* big bowl, from the east */
      {-215.0f, 5.0f, M_PI_F},         /* big bowl, from the north */
      {-232.0f, 50.0f, -0.70f},        /* big bowl, at an angle */
  };
  int below = 0, cam_bad = 0, dropped = 0;
  for (unsigned r = 0; r < sizeof k_runs / sizeof k_runs[0]; r++) {
    for (int pushes = 1; pushes <= 4; pushes++) {
      sim_t m;
      sim_reset(&m, 0, 0, 0);
      park_set_level(&k_level_city);
      skater_reset(&m.sk, k_runs[r].x, k_runs[r].z, k_runs[r].yaw);
      cam_reset(&m.cam, &m.sk);
      float lowest = 0.0f;
      for (int i = 0; i < 40; i++) {
        sim_run(&m, 0.25f, inp(i < pushes * 4, false, false, false));
        if (m.sk.pos.y < lowest) lowest = m.sk.pos.y;
        below += m.sk.pos.y < (k_runs[r].x < 0.0f ? -4.51f : -2.01f);
      }
      float floor_y = k_runs[r].x < 0.0f ? -4.5f : -2.0f;
      dropped += lowest < floor_y + 0.1f;
      if (getenv("SIM_TRACE") && lowest >= floor_y + 0.1f)
        printf("run %u pushes %d: ended %.1f %.1f %.1f v %.1f bails %u\n", r, pushes, m.sk.pos.x, m.sk.pos.y, m.sk.pos.z, v3_length(m.sk.vel), m.sk.bails);
      cam_bad += m.cam_bad + m.below_ground;
    }
  }
  printf("sunken bowls: %d of 36 runs reached the floor, %d below it, "
         "%d camera/ground faults\n", dropped, below, cam_bad);
  CHECK(below == 0 && cam_bad == 0 && dropped == 36);
  /* The ground really is open over the pits, and only there. */
  CHECK(park_in_hole(v3(-215.0f, 0.0f, 30.0f)) &&
        park_in_hole(v3(160.0f, 0.0f, 35.0f)) &&
        park_in_hole(v3(127.0f, 0.0f, 33.0f)) &&
        !park_in_hole(v3(150.0f, 0.0f, 0.0f)));
  park_hit_t h;
  CHECK(!park_surface(SURF_GROUND, v3(160.0f, 0.0f, 35.0f), &h));
  /* Seen from all round, from outside: not a single crack. */
  static color_t fb[FB_H][FB_W];
  static const float k_bowls[3][3] = {
      {160.0f, 35.0f, 11.0f}, {127.0f, 33.0f, 11.0f}, {-215.0f, 30.0f, 19.0f}};
  int cracks = 0;
  for (int b = 0; b < 3; b++) {
    for (int k = 0; k < 8; k++) {
      float a = (float)k * (M_PI_F / 4.0f);
      float x = k_bowls[b][0] + k_bowls[b][2] * m_sinf(a);
      float z = k_bowls[b][1] + k_bowls[b][2] * m_cosf(a);
      if (z > 44.5f) z = 44.5f; /* inside the park's south fence */
      title_init(0);
      game_start_level("city");
      game_debug_place(x, 0.0f, z, a); /* facing the bowl */
      for (int f = 0; f < 30; f++) game_frame(0);
      CHECK(render_game(fb));
      /* below the horizon band: at the horizon the ground is cut off at
       * the draw distance, and a lone sky pixel there is real */
      int c = count_cracks(fb, FB_H / 2);
      if (c && getenv("SIM_TRACE")) printf("crack view bowl %d dir %d\n", b, k);
      cracks += c;
    }
  }
  printf("sunken bowls seen from outside: %d cracks in 24 views\n", cracks);
  CHECK(cracks == 0);
  park_set_level(&k_level_lab);
}

/* No pixel cracks in the city's ground (T-junctions between floor tiles,
 * the sunken bowls' rims): from the fly path's points and beside each
 * bowl, no sky-coloured pixel may sit alone below the horizon (all four
 * neighbours non-sky). */
static void test_city_no_cracks(void) {
  static color_t fb[FB_H][FB_W];
  int cracks = 0, frames = 0;
  title_init(0);
  game_debug_fly("city");
  while (!game_debug_fly_done() && frames < 12000) {
    game_frame(0);
    if (frames++ % 20) continue;
    CHECK(render_game(fb));
    const color_t sky = RGB565(150, 190, 230); /* game.c SKY */
    for (int y = 1; y < FB_H - 1; y++)
      for (int x = 1; x < FB_W - 1; x++)
        if (fb[y][x] == sky && fb[y - 1][x] != sky &&
            fb[y + 1][x] != sky && fb[y][x - 1] != sky &&
            fb[y][x + 1] != sky) {
          cracks++;
          if (getenv("CRACK_TRACE"))
          {
            float e[3], l[3];
            game_debug_fly_view(e, l);
            printf("crack frame %d at %d,%d eye %.0f %.0f %.0f look %.0f %.0f %.0f\n",
                   frames - 1, x, y, e[0], e[1], e[2], l[0], l[1], l[2]);
          }
        }
  }
  printf("city cracks: %d isolated sky pixels in %d frames\n", cracks,
         frames / 20);
  /* A few remain where neighbouring solids meet without shared vertices
   * (NOTES.md); this keeps it from growing. The test also counts real
   * one-pixel openings far away (under an arch's lintel, between a tree's
   * crown and trunk), more of them since the roads and the mega area's
   * arches and channel (checked by eye: none is a hole in the ground). */
  CHECK(cracks <= 20);
  park_set_level(&k_level_lab);
}

/* Airs in the bowls: straight at the wall or up to 75 degrees across it,
 * at 6-11 m/s, in all three bowls, the rider comes back down into the
 * transition and rides on: no bails (on a round bowl the air turns with
 * the curve; angled airs turn the board to come down lined up). */
static void test_bowl_airs(void) {
  static const float k_bowls[3][3] = {
      {160.0f, 35.0f, -2.0f}, {127.0f, 33.0f, -2.0f}, {-215.0f, 30.0f, -4.5f}};
  int runs = 0, bails = 0, airs = 0;
  park_set_level(&k_level_city);
  for (int b = 0; b < 3; b++) {
    for (int deg = 0; deg <= 75; deg += 15) {
      for (float sp = 6.0f; sp <= 11.0f; sp += 1.0f) {
        skater_t sk;
        memset(&sk, 0, sizeof sk);
        float a = DEG2RAD((float)deg);
        skater_reset(&sk, k_bowls[b][0], k_bowls[b][1], 0.0f);
        sk.pos.y = k_bowls[b][2];
        sk.vel = v3(-sp * m_sinf(a), 0.0f, -sp * m_cosf(a));
        sk.fwd = v3_normalize(sk.vel);
        for (int i = 0; i < 8 * TICK_HZ && !sk.bails; i++) {
          bool was = sk.grounded;
          skater_step(&sk, inp(false, false, false, false));
          airs += was && !sk.grounded;
        }
        runs++;
        bails += sk.bails != 0;
      }
    }
  }
  printf("bowl airs: %d runs, %d airs, %d bails\n", runs, airs, bails);
  CHECK(bails == 0 && airs > runs);
  park_set_level(&k_level_lab);
}

/* Riding straight across the city half pipe (or the park's round bowl,
 * through its centre) from its flat at `v0` m/s, for `seconds`, with no
 * input but `air_score` claimed for every air (a trick: the auto-pump's
 * gain). The speed at each re-entry landing goes in land[] (up to 32;
 * *n_land of them), *peak is the highest point in the last 2 s. */
static void transition_session(bool bowl, float v0, float seconds,
                               float air_score, float land[32], int *n_land,
                               float *peak, skater_t *out) {
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  park_set_level(&k_level_city);
  if (bowl) {
    skater_reset(&sk, 160.0f, 35.0f, 0.0f); /* the round bowl's centre */
    sk.pos.y = -2.0f;
  } else {
    skater_reset(&sk, 126.0f, -37.7f, 0.0f); /* the half pipe's flat */
  }
  sk.vel = v3(0.0f, 0.0f, -v0);
  *peak = -99.0f;
  *n_land = 0;
  uint32_t pumps = 0;
  int n = (int)(seconds * TICK_HZ);
  for (int i = 0; i < n; i++) {
    skater_input_t in = inp(false, false, false, false);
    if (!sk.grounded) in.air_score = air_score;
    skater_step(&sk, in);
    if (getenv("PUMP_TRACE") && i % 3 == 0)
      printf("  %d: y %.2f z %.2f v %.2f g%d up %.2f lip %d land %u bail %u\n",
             i, sk.pos.y, sk.pos.z, skater_speed(&sk), sk.grounded, sk.up.y,
             sk.lip_id, sk.landings, sk.bails);
    if (sk.pumps != pumps) {
      pumps = sk.pumps;
      if (*n_land < 32) land[(*n_land)++] = skater_speed(&sk);
    }
    if (i > n - 2 * TICK_HZ && sk.pos.y > *peak) *peak = sk.pos.y;
  }
  *out = sk;
  park_set_level(&k_level_lab);
}

/* Auto-pump: an air with no input comes back into the ramp (re-entry),
 * clean; with no trick each pass loses a little speed; with a trick
 * landed clean each pass gains, up to PUMP_TOP_SPEED. Coasting without
 * airs dies out (no pump key any more). */
static void test_auto_pump(void) {
  float land[32], peak;
  int n;
  skater_t sk;
  transition_session(false, 5.0f, 16.0f, 0.0f, land, &n, &peak, &sk);
  printf("auto-pump: half pipe from 5 m/s coasting: peak %.1f m, %d pumps\n",
         peak, n);
  CHECK(peak < 0.5f && n == 0);
  for (int bowl = 0; bowl < 2; bowl++) {
    const char *name = bowl ? "round bowl" : "half pipe";
    /* no trick: every air comes back in clean, slowly losing speed */
    transition_session(bowl, 8.5f, 12.0f, 0.0f, land, &n, &peak, &sk);
    printf("auto-pump, %s, no tricks: %d re-entries, landing speed", name, n);
    for (int i = 0; i < n && i < 8; i++) printf(" %.2f", land[i]);
    printf(" ... %.2f, bails %u\n", land[n - 1], sk.bails);
    CHECK(sk.bails == 0 && n >= 4);
    CHECK(sk.land_quality == LAND_CLEAN && sk.reentry && sk.airs_out == 0);
    for (int i = 2; i < n; i++)
      CHECK(land[i] < land[i - 1] && land[i] > 0.9f * land[i - 1]);
    /* a trick on every air: up to the top speed and held there */
    transition_session(bowl, 8.5f, 30.0f, 200.0f, land, &n, &peak, &sk);
    printf("auto-pump, %s, a trick each air: landing speed", name);
    for (int i = 0; i < n && i < 10; i++) printf(" %.2f", land[i]);
    printf(" ... %.2f (top %.1f), bails %u, peak %.1f m\n", land[n - 1],
           PUMP_TOP_SPEED, sk.bails, peak);
    CHECK(sk.bails == 0 && n >= 6);
    CHECK(land[1] > land[0] && land[2] > land[1]);
    CHECK(land[n - 1] > PUMP_TOP_SPEED - 0.05f);
    for (int i = 0; i < n; i++) CHECK(land[i] < PUMP_TOP_SPEED + 0.01f);
  }
}

/* Airing out: UP held as the board leaves the lip turns the re-entry
 * helper off and pushes it onto the deck, where it lands clean, board
 * flat. Also pressed just after takeoff; too late (past the window), it
 * comes back in. */
static void test_air_out(void) {
  for (int bowl = 0; bowl < 2; bowl++) {
    for (int late = 0; late < 3; late++) {
      /* late: 0 = held all along, 1 = pressed 0.2 s into the air,
       * 2 = pressed 0.4 s in (too late) */
      skater_t sk;
      memset(&sk, 0, sizeof sk);
      park_set_level(&k_level_city);
      if (bowl) {
        skater_reset(&sk, 160.0f, 35.0f, 0.0f);
        sk.pos.y = -2.0f;
      } else {
        skater_reset(&sk, 126.0f, -37.7f, 0.0f);
      }
      sk.vel = v3(0.0f, 0.0f, -9.0f);
      uint32_t landings = 0;
      bool deck = false;
      for (int i = 0; i < 4 * TICK_HZ && !landings; i++) {
        skater_input_t in = inp(false, false, false, false);
        bool air = !sk.grounded;
        in.air_out = late == 0 || (air && sk.air_time >= (late == 1 ? 0.2f : 0.4f));
        skater_step(&sk, in);
        if (sk.landings) {
          landings = sk.landings;
          deck = sk.up.y > 0.99f;
        }
      }
      float deck_y = bowl ? 0.0f : 3.0f;
      printf("air out (%s, %s): landed at y %.2f z %.2f, %s, quality %d, "
             "bails %u\n", bowl ? "round bowl" : "half pipe",
             late == 0 ? "held" : late == 1 ? "0.2 s in" : "0.4 s in",
             sk.pos.y, sk.pos.z, deck ? "deck" : "transition",
             sk.land_quality, sk.bails);
      CHECK(sk.bails == 0 && landings == 1);
      if (late < 2) {
        CHECK(deck && fabsf(sk.pos.y - deck_y) < 0.05f && sk.surface != SURF_GROUND);
        CHECK(sk.land_quality == LAND_CLEAN && sk.airs_out == 1);
        CHECK(!sk.reentry);
      } else {
        CHECK(!deck && sk.airs_out == 0 && sk.reentry);
      }
      /* rolls on along the deck, no drop back in */
      if (late < 2) {
        for (int i = 0; i < TICK_HZ / 3; i++)
          skater_step(&sk, inp(false, false, false, false));
        CHECK(sk.grounded && sk.up.y > 0.99f && sk.bails == 0);
      }
    }
  }
  park_set_level(&k_level_lab);
}

/* Pumping (the 2 key), scripted: across the city half pipe (or the park's
 * round bowl, through its centre) from its flat at v0 m/s, for `seconds`.
 * The rider presses 2 `press` s after each pass's top and lets go `late`
 * s after its bottom (press < 0: never pumps). Air pumps: 2 pressed
 * `air_lead` s before the predicted touchdown of each lip air (< 0:
 * none), held until just after landing. air_score as in
 * transition_session. Returns the highest point of each pass's climb
 * (peaks[], up to 64) and, in land[], each re-entry landing's speed. */
typedef struct {
  float peaks[64];
  int n_peaks;
  float land[64];
  int n_land;
  float level;   /* mean of the last 4 peaks */
  int first_land; /* tick of the first landing */
  skater_t sk;
} pump_run_t;

static float test_time_to_land(const skater_t *sk) {
  float vy = sk->vel.y, d = sk->pos.y - sk->takeoff_y;
  float disc = vy * vy + 2.0f * GRAVITY * d;
  return disc < 0.0f ? 0.0f : (vy + sqrtf(disc)) / GRAVITY;
}

static int s_press_tick = -1; /* >= 0: also press 2 at this tick, held to
                                 the landing */
static void pump_session(bool bowl, float v0, float seconds, float press,
                         float late, float air_lead, float air_score,
                         bool no_fade, pump_run_t *r) {
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  memset(r, 0, sizeof *r);
  park_set_level(&k_level_city);
  if (bowl) {
    skater_reset(&sk, 160.0f, 35.0f, 0.0f);
    sk.pos.y = -2.0f;
  } else {
    skater_reset(&sk, 126.0f, -37.7f, 0.0f);
  }
  sk.vel = v3(0.0f, 0.0f, -v0);
  float top = -99.0f;
  bool held = false;
  int after_land = -1;
  uint32_t pumps = 0;
  int n = (int)(seconds * TICK_HZ);
  for (int i = 0; i < n && !sk.bails; i++) {
    skater_input_t in = inp(false, false, false, false);
    in.pump_no_fade = no_fade;
    if (!sk.grounded) in.air_score = air_score;
    bool want = false;
    if (press >= 0.0f) {
      if (sk.pass == 1 && sk.pass_t >= press - 1e-4f) want = true;
      if (sk.pass == 2 && sk.pass_t < late - 1e-4f) want = true;
    }
    if (air_lead >= 0.0f && !sk.grounded && sk.lip_id &&
        test_time_to_land(&sk) <= air_lead + 1e-4f)
      want = true;
    if (i == s_press_tick && !sk.grounded) {
      want = true;
      after_land = -2;
    }
    if (held && !sk.grounded && sk.lip_id) want = true; /* through it */
    if (after_land >= 0) {
      want = want || after_land < 2;
      after_land++;
    }
    held = want;
    in.pump = want;
    float vy_was = sk.vel.y;
    bool was_ground = sk.grounded;
    skater_step(&sk, in);
    if (!was_ground && sk.grounded) {
      after_land = air_lead >= 0.0f || after_land == -2 ? 0 : -1;
      if (!r->first_land) r->first_land = i;
    }
    if (after_land > 4) after_land = -1;
    if (sk.pos.y > top) top = sk.pos.y;
    if (vy_was > 0.0f && sk.vel.y <= 0.0f && sk.grounded == was_ground &&
        sk.grounded) {
      /* the top of a climb on the ground */
      if (r->n_peaks < 64) r->peaks[r->n_peaks++] = top;
      top = -99.0f;
    } else if (!was_ground && sk.grounded) {
      if (r->n_peaks < 64) r->peaks[r->n_peaks++] = top;
      top = -99.0f;
    }
    if (sk.pumps != pumps) {
      pumps = sk.pumps;
      if (r->n_land < 64) r->land[r->n_land++] = skater_speed(&sk);
    }
  }
  r->level = 0.0f;
  int k = r->n_peaks < 4 ? r->n_peaks : 4;
  for (int i = r->n_peaks - k; i < r->n_peaks; i++) r->level += r->peaks[i];
  if (k) r->level /= (float)k;
  r->sk = sk;
  park_set_level(&k_level_lab);
}

/* Carving a half pipe or bowl with no air: pumping 2 on each downslope
 * climbs higher pass by pass, up to the coping and past it; not pumping
 * loses height. Better timing levels off higher; PUMP FADE OFF higher
 * still. */
static void test_pump_carve(void) {
  for (int bowl = 0; bowl < 2; bowl++) {
    const char *name = bowl ? "round bowl" : "half pipe";
    const float coping = bowl ? 0.0f : 3.0f;
    pump_run_t r;
    pump_session(bowl, 6.0f, 12.0f, -1.0f, 0.0f, -1.0f, 0.0f, false, &r);
    printf("pump, %s, no pumping: peaks", name);
    for (int i = 0; i < r.n_peaks && i < 8; i++) printf(" %.2f", r.peaks[i]);
    printf("\n");
    CHECK(r.n_peaks >= 3 && r.sk.carve_pumps == 0);
    for (int i = 1; i < r.n_peaks; i++)
      CHECK(r.peaks[i] < r.peaks[i - 1] + 1e-3f);
    float coast_first = r.peaks[0];

    pump_session(bowl, 6.0f, 12.0f, 0.0f, 0.0f, -1.0f, 0.0f, false, &r);
    printf("pump, %s, perfect pumps: peaks", name);
    for (int i = 0; i < r.n_peaks && i < 12; i++) printf(" %.2f", r.peaks[i]);
    printf(" (coping %.1f), %u passes, bails %u\n", coping, r.sk.carve_pumps,
           r.sk.bails);
    CHECK(r.sk.bails == 0 && r.sk.carve_pumps >= 4);
    CHECK(r.peaks[1] > coast_first + 0.1f);
    /* climbs pass by pass until it's over the coping */
    int over = -1;
    for (int i = 0; i < r.n_peaks; i++)
      if (r.peaks[i] > coping + 0.2f) {
        over = i;
        break;
      }
    CHECK(over > 0);
    for (int i = 1; i <= over && over > 0; i++)
      CHECK(r.peaks[i] > r.peaks[i - 1]);

    /* where it levels off, by timing (s off at both press and release) */
    static const float k_err[] = {0.0f, 0.08f, 0.12f, 0.17f, 0.3f};
    float lv[5], lv_nf = 0.0f;
    printf("pump, %s, levels off at (m above the coping) by timing error:",
           name);
    for (int e = 0; e < 5; e++) {
      pump_session(bowl, 6.0f, 50.0f, k_err[e], k_err[e], -1.0f, 0.0f,
                   false, &r);
      lv[e] = r.level - coping;
      printf(" %.2fs %.2f", k_err[e], lv[e]);
      CHECK(r.sk.bails == 0);
    }
    pump_session(bowl, 6.0f, 50.0f, 0.0f, 0.0f, -1.0f, 0.0f, true, &r);
    lv_nf = r.level - coping;
    printf("; fade off, perfect: %.2f, bails %u\n", lv_nf, r.sk.bails);
    /* perfect: about the wall's height of air (2 m bowl, 3 m half pipe);
     * a little off: about half that; more off: about the coping; way
     * off: never gets there */
    const float wall = bowl ? 2.0f : 3.0f;
    CHECK(lv[0] > 0.8f * wall && lv[0] < 1.3f * wall);
    CHECK(lv[1] > 0.3f * wall && lv[1] < 0.7f * wall);
    CHECK(lv[2] > -0.5f && lv[2] < 0.5f);
    CHECK(lv[3] < -1.0f && lv[4] < -1.0f);
    CHECK(lv_nf > lv[0] + 1.0f);
    CHECK(r.sk.bails == 0);
  }
}

/* The air pump: 2 pressed just before a re-entry landing gains more than
 * the auto-pump alone; pressed too early, exactly the auto-pump; perfect
 * ones can go a little past the top speed (never more than +10%). */
static void test_air_pump(void) {
  for (int bowl = 0; bowl < 2; bowl++) {
    const char *name = bowl ? "round bowl" : "half pipe";
    pump_run_t plain, timed, early;
    pump_session(bowl, 8.5f, 4.0f, -1.0f, 0.0f, -1.0f, 0.0f, false, &plain);
    /* 2 pressed 2 ticks before touchdown, and 0.5 s before */
    s_press_tick = plain.first_land - 2;
    pump_session(bowl, 8.5f, 4.0f, -1.0f, 0.0f, -1.0f, 0.0f, false, &timed);
    s_press_tick = plain.first_land - 30;
    pump_session(bowl, 8.5f, 4.0f, -1.0f, 0.0f, -1.0f, 0.0f, false, &early);
    s_press_tick = -1;
    printf("air pump, %s: first landing %.3f plain, %.3f timed (%u air "
           "pumps, PUMP! %d), %.3f early\n",
           name, plain.land[0], timed.land[0], timed.sk.air_pumps,
           timed.sk.pump_q >= PUMP_GOOD_Q, early.land[0]);
    CHECK(plain.n_land >= 1 && timed.n_land >= 1 && early.n_land >= 1);
    CHECK(timed.land[0] > plain.land[0] + 0.2f);
    CHECK(timed.sk.air_pumps >= 1 && timed.sk.pump_q >= PUMP_GOOD_Q);
    CHECK(early.land[0] == plain.land[0] && early.sk.air_pumps == 0);
    CHECK(timed.sk.bails == 0 && early.sk.bails == 0);
    /* with a trick each air, perfect air pumps go past the top speed */
    pump_session(bowl, 8.5f, 30.0f, -1.0f, 0.0f, 0.0f, 200.0f, false, &timed);
    float best = 0.0f;
    for (int i = 0; i < timed.n_land; i++)
      if (timed.land[i] > best) best = timed.land[i];
    printf("air pump, %s, a trick each air: best landing %.2f (top %.1f, "
           "+10%% %.2f), bails %u\n",
           name, best, PUMP_TOP_SPEED,
           PUMP_TOP_SPEED * (1.0f + AIR_PUMP_CAP_EXTRA), timed.sk.bails);
    CHECK(timed.sk.bails == 0);
    CHECK(best > PUMP_TOP_SPEED + 0.2f);
    CHECK(best < PUMP_TOP_SPEED * (1.0f + AIR_PUMP_CAP_EXTRA) + 0.01f);
  }
}

/* Tricks around pumping, with the real key handling (tricks.c): on the
 * city half pipe. */
static void pump_trick_reset(trick_sim_t *m, float v0) {
  memset(m, 0, sizeof *m);
  park_set_level(&k_level_city);
  skater_reset(&m->sk, 126.0f, -37.7f, 0.0f);
  m->sk.vel = v3(0.0f, 0.0f, -v0);
  tricks_reset(&m->tr, &m->sk);
}

static void test_pump_tricks(void) {
  trick_sim_t m;
  /* Down the wall holding 2 (a pump), then 8: no ollie. */
  pump_trick_reset(&m, 7.0f);
  int guard = 0;
  while (!(m.sk.grounded && m.sk.vel.y < -0.5f && skater_on_wall(&m.sk)) &&
         guard++ < 400)
    trick_sim_frames(&m, 0, 1);
  CHECK(guard < 400);
  trick_sim_frames(&m, BTN_NUM(2), 9);
  bool pumped = m.sk.pump_run;
  trick_sim_frames(&m, 0, 1);
  trick_sim_frames(&m, BTN_NUM(8), 2);
  printf("pump then 8: pumped %d, pops %u, combo %d\n", pumped, m.sk.pops,
         m.tr.combo_n);
  CHECK(pumped && m.sk.pops == 0 && m.tr.combo_n == 0);
  /* ... but a quick 2 -> 8 there still pops */
  pump_trick_reset(&m, 7.0f);
  guard = 0;
  while (!(m.sk.grounded && m.sk.vel.y < -0.5f && skater_on_wall(&m.sk)) &&
         guard++ < 400)
    trick_sim_frames(&m, 0, 1);
  trick_sim_frames(&m, BTN_NUM(2), 2);
  trick_sim_frames(&m, BTN_NUM(8), 2);
  /* (rolling back down fakie: physical 2 -> 8 is then the nollie) */
  printf("quick 2 -> 8 on the wall: pops %u, first %s, fakie %d\n",
         m.sk.pops, m.tr.combo_n ? k_tricks[m.tr.combo[0]].name : "-",
         m.tr.fakie);
  CHECK(m.sk.pops == 1 && m.tr.combo_n &&
        m.tr.combo[0] == (m.tr.fakie ? TRICK_NOLLIE : TRICK_OLLIE));

  /* Holding 2 down the wall and on across the flat: no manual. */
  pump_trick_reset(&m, 7.0f);
  guard = 0;
  while (!(m.sk.grounded && m.sk.vel.y < -0.5f && skater_on_wall(&m.sk)) &&
         guard++ < 400)
    trick_sim_frames(&m, 0, 1);
  bool manual = false;
  for (int i = 0; i < 40; i++) {
    trick_sim_frames(&m, BTN_NUM(2), 1);
    manual |= m.sk.manual != 0;
  }
  printf("2 held down the wall and across the flat: manual %d\n", manual);
  CHECK(!manual);

  /* An air off the lip: 2 then 7 pressed late (within the air pump's
   * window) starts no trick, and lands clean; the same early in the air
   * is a kickflip (a nollie heelflip if fakie). */
  for (int late = 0; late < 2; late++) {
    pump_trick_reset(&m, 9.0f);
    guard = 0;
    while (!(!m.sk.grounded && m.sk.lip_id) && guard++ < 400)
      trick_sim_frames(&m, 0, 1);
    float lead = late ? 0.22f : 0.9f;
    guard = 0;
    while (test_time_to_land(&m.sk) > lead && !m.sk.grounded &&
           guard++ < 400)
      trick_sim_frames(&m, 0, 1);
    uint32_t landings = m.sk.landings;
    trick_sim_frames(&m, BTN_NUM(2), 1);
    trick_sim_frames(&m, BTN_NUM(7), 1);
    bool started = m.tr.cur >= 0;
    int id = m.tr.cur;
    bool fakie = m.tr.fakie;
    for (int i = 0; i < 90 && m.sk.landings == landings; i++)
      trick_sim_frames(&m, 0, 1);
    printf("2 -> 7 %s in a lip air: trick %d, landed %d, bails %u\n",
           late ? "late" : "early", started, m.sk.landings > landings,
           m.sk.bails);
    if (late) {
      CHECK(!started && m.tr.combo_n == 0 && m.sk.bails == 0);
      CHECK(m.sk.landings > landings);
    } else {
      CHECK(started &&
            id == (fakie ? TRICK_NOLLIE_HEELFLIP : TRICK_KICKFLIP));
    }
  }

  /* A grab (0 + 2) held to the landing still bails. */
  pump_trick_reset(&m, 9.0f);
  guard = 0;
  while (!(!m.sk.grounded && m.sk.lip_id) && guard++ < 400)
    trick_sim_frames(&m, 0, 1);
  for (int i = 0; i < 120 && !m.sk.bails && m.sk.landings == 0; i++)
    trick_sim_frames(&m, BTN_NUM(0) | BTN_NUM(2), 1);
  printf("tail grab held to the landing: bails %u (%d)\n", m.sk.bails,
         m.sk.bail_reason);
  CHECK(m.sk.bails == 1 && m.sk.bail_reason == BAIL_LOOSE);
  park_set_level(&k_level_lab);
}

/* Off a jump from a city spawn: `pushes` pushes, then into the air; in
 * the air (frame `t` of it) `air_keys` says what's held. Stops at the
 * first landing (or bail) after the air. Returns the frames in the air;
 * *combo gets the combo's trick names. */
typedef buttons_t (*air_keys_fn)(int t, const skater_t *sk);
static int jump_run(const char *spawn, int pushes, air_keys_fn air_keys,
                    char *combo, size_t combo_len) {
  s_save_len = 0;
  title_init(0);
  CHECK(game_start_level(spawn));
  int air_t = 0, f;
  for (f = 0; f < 30 * 12; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    bool air = !sk->grounded && sk->grind < 0 && !skater_bailing(sk);
    if (air) {
      held = air_keys(air_t, sk);
      air_t++;
    } else if (air_t > 3) {
      break; /* landed (or bailed) */
    } else if ((int)sk->pushes < pushes && sk->push_t < 0.0f &&
               sk->up.y > 0.99f) {
      held = BTN_OK;
    }
    if (getenv("JUMP_TRACE"))
      printf("  %d: x %.1f y %.1f z %.1f v %.1f g%d flip %.2f spin %.2f "
             "keys %x\n", f, sk->pos.x, sk->pos.y, sk->pos.z,
             skater_speed(sk), sk->grounded, sk->body_flip, sk->air_spin,
             held);
    game_frame(held);
  }
  for (int i = 0; i < 4; i++) game_frame(0); /* the combo finishes */
  const tricks_t *tr = game_tricks();
  combo[0] = '\0';
  for (int i = 0; i < tr->combo_n; i++) {
    if (i) strncat(combo, " + ", combo_len - strlen(combo) - 1);
    strncat(combo, k_tricks[tr->combo[i]].name, combo_len - strlen(combo) - 1);
  }
  return air_t;
}

static buttons_t keys_spin360(int t, const skater_t *sk) {
  (void)sk;
  return t < 32 ? BTN_LEFT : 0; /* 32 frames of 6 rad/s: 368 degrees */
}
static buttons_t keys_spin180(int t, const skater_t *sk) {
  (void)sk;
  return t >= 4 && t < 20 ? BTN_RIGHT : 0; /* 16 frames: 183 degrees */
}
/* Grab (indy), a backflip as soon as it's held, let go once it's round. */
static buttons_t keys_backflip(int t, const skater_t *sk) {
  if (t < 2) return 0;
  bool turning = sk->body_flip != sk->body_flip_to;
  if (t > 4 && !turning) return 0;
  buttons_t b = BTN_NUM(0) | BTN_NUM(6);
  if (t == 3) b |= BTN_DOWN;
  return b;
}
static buttons_t keys_frontflip(int t, const skater_t *sk) {
  if (t < 2) return 0;
  bool turning = sk->body_flip != sk->body_flip_to;
  if (t > 4 && !turning) return 0;
  buttons_t b = BTN_NUM(0) | BTN_NUM(4);
  if (t == 3) b |= BTN_UP;
  return b;
}
/* The same, started too late in the air to get round. */
static buttons_t keys_late_backflip(int t, const skater_t *sk) {
  (void)sk;
  if (t < 15) return 0;
  buttons_t b = BTN_NUM(0) | BTN_NUM(6);
  if (t == 16) b |= BTN_DOWN;
  return t < 19 ? b : 0;
}

/* Grab (indy) and hold DOWN until s_flips turns have started, then let
 * go of DOWN; let go of the grab once the flip is round. */
static int s_flips;
static buttons_t keys_multi_backflip(int t, const skater_t *sk) {
  if (t < 1) return 0;
  bool turning = sk->body_flip != sk->body_flip_to;
  if (t > 2 && !turning) return 0;
  buttons_t b = BTN_NUM(0) | BTN_NUM(6);
  if (sk->flip_turns < s_flips) b |= BTN_DOWN;
  return b;
}

/* The mega ramp from the tower with `pushes`, steered onto the steep
 * south lip (z -28..-24) on the roll-in; `flips` backflip turns held
 * (0: none) with an indy. Returns the frames in the air. */
static int steep_lip_run(int pushes, int flips, char *combo, size_t len) {
  s_save_len = 0;
  title_init(0);
  CHECK(game_start_level("city:megatop"));
  int air_t = 0, f;
  for (f = 0; f < 30 * 14; f++) {
    const skater_t *sk = game_skater();
    buttons_t held = 0;
    bool air = !sk->grounded && sk->grind < 0 && !skater_bailing(sk);
    if (air) {
      bool turning = sk->body_flip != sk->body_flip_to;
      if (flips && air_t >= 1 && (air_t <= 2 || turning)) {
        held = BTN_NUM(0) | BTN_NUM(6);
        if (sk->flip_turns < flips) held |= BTN_DOWN;
      }
      air_t++;
    } else if (air_t > 3) {
      break;
    } else if (sk->pos.x < -270.0f) {
      if ((int)sk->pushes < pushes && sk->push_t < 0.0f) held = BTN_OK;
    } else if (sk->pos.x < -230.0f) {
      /* on the roll-in: line up on z -26 (south = RIGHT facing east) */
      float want = 0.25f * (-26.0f - sk->pos.z);
      want = want > 0.12f ? 0.12f : want < -0.12f ? -0.12f : want;
      float head = m_atan2f(sk->vel.z, sk->vel.x);
      if (head < want - 0.02f) held = BTN_RIGHT;
      if (head > want + 0.02f) held = BTN_LEFT;
    }
    if (getenv("JUMP_TRACE") && f % 3 == 0)
      printf("  %d: x %.1f y %.1f z %.1f v %.1f g%d air %d\n", f, sk->pos.x,
             sk->pos.y, sk->pos.z, skater_speed(sk), sk->grounded, air_t);
    game_frame(held);
  }
  for (int i = 0; i < 4; i++) game_frame(0);
  const tricks_t *tr = game_tricks();
  combo[0] = '\0';
  for (int i = 0; i < tr->combo_n; i++) {
    if (i) strncat(combo, " + ", len - strlen(combo) - 1);
    strncat(combo, k_tricks[tr->combo[i]].name, len - strlen(combo) - 1);
  }
  return air_t;
}

/* Air control: body spins named by their 180s, landing fakie after a
 * 180; a grab + DOWN backflip (and UP frontflip) off the big jump landed
 * clean; one started too late bails (under-rotated). */
static void test_spins_and_flips(void) {
  char combo[128];
  int t = jump_run("city:smalljump", 4, keys_spin360, combo, sizeof combo);
  const skater_t *sk = game_skater();
  printf("small jump, LEFT 32 frames: %d frames of air, %s, quality %d, "
         "bails %u, %s\n", t, combo, sk->land_quality, sk->bails,
         sk->fakie ? "fakie" : "regular");
  CHECK(strstr(combo, "FS 360") && sk->bails == 0 && !sk->fakie);
  t = jump_run("city:smalljump", 4, keys_spin180, combo, sizeof combo);
  sk = game_skater();
  printf("small jump, RIGHT 16 frames: %d frames of air, %s, quality %d, "
         "bails %u, %s\n", t, combo, sk->land_quality, sk->bails,
         sk->fakie ? "fakie" : "regular");
  CHECK(strstr(combo, "BS 180") && sk->bails == 0 && sk->fakie);
  CHECK(sk->land_quality == LAND_CLEAN);

  t = jump_run("city:rollin", 2, keys_backflip, combo, sizeof combo);
  sk = game_skater();
  printf("big jump, indy + backflip: %d frames of air, %s, quality %d, "
         "bails %u (reason %d), %u points\n", t, combo, sk->land_quality,
         sk->bails, sk->bail_reason, game_tricks()->last_award);
  CHECK(sk->bails == 0 && sk->land_quality == LAND_CLEAN);
  CHECK(strstr(combo, "BACKFLIP") && strstr(combo, "INDY"));
  t = jump_run("city:rollin", 2, keys_frontflip, combo, sizeof combo);
  sk = game_skater();
  printf("big jump, melon + frontflip: %d frames of air, %s, quality %d, "
         "bails %u\n", t, combo, sk->land_quality, sk->bails);
  CHECK(sk->bails == 0 && sk->land_quality == LAND_CLEAN);
  CHECK(strstr(combo, "FRONTFLIP") && strstr(combo, "MELON"));
  /* Held, the flip keeps going round at the same rate: a double backflip
   * off the mega ramp, landed clean; a triple needs more air than it
   * gives (bails, under-rotated). */
  static const char *k_multi[] = {"DOUBLE BACKFLIP", "TRIPLE BACKFLIP"};
  for (int i = 0; i < 2; i++) {
    s_flips = 2 + i;
    t = jump_run("city:megatop", 4, keys_multi_backflip, combo,
                 sizeof combo);
    sk = game_skater();
    printf("mega ramp, indy + DOWN held for %d turns: %d frames of air, %s, "
           "quality %d, bails %u, %u points\n", s_flips, t, combo,
           sk->land_quality, sk->bails, game_tricks()->last_award);
    if (i == 0) {
      CHECK(strstr(combo, k_multi[i]) && sk->bails == 0);
      CHECK(sk->land_quality == LAND_CLEAN && game_tricks()->combo_n == 2);
    } else {
      CHECK(sk->bails == 1 && sk->bail_reason == BAIL_FLIP);
    }
  }
  /* The mega ramp's steep south lip: a longer air, landed safely on
   * the deck or the top of the landing from any run-up, and with three
   * pushes room for a triple backflip, landed clean. */
  for (int pushes = 1; pushes <= 4; pushes++) {
    t = steep_lip_run(pushes, 0, combo, sizeof combo);
    sk = game_skater();
    printf("mega ramp, steep lip, %d push%s: %d frames of air, landed x "
           "%.1f y %.1f, quality %d, bails %u\n", pushes,
           pushes > 1 ? "es" : "", t, sk->pos.x, sk->pos.y,
           sk->land_quality, sk->bails);
    CHECK(t >= 64 && sk->bails == 0 && sk->pos.x > -204.0f);
    CHECK(sk->pos.y > 4.5f); /* on the deck or the landing's top */
  }
  t = steep_lip_run(3, 3, combo, sizeof combo);
  sk = game_skater();
  printf("mega ramp, steep lip, indy + triple backflip: %d frames of air, "
         "%s, quality %d, bails %u, %u points\n", t, combo,
         sk->land_quality, sk->bails, game_tricks()->last_award);
  CHECK(strstr(combo, "TRIPLE BACKFLIP") && sk->bails == 0);
  CHECK(sk->land_quality == LAND_CLEAN);
  /* No limit: dropped from 60 m over the plaza, five turns held: named a
   * quad, scored one more turn on top. */
  s_save_len = 0;
  title_init(0);
  game_start_level("city");
  game_debug_place(-14.0f, 60.0f, 22.0f, 0.0f);
  for (int f = 0; f < 30 * 6 && !game_skater()->landings; f++) {
    const skater_t *k = game_skater();
    buttons_t held = 0;
    if (k->flip_turns < 5) held = BTN_NUM(0) | BTN_NUM(6) | BTN_DOWN;
    game_frame(held);
  }
  for (int i = 0; i < 4; i++) game_frame(0);
  sk = game_skater();
  const tricks_t *tr = game_tricks();
  printf("dropped 60 m, DOWN held for 5 turns: %s %.0f, quality %d, bails "
         "%u\n", tr->combo_n ? k_tricks[tr->combo[0]].name : "-",
         tr->combo_n ? tr->combo_score[0] : 0.0f, sk->land_quality,
         sk->bails);
  CHECK(tr->combo_n == 2 && tr->combo[0] == TRICK_QUAD_BACKFLIP);
  CHECK(tr->combo_score[0] ==
        (float)k_tricks[TRICK_QUAD_BACKFLIP].score + FLIP_EXTRA_SCORE);
  CHECK(sk->bails == 0);
  t = jump_run("city:rollin", 1, keys_late_backflip, combo, sizeof combo);
  sk = game_skater();
  printf("big jump, backflip started late: %d frames of air, bails %u "
         "(reason %d)\n", t, sk->bails, sk->bail_reason);
  CHECK(sk->bails == 1 && sk->bail_reason == BAIL_FLIP);
  park_set_level(&k_level_lab);
}

/* A body flip swings the camera round to the side (the flip turns
 * across the view), and back after landing; it stays clear of the
 * geometry throughout. A popped air over the lab's flat, flip at once. */
static void test_cam_flip_swing(void) {
  sim_t m;
  sim_reset(&m, 0.0f, 20.0f, 0.0f); /* the lab's open flat, facing -z */
  m.sk.grounded = false;
  m.sk.pos.y = 2.0f;
  m.sk.vel = v3(0.0f, 4.0f, -5.0f);
  float max_off = 0.0f;
  for (int i = 0; i < 4 * TICK_HZ; i++) {
    skater_input_t in = inp(false, false, false, false);
    in.flip = i == 0 ? 1 : 0;
    sim_run(&m, TICK_DT, in);
    /* camera's view direction vs the travel (-z), horizontally */
    vec3_t d = v3_sub(m.cam.focus, m.cam.eye);
    float off = fabsf(m_atan2f(-d.x, -d.z));
    if (!m.sk.grounded && off > max_off) max_off = off;
  }
  vec3_t d = v3_sub(m.cam.focus, m.cam.eye);
  float end = fabsf(m_atan2f(-d.x, -d.z));
  printf("camera, body flip: swung %.0f deg in the air, %.0f deg 3 s after "
         "landing\n", max_off * 57.3f, end * 57.3f);
  CHECK(m.sk.landings == 1 && m.sk.bails == 0);
  CHECK(max_off > DEG2RAD(55.0f) && end < DEG2RAD(10.0f));
  CHECK(m.cam_bad == 0);
}

/* The air-control replays (tests/replays/, goldens checked by eye). */
static void test_replay_air_control(void) {
  /* bowl_airout: UP off the far wall's lip: lands on the deck, clean */
  uint32_t n = run_replay("tests/replays/bowl_airout.txt");
  const skater_t *k = &s_replay_sk[n ? n - 1 : 0];
  printf("bowl_airout: %u airs out, landed %s (y %.2f), quality %d, "
         "rolling %.1f m/s\n", k->airs_out, k->up.y > 0.99f ? "flat" : "?",
         k->pos.y, k->land_quality, skater_speed(k));
  CHECK(n == 180 && k->airs_out == 1 && k->landings == 1 && k->bails == 0);
  CHECK(k->grounded && k->up.y > 0.99f && fabsf(k->pos.y) < 0.01f);
  CHECK(k->land_quality == LAND_CLEAN && !k->reentry && k->pumps == 0);
  /* vert_air: five airs with an indy each, each re-entry pumps */
  n = run_replay("tests/replays/vert_air.txt");
  uint32_t pumps = 0;
  float gain_min = 99.0f;
  for (uint32_t f = 1; f < n; f++)
    if (s_replay_sk[f].pumps != s_replay_sk[f - 1].pumps) {
      pumps++;
      if (s_replay_sk[f].pump_gain < gain_min)
        gain_min = s_replay_sk[f].pump_gain;
    }
  k = &s_replay_sk[n ? n - 1 : 0];
  printf("vert_air: %u re-entries, each pumping at least +%.2f m/s, %u "
         "points\n", pumps, gain_min, game_tricks()->total);
  CHECK(n == 460 && pumps == 5 && gain_min > 0.4f && k->bails == 0);
  CHECK(game_tricks()->airs_landed == 5);
  /* spin360, backflip: landed clean with the trick in the combo */
  static const struct {
    const char *path, *trick;
    uint32_t frames;
  } k_clean[] = {{"tests/replays/spin360.txt", "FS 360", 175},
                 {"tests/replays/backflip.txt", "BACKFLIP", 200}};
  for (int i = 0; i < 2; i++) {
    n = run_replay(k_clean[i].path);
    k = &s_replay_sk[n ? n - 1 : 0];
    const tricks_t *tr = game_tricks();
    bool found = false;
    for (int j = 0; j < tr->combo_n; j++)
      found |= !strcmp(k_tricks[tr->combo[j]].name, k_clean[i].trick);
    printf("%s: %s, quality %d, %u points\n", k_clean[i].path,
           k_clean[i].trick, k->land_quality, tr->last_award);
    CHECK(n == k_clean[i].frames && found && k->bails == 0);
    CHECK(k->landings == 1 && k->land_quality == LAND_CLEAN);
    CHECK(tr->last_award > 0);
  }
  /* double_backflip: DOWN held into the second turn off the mega ramp */
  n = run_replay("tests/replays/double_backflip.txt");
  k = &s_replay_sk[n ? n - 1 : 0];
  printf("double_backflip: %s, quality %d, %u points\n",
         game_tricks()->combo_n ? k_tricks[game_tricks()->combo[0]].name : "-",
         k->land_quality, game_tricks()->last_award);
  CHECK(n == 275 && k->bails == 0 && k->land_quality == LAND_CLEAN);
  CHECK(game_tricks()->combo_n == 2 &&
        game_tricks()->combo[0] == TRICK_DOUBLE_BACKFLIP);
  /* triple_backflip: off the steep lip, three turns held */
  n = run_replay("tests/replays/triple_backflip.txt");
  k = &s_replay_sk[n ? n - 1 : 0];
  printf("triple_backflip: %s, quality %d, %u points\n",
         game_tricks()->combo_n ? k_tricks[game_tricks()->combo[0]].name : "-",
         k->land_quality, game_tricks()->last_award);
  CHECK(n == 300 && k->bails == 0 && k->land_quality == LAND_CLEAN);
  CHECK(game_tricks()->combo_n == 2 &&
        game_tricks()->combo[0] == TRICK_TRIPLE_BACKFLIP);
  /* flip_bail: the flip started too late: a bail for it */
  n = run_replay("tests/replays/flip_bail.txt");
  k = &s_replay_sk[n ? n - 1 : 0];
  CHECK(n == 230 && k->bails == 1 && k->bail_reason == BAIL_FLIP);
  CHECK(k->respawns == 1);
}

/* A lip ollie counts once per climb. */
static void test_lip_ollie(void) {
  /* One lip ollie per climb: a second pop on the same climb is an
   * ordinary pop (off the wall), adding no speed up it. */
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  park_set_level(&k_level_city);
  skater_reset(&sk, 126.0f, -37.7f, 0.0f);
  sk.vel = v3(0.0f, 0.0f, -7.5f);
  int lip_pops = 0;
  for (int i = 0; i < 3 * TICK_HZ; i++) {
    skater_input_t in = inp(false, false, false, false);
    bool before = sk.lip_popped;
    if (sk.grounded && sk.up.y < 0.35f && sk.vel.y > 1.0f) in.pop = 3.0f;
    skater_step(&sk, in);
    lip_pops += !before && sk.lip_popped;
    if (sk.vel.y < 0.0f && !sk.grounded) break; /* top of the first air */
  }
  CHECK(lip_pops == 1);
  park_set_level(&k_level_lab);
}

/* ------------------------------------------------- calculator storage ---- */

/* A fake of Epsilon's record storage as NumWorks Extapp Storage sees it:
 * records [u16 size][name\0][data] packed from the start; write appends
 * (even if the name exists), erase removes the first match and moves the
 * rest down, read finds the first match. `fail_writes` makes writes fail
 * (storage full). */
static struct {
  uint8_t mem[2048];
  uint32_t cap, used;
  bool fail_writes;
} s_fs;

static uint8_t *fs_find(const char *name) {
  uint32_t o = 0;
  while (o < s_fs.used) {
    uint16_t size = (uint16_t)(s_fs.mem[o] | s_fs.mem[o + 1] << 8);
    if (!strcmp((const char *)s_fs.mem + o + 2, name)) return s_fs.mem + o;
    o += size;
  }
  return NULL;
}
static const char *fs_read(const char *name, size_t *len) {
  uint8_t *r = fs_find(name);
  if (!r) return NULL;
  uint16_t size = (uint16_t)(r[0] | r[1] << 8);
  size_t nl = strlen((const char *)r + 2) + 1;
  *len = size - 2 - nl;
  return (const char *)r + 2 + nl;
}
static bool fs_write(const char *name, const char *data, size_t len) {
  size_t nl = strlen(name) + 1, size = 2 + nl + len;
  if (s_fs.fail_writes || s_fs.used + size > s_fs.cap) return false;
  uint8_t *r = s_fs.mem + s_fs.used;
  r[0] = (uint8_t)size;
  r[1] = (uint8_t)(size >> 8);
  memcpy(r + 2, name, nl);
  memcpy(r + 2 + nl, data, len);
  s_fs.used += (uint32_t)size;
  return true;
}
static bool fs_erase(const char *name) {
  uint8_t *r = fs_find(name);
  if (!r) return false;
  uint16_t size = (uint16_t)(r[0] | r[1] << 8);
  uint32_t o = (uint32_t)(r - s_fs.mem);
  memmove(r, r + size, s_fs.used - o - size);
  s_fs.used -= size;
  return true;
}
static bool fs_exists(const char *name) { return fs_find(name) != NULL; }
static const store_ops_t k_fs_ops = {fs_read, fs_write, fs_erase, fs_exists};

static int fs_count(const char *name) {
  int n = 0;
  uint32_t o = 0;
  while (o < s_fs.used) {
    n += !strcmp((const char *)s_fs.mem + o + 2, name);
    o += (uint16_t)(s_fs.mem[o] | s_fs.mem[o + 1] << 8);
  }
  return n;
}

/* The calculator's save (platform/eadk/save_store.c): two generation-
 * numbered records, the older one replaced each time, so neither a full
 * storage nor a save cut short ever loses the last good record; and
 * nothing else in the storage is disturbed. */
static void test_calculator_save_store(void) {
  memset(&s_fs, 0, sizeof s_fs);
  s_fs.cap = sizeof s_fs.mem;
  /* Someone's Python scripts are already there. */
  CHECK(fs_write("hello.py", "\0print(1)", 9));
  uint8_t buf[SAVE_STORE_MAX], rec[SAVE_BYTES];
  save_t a, b;
  CHECK(save_store_read(&k_fs_ops, buf, sizeof buf) == 0); /* missing */
  /* 300 saves: each reads back; they alternate between the two records
   * (generation wraps past 255); never more than one of each. */
  bool ok = true;
  for (uint32_t i = 1; i <= 300; i++) {
    save_clear(&a);
    a.best_session = i;
    save_encode(&a, rec);
    ok &= save_store_write(&k_fs_ops, rec, SAVE_BYTES);
    uint32_t n = save_store_read(&k_fs_ops, buf, sizeof buf);
    ok &= n == SAVE_BYTES && save_decode(&b, buf, n) && b.best_session == i;
    ok &= fs_count(SAVE_STORE_A) <= 1 && fs_count(SAVE_STORE_B) <= 1;
  }
  CHECK(ok);
  CHECK(fs_count(SAVE_STORE_A) == 1 && fs_count(SAVE_STORE_B) == 1);
  /* Once both records exist, saving moves no record: a script written
   * after them stays at the same address, byte for byte (Epsilon caches
   * record pointers). */
  CHECK(fs_write("later.py", "\0x=2", 5));
  const uint8_t *later = fs_find("later.py");
  const uint32_t used = s_fs.used;
  for (uint32_t i = 301; i <= 310; i++) {
    save_clear(&a);
    a.best_session = i;
    save_encode(&a, rec);
    CHECK(save_store_write(&k_fs_ops, rec, SAVE_BYTES));
    uint32_t m = save_store_read(&k_fs_ops, buf, sizeof buf);
    CHECK(m == SAVE_BYTES && save_decode(&b, buf, m) && b.best_session == i);
    CHECK(fs_find("later.py") == later && s_fs.used == used &&
          !memcmp(later + 2, "later.py\0\0x=2", 14));
  }
  CHECK(fs_erase("later.py"));
  size_t len;
  const char *py = fs_read("hello.py", &len);
  CHECK(py && len == 9 && !memcmp(py, "\0print(1)", 9));
  /* Storage full: in place needs no room, so saving still works. */
  s_fs.fail_writes = true;
  save_clear(&a);
  a.best_session = 999;
  save_encode(&a, rec);
  CHECK(save_store_write(&k_fs_ops, rec, SAVE_BYTES));
  s_fs.fail_writes = false;
  uint32_t n = save_store_read(&k_fs_ops, buf, sizeof buf);
  CHECK(n && save_decode(&b, buf, n) && b.best_session == 999);
  /* Damage to the newest record: it reads back, and the game's own
   * checks (version, size, CRC) turn it away: a fresh save, no crash. */
  buf[20] ^= 0x10;
  CHECK(save_check(buf, n) == SAVE_CORRUPT);

  /* A first save into a full storage fails, and the last good one (the
   * other slot) stays. */
  memset(&s_fs, 0, sizeof s_fs);
  s_fs.cap = sizeof s_fs.mem;
  save_clear(&a);
  a.best_session = 1;
  save_encode(&a, rec);
  CHECK(save_store_write(&k_fs_ops, rec, SAVE_BYTES)); /* A */
  s_fs.fail_writes = true;
  a.best_session = 2;
  save_encode(&a, rec);
  CHECK(!save_store_write(&k_fs_ops, rec, SAVE_BYTES)); /* B: no room */
  s_fs.fail_writes = false;
  n = save_store_read(&k_fs_ops, buf, sizeof buf);
  CHECK(n && save_decode(&b, buf, n) && b.best_session == 1);
  /* Wrong-sized leftovers of a name (the library appends): cleared, and
   * the save written fresh. */
  memset(&s_fs, 0, sizeof s_fs);
  s_fs.cap = sizeof s_fs.mem;
  CHECK(fs_write(SAVE_STORE_A, "\x05garbage", 8));
  CHECK(fs_write(SAVE_STORE_A, "\x05garbage", 8));
  CHECK(fs_write(SAVE_STORE_B, "\x06garbage", 8));
  for (int k = 0; k < 2; k++) {
    a.best_session = 50 + (uint32_t)k;
    save_encode(&a, rec);
    CHECK(save_store_write(&k_fs_ops, rec, SAVE_BYTES));
  }
  CHECK(fs_count(SAVE_STORE_A) == 1 && fs_count(SAVE_STORE_B) == 1);
  n = save_store_read(&k_fs_ops, buf, sizeof buf);
  CHECK(n == SAVE_BYTES && save_decode(&b, buf, n) && b.best_session == 51);
}

/* A save from a newer version of the game: the game starts fresh and
 * never overwrites it, even when a challenge is completed. */
static void test_newer_save_kept(void) {
  save_t a;
  save_clear(&a);
  a.done = 0x7u;
  uint8_t rec[SAVE_BYTES];
  save_encode(&a, rec);
  rec[4] = SAVE_VERSION + 1; /* version, then a valid CRC over it */
  uint32_t crc = save_crc32(rec, SAVE_BYTES - 4);
  for (int i = 0; i < 4; i++) rec[SAVE_BYTES - 4 + i] = (uint8_t)(crc >> 8 * i);
  CHECK(save_check(rec, SAVE_BYTES) == SAVE_NEWER);
  memcpy(s_save_store, rec, SAVE_BYTES);
  s_save_len = SAVE_BYTES;
  s_save_writes = 0;
  run_replay("tests/replays/challenge_stairs.txt"); /* completes one */
  CHECK(game_save()->done != 0);         /* in this session ... */
  CHECK(s_save_writes == 0);             /* ... but nothing written */
  CHECK(!memcmp(s_save_store, rec, SAVE_BYTES));
  s_save_len = 0;
  park_set_level(&k_level_lab);
}

/* Runs every test, or (with arguments) only those whose name contains
 * one of them (=NAME: exactly that one); --list prints their names
 * instead (tools/run-tests.py runs them on every core). */
static char **s_only;
static int s_n_only;
static bool s_list;
static bool selected(const char *name) {
  if (!s_n_only) return true;
  for (int i = 0; i < s_n_only; i++) {
    const char *a = s_only[i];
    if (a[0] == '=' ? !strcmp(name, a + 1) : strstr(name, a) != NULL) return true;
  }
  return false;
}
#define RUN(t) \
  do { \
    if (s_list) \
      puts(#t); \
    else if (selected(#t)) \
      t(); \
  } while (0)

/* `run_tests --trace FILE`: plays a replay and prints the skater each
 * frame (for writing replays). */
static int trace_replay(const char *path) {
  replay_t r;
  char err[256];
  if (!replay_load(path, &r, err, sizeof err)) {
    fprintf(stderr, "%s: %s\n", path, err);
    return 1;
  }
  title_init(r.seed);
  if (r.start[0] && !game_start_level(r.start)) return 1;
  for (uint32_t f = 0; f < r.total_frames; f++) {
    buttons_t held = replay_buttons_at(&r, f);
    for (int t = 0; t < TICKS_PER_FRAME; t++) game_update(held);
    const skater_t *sk = game_skater();
    const tricks_t *tr = game_tricks();
    printf("%u: x %.2f y %.2f z %.2f v %.2f %s up %.2f flip %.2f spin %.0f "
           "land %u q %d bail %u/%d pump %+.2f re %d combo %d total %u\n", f,
           sk->pos.x, sk->pos.y, sk->pos.z, skater_speed(sk),
           skater_bailing(sk) ? "BAIL" : sk->grounded ? "GND" : "AIR",
           sk->up.y, sk->body_flip, sk->air_spin * 57.2958f, sk->landings,
           sk->land_quality, sk->bails, sk->bail_reason, sk->pump_gain,
           sk->reentry, tr->combo_n, tr->total);
  }
  replay_free(&r);
  return 0;
}

/* ------------------------------------------------ characters, quirks ---- */

static int character_named(const char *name) {
  for (int c = 0; c < CHARACTER_COUNT; c++)
    if (!strcmp(k_characters[c].name, name)) return c;
  return -1;
}

static const rider_t *rider_of(const char *name) {
  int c = character_named(name);
  CHECK(c >= 0);
  return &k_characters[c < 0 ? 0 : c].rider;
}

/* A trick_sim skater with rider r and its own seed. */
static void quirk_sim(trick_sim_t *m, const rider_t *r, uint32_t seed,
                      float speed) {
  trick_sim_reset(m, speed, false);
  m->sk.rng = 0x51ED270Bu ^ (seed * 2654435761u);
  skater_set_rider(&m->sk, r);
}

/* Of n seeded flicks from -> to at 4 m/s by rider r, how many land (the
 * rest bail; *why: the reason of the last bail). */
static int flicks_landed(const rider_t *r, int from, int to, int n,
                         bail_reason_t *why) {
  int landed = 0;
  for (int i = 0; i < n; i++) {
    trick_sim_t m;
    quirk_sim(&m, r, (uint32_t)i, 4.0f);
    trick_sim_flick(&m, from, to, 0);
    if (m.sk.bails == 0 && m.sk.landings == 1) landed++;
    else if (why) *why = m.sk.bail_reason;
  }
  return landed;
}

/* Rides rider r on endless flat ground for `seconds` (the lab's open
 * ground, the board put back each tick so it never meets anything),
 * holding OK (push) unless `coast`; after each bail's respawn it is moving
 * again. Counts bails by reason into bails[]; *ride: s on the board and
 * moving (riding time). For a FALL rider, *gap_sum / *gaps sum the time
 * from each respawn (or the start) to the fall. */
typedef struct {
  int bails[BAIL_CRASHOUT + 1];
  float ride, gap_sum, gap_min;
  int gaps, sleeps;
  float sleep_s;   /* s asleep in all */
} flat_ride_t;

static void flat_ride(const rider_t *r, uint32_t seed, float seconds,
                      bool coast, flat_ride_t *out) {
  memset(out, 0, sizeof *out);
  out->gap_min = 1e9f;
  park_set_level(&k_level_lab);
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  sk.rng = 0x1234567u ^ (seed * 2654435761u);
  const vec3_t home = v3(12.0f, 0.0f, 20.0f);
  skater_reset(&sk, home.x, home.z, 0.0f);
  skater_set_rider(&sk, r);
  sk.vel = v3(0.0f, 0.0f, -5.0f);
  uint32_t bails = 0, respawns = 0;
  bool asleep = false;
  int n = (int)(seconds * TICK_HZ);
  for (int i = 0; i < n; i++) {
    skater_input_t in = inp(!coast, false, false, false);
    float spawn_t = sk.spawn_t;
    skater_step(&sk, in);
    if (sk.bails != bails) {
      bails = sk.bails;
      out->bails[sk.bail_reason]++;
      if (sk.bail_reason == BAIL_FALL) {
        out->gap_sum += spawn_t;
        out->gaps++;
        if (spawn_t < out->gap_min) out->gap_min = spawn_t;
      }
    }
    if (sk.respawns != respawns) { /* rolling again from home */
      respawns = sk.respawns;
      sk.vel = v3(0.0f, 0.0f, -5.0f);
    }
    if (!skater_bailing(&sk)) {
      sk.pos = home;
      for (int k = 0; k < 2; k++) sk.safe_pos[k] = home;
      if (!skater_asleep(&sk)) out->ride += TICK_DT;
    }
    if (skater_asleep(&sk)) out->sleep_s += TICK_DT;
    if (skater_asleep(&sk) && !asleep) out->sleeps++;
    asleep = skater_asleep(&sk);
  }
}

/* Riding across the city half pipe from its flat at 8.5 m/s with rider r
 * (no input): *climb_bail if the first climb up a wall bailed (BAIL_SHAKY),
 * else *reentry_bail if the re-entry landing after it did. */
static void halfpipe_pass(const rider_t *r, uint32_t seed, bool *climb_bail,
                          bool *reentry_bail) {
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  park_set_level(&k_level_city);
  sk.rng = 0xA5A5F00Du ^ (seed * 2654435761u);
  skater_reset(&sk, 126.0f, -37.7f, 0.0f);
  skater_set_rider(&sk, r);
  sk.vel = v3(0.0f, 0.0f, -8.5f);
  *climb_bail = *reentry_bail = false;
  bool climbed = false;
  for (int i = 0; i < 6 * TICK_HZ; i++) {
    skater_step(&sk, inp(false, false, false, false));
    if (skater_bailing(&sk)) {
      CHECK(sk.bail_reason == BAIL_SHAKY);
      if (climbed) *reentry_bail = true;
      else *climb_bail = climbed = true;
      break;
    }
    if (sk.climbing) climbed = true;
    if (sk.landings) break; /* the re-entry stood */
  }
  CHECK(climbed || r->trans_bail <= 0.0f); /* (only tracked for those) */
  park_set_level(&k_level_lab);
}

/* The table: ten riders, each with a quirk line; their stats as asked. */
static void test_character_data(void) {
  CHECK(CHARACTER_COUNT == 10);
  for (int c = 0; c < CHARACTER_COUNT; c++) {
    const character_t *ch = &k_characters[c];
    CHECK(ch->name && ch->name[0] && ch->quirk && ch->quirk[0]);
    CHECK(text_width(ch->quirk) <= FB_W - 8);
    for (int i = 0; i < RIG_PARTS; i++)
      CHECK(ch->part[i] && ch->part[i]->n_verts <= R_MAX_VERTS);
    const rider_t *r = &ch->rider;
    CHECK(r->land_chance >= 0.0f && r->land_chance <= 1.0f); /* Ryan: 0 */
    CHECK(r->bail_drama >= 1.0f && r->bail_slide >= 1.0f);
    CHECK(memcmp(r, &k_rider_neutral, sizeof *r) != 0); /* all have one */
  }
  const rider_t *r;
  r = rider_of("ANZU");
  CHECK(r->pop_height == 0.5f);
  r = rider_of("GEORGE");
  CHECK(r->land_chance == 0.25f && r->grind_chance == 0.25f &&
        r->ollie_chance == 0.9f && r->bail_drama > 1.0f &&
        r->event == QUIRK_EV_CRASHOUT && r->event_every == 30.0f &&
        r->event_chance == 0.5f);
  r = rider_of("STEFAN");
  CHECK(r->event == QUIRK_EV_SLEEP && r->event_every == 120.0f &&
        r->event_chance == 0.5f);
  r = rider_of("ETHAN");
  CHECK(r->event == QUIRK_EV_FALL && r->event_every == 45.0f &&
        r->bail_slide == 3.0f);
  r = rider_of("JONNY");
  CHECK(r->push_speed == 1.5f && r->pump_speed == 1.5f &&
        near_eq(r->land_limit, 1.0f / 1.5f, 1e-6f));
  r = rider_of("ROBERT");
  CHECK(r->carve == 1.5f && r->spin == 1.5f && r->land_chance == 0.75f);
  r = rider_of("ANYA");
  CHECK(r->trans_bail == 0.15f);
  r = rider_of("EDIE");
  CHECK(r->ollie_max_pop == 0.5f);
  r = rider_of("MCSHANE");
  CHECK(r->push_speed == 1.5f && r->pump_speed == 1.5f);
  CHECK(k_characters[character_named("MCSHANE")].height > 1.05f);
  /* McShane is otherwise neutral: no downsides. */
  r = rider_of("RYAN");
  CHECK(r->push_bail == 0.75f && r->land_chance == 0.25f &&
        r->ollie_chance == 0.25f && r->grind_chance == 0.25f &&
        r->prove_tricks == 2 && r->trans_bail == 0.0f &&
        r->event == QUIRK_EV_NONE);
  r = rider_of("MCSHANE");
  rider_t mc = *r;
  mc.push_speed = mc.pump_speed = 1.0f;
  CHECK(!memcmp(&mc, &k_rider_neutral, sizeof mc));
}

/* Landing rolls over many seeded tries: George lands 1 in 4 tricks, 9 in
 * 10 ollies and 1 in 4 lock-ons; Robert 3 in 4 tricks; Edie's ollies all
 * bail, her kickflips don't; a neutral rider lands all and never touches
 * the random state. */
static void test_quirk_landings(void) {
  const int n = 400;
  bail_reason_t why = BAIL_NONE;
  const rider_t *george = rider_of("GEORGE"), *robert = rider_of("ROBERT");
  const rider_t *edie = rider_of("EDIE");
  int g_flip = flicks_landed(george, 2, 7, n, &why);
  CHECK(why == BAIL_LUCK);
  int g_ollie = flicks_landed(george, 2, 8, n, &why);
  CHECK(why == BAIL_LUCK);
  int r_flip = flicks_landed(robert, 2, 7, n, &why);
  int r_ollie = flicks_landed(robert, 2, 8, n, NULL);
  int e_ollie = flicks_landed(edie, 2, 8, n, &why);
  CHECK(why == BAIL_OLLIE);
  int e_nollie = flicks_landed(edie, 8, 2, 50, NULL);
  int e_flip = flicks_landed(edie, 2, 7, n, NULL);
  int neutral = flicks_landed(&k_rider_neutral, 2, 7, 50, NULL);
  /* lock-ons onto the lab rail */
  int g_grind = 0;
  for (int i = 0; i < n; i++) {
    trick_sim_t m;
    grind_sim_reset(&m, 4.1f, 0.66f, v3(0.0f, 0.0f, -5.0f), 0.0f, false);
    m.sk.rng = 77u + (uint32_t)i * 2654435761u;
    skater_set_rider(&m.sk, george);
    grind_sim_lock(&m, 0);
    CHECK(m.sk.grinds == 1);
    if (!skater_bailing(&m.sk)) g_grind++;
    else CHECK(m.sk.bail_reason == BAIL_LUCK);
  }
  printf("quirks: of %d, George lands %d kickflips (25%%), %d ollies (90%%), "
         "%d lock-ons (25%%); Robert %d kickflips (75%%), %d ollies; Edie %d "
         "ollies, %d/50 nollies, %d kickflips\n",
         n, g_flip, g_ollie, g_grind, r_flip, r_ollie, e_ollie, e_nollie,
         e_flip);
  /* within about 3 standard deviations of the chance */
  CHECK(g_flip > 72 && g_flip < 128);
  CHECK(g_ollie > 342 && g_ollie < 378);
  CHECK(g_grind > 72 && g_grind < 128);
  CHECK(r_flip > 272 && r_flip < 328);
  CHECK(r_ollie == n);
  CHECK(e_ollie == 0 && e_nollie == 0 && e_flip == n);
  CHECK(neutral == 50);
  /* Edie's limit is a pop speed: one under it stands. */
  rider_t soft = *edie;
  soft.ollie_max_pop = 5.0f;
  CHECK(flicks_landed(&soft, 2, 8, 20, NULL) == 20);
  /* The neutral rider rolls nothing: the random state is as it was. */
  trick_sim_t m;
  quirk_sim(&m, &k_rider_neutral, 3, 4.0f);
  uint32_t rng = m.sk.rng;
  CHECK(trick_sim_flick(&m, 2, 7, 0) == TRICK_KICKFLIP);
  CHECK(m.sk.bails == 0 && m.sk.rng == rng);
}

/* Stat modifiers: Anzu pops half as high; Jonny and McShane push to 1.5x
 * the top speed; Robert carves and spins 1.5x as fast; Jonny bails a
 * landing tilted 35 degrees (inside the normal 45); Ethan's bails slide 3x
 * as far. */
static void test_quirk_stats(void) {
  trick_sim_t m;
  quirk_sim(&m, &k_rider_neutral, 1, 4.0f);
  trick_sim_flick(&m, 2, 8, 0);
  float h_neutral = m.max_y;
  quirk_sim(&m, rider_of("ANZU"), 1, 4.0f);
  trick_sim_flick(&m, 2, 8, 0);
  float h_anzu = m.max_y;
  printf("quirks: ollie height %.3f m, Anzu %.3f m (x%.2f)\n", h_neutral,
         h_anzu, h_anzu / h_neutral);
  CHECK(m.sk.bails == 0 && h_anzu / h_neutral > 0.45f &&
        h_anzu / h_neutral < 0.55f);

  /* Top pushing speed on endless flat. */
  const char *fast[] = {"JONNY", "MCSHANE", NULL};
  for (int k = 0; k < 3; k++) {
    const rider_t *r = k < 2 ? rider_of(fast[k]) : &k_rider_neutral;
    skater_t sk;
    memset(&sk, 0, sizeof sk);
    skater_reset(&sk, 12.0f, 20.0f, 0.0f);
    skater_set_rider(&sk, r);
    float top = 0.0f;
    for (int i = 0; i < 20 * TICK_HZ; i++) {
      skater_step(&sk, inp(true, false, false, false));
      sk.pos = v3(12.0f, 0.0f, 20.0f);
      if (skater_speed(&sk) > top) top = skater_speed(&sk);
    }
    printf("quirks: %s pushes to %.2f m/s\n", k < 2 ? fast[k] : "neutral",
           top);
    CHECK(near_eq(top, PUSH_MAX_SPEED * r->push_speed, 0.02f));
  }

  /* Carving (on the flat at 3 m/s) and air spins, 10 ticks of LEFT. */
  float turned[2], spun[2];
  for (int k = 0; k < 2; k++) {
    const rider_t *r = k ? rider_of("ROBERT") : &k_rider_neutral;
    skater_t sk;
    memset(&sk, 0, sizeof sk);
    skater_reset(&sk, 12.0f, 20.0f, 0.0f);
    skater_set_rider(&sk, r);
    sk.vel = v3(0.0f, 0.0f, -3.0f);
    vec3_t f0 = sk.fwd;
    for (int i = 0; i < 10; i++)
      skater_step(&sk, inp(false, true, false, false));
    turned[k] = m_atan2f(v3_length(v3_cross(f0, sk.fwd)), v3_dot(f0, sk.fwd));
    skater_reset(&sk, 12.0f, 20.0f, 0.0f);
    skater_set_rider(&sk, r);
    sk.pos.y = 5.0f;
    sk.grounded = false;
    for (int i = 0; i < 10; i++)
      skater_step(&sk, inp(false, true, false, false));
    spun[k] = sk.air_spin;
  }
  printf("quirks: 10 ticks carving %.3f rad, Robert %.3f; spinning %.3f, "
         "Robert %.3f\n", turned[0], turned[1], spun[0], spun[1]);
  CHECK(near_eq(turned[1] / turned[0], 1.5f, 0.01f));
  CHECK(near_eq(spun[1] / spun[0], 1.5f, 0.001f));

  /* A landing tilted 35 degrees (rolled toward the toe edge). */
  for (int k = 0; k < 2; k++) {
    skater_t sk;
    memset(&sk, 0, sizeof sk);
    skater_reset(&sk, 12.0f, 20.0f, 0.0f);
    skater_set_rider(&sk, k ? rider_of("JONNY") : &k_rider_neutral);
    sk.pos.y = 0.02f;
    sk.vel = v3(0.0f, -2.0f, -4.0f);
    sk.grounded = false;
    sk.up = v3_rotate(sk.up, sk.fwd, DEG2RAD(35.0f));
    for (int i = 0; i < 10 && !sk.landings; i++)
      skater_step(&sk, inp(false, false, false, false));
    CHECK(sk.landings == 1);
    CHECK(k ? sk.bails == 1 && sk.bail_reason == BAIL_TILT : sk.bails == 0);
  }

  /* Bail slide: a kickflip bailed (chance 0) at 6 m/s. */
  float slide[2];
  for (int k = 0; k < 2; k++) {
    rider_t r = k ? *rider_of("ETHAN") : k_rider_neutral;
    r.land_chance = 0.0f;
    r.event = QUIRK_EV_NONE;
    quirk_sim(&m, &r, 5, 6.0f);
    trick_sim_frames(&m, BTN_NUM(2), 2);
    trick_sim_frames(&m, BTN_NUM(7), 2);
    for (int i = 0; i < 90 && !skater_bailing(&m.sk); i++)
      trick_sim_frames(&m, 0, 1);
    CHECK(skater_bailing(&m.sk) && m.sk.bail_reason == BAIL_LUCK);
    vec3_t p0 = m.sk.pos;
    vec3_t last = p0;
    while (skater_bailing(&m.sk)) {
      last = m.sk.pos;
      trick_sim_frames(&m, 0, 1);
    }
    slide[k] = v3_length(v3_sub(last, p0));
  }
  printf("quirks: bail slides %.2f m, Ethan %.2f m (x%.2f)\n", slide[0],
         slide[1], slide[1] / slide[0]);
  CHECK(slide[1] / slide[0] > 2.7f && slide[1] / slide[0] < 3.3f);
}

/* Anya: an extra 15% bail on each transition event: the first climb up the
 * city half pipe's wall, then the re-entry landing after it. */
static void test_quirk_transitions(void) {
  const int n = 300;
  int climb = 0, reentry = 0, reached = 0;
  for (int i = 0; i < n; i++) {
    bool c, r;
    halfpipe_pass(rider_of("ANYA"), (uint32_t)i, &c, &r);
    climb += c;
    if (!c) {
      reached++;
      reentry += r;
    }
  }
  bool c, r;
  halfpipe_pass(&k_rider_neutral, 0, &c, &r);
  CHECK(!c && !r);
  printf("quirks: Anya bails %d of %d climbs (15%%), %d of %d re-entries "
         "(15%%)\n", climb, n, reentry, reached);
  CHECK(climb > 26 && climb < 64);
  CHECK(reentry > (int)(0.15f * reached) - 19 &&
        reentry < (int)(0.15f * reached) + 19);
}

/* The random events over long seeded rides: George crashes out on half of
 * his 30 s rolls, Stefan falls asleep on half of his 120 s ones, Ethan
 * falls 45 s after a respawn on average and never within 10 s. */
static void test_quirk_events(void) {
  flat_ride_t f;
  /* George: 120 rolls. */
  const float g_every = rider_of("GEORGE")->event_every;
  flat_ride(rider_of("GEORGE"), 1, 120.0f * g_every, false, &f);
  float rolls = f.ride / g_every;
  printf("quirks: George %d crashouts in %.0f rolls (50%%), %d other bails\n",
         f.bails[BAIL_CRASHOUT], rolls, f.bails[BAIL_LUCK]);
  CHECK(f.bails[BAIL_CRASHOUT] > (int)(0.5f * rolls) - 17 &&
        f.bails[BAIL_CRASHOUT] < (int)(0.5f * rolls) + 17);
  /* Stefan: 100 rolls. Rolling on, he wakes; never stopped, never hit. */
  flat_ride(rider_of("STEFAN"), 2, 100.0f * 120.0f, false, &f);
  rolls = f.ride / 120.0f;
  printf("quirks: Stefan fell asleep %d times in %.0f rolls (50%%), %.1f s "
         "each\n", f.sleeps, rolls, f.sleep_s / (f.sleeps ? f.sleeps : 1));
  CHECK(f.sleeps > (int)(0.5f * rolls) - 15 &&
        f.sleeps < (int)(0.5f * rolls) + 15);
  CHECK(near_eq(f.sleep_s / f.sleeps, SLEEP_TIME, 0.05f));
  CHECK(f.bails[BAIL_ASLEEP] == 0);
  /* Ethan: 200 falls or so. */
  flat_ride(rider_of("ETHAN"), 3, 200.0f * 47.0f, false, &f);
  float mean = f.gap_sum / (float)(f.gaps ? f.gaps : 1);
  printf("quirks: Ethan fell %d times, %.1f s after a respawn on average "
         "(45), %.1f s the soonest\n", f.gaps, mean, f.gap_min);
  CHECK(f.gaps > 150 && mean > 39.0f && mean < 51.0f);
  CHECK(f.gap_min >= QUIRK_FALL_GRACE);
  /* Neutral riders have no events. */
  flat_ride(&k_rider_neutral, 4, 600.0f, false, &f);
  int any = 0;
  for (int i = 0; i <= BAIL_CRASHOUT; i++) any += f.bails[i];
  CHECK(any == 0 && f.sleeps == 0);
}

/* A crashout and a nap in detail: the crashout stops the rider dead,
 * standing, the board thrown high, and respawns after CRASHOUT_TIME;
 * asleep, keys do nothing, mashing OK wakes sooner, and slowing to a
 * stop (or a wall) bails. */
static void test_quirk_event_details(void) {
  park_set_level(&k_level_lab);
  rider_t crash = k_rider_neutral;
  crash.event = QUIRK_EV_CRASHOUT;
  crash.event_every = 1.0f;
  crash.event_chance = 1.0f;
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  skater_reset(&sk, 12.0f, 20.0f, 0.0f);
  skater_set_rider(&sk, &crash);
  sk.vel = v3(0.0f, 0.0f, -5.0f);
  int t = 0;
  while (!skater_bailing(&sk) && t++ < 2 * TICK_HZ)
    skater_step(&sk, inp(false, false, false, false));
  CHECK(skater_bailing(&sk) && sk.bail_reason == BAIL_CRASHOUT);
  CHECK(t >= TICK_HZ - 1 && t <= TICK_HZ + 1); /* after 1 s of riding */
  CHECK(skater_speed(&sk) == 0.0f && sk.board_vel.y > 5.0f &&
        v3_length(sk.board_spin) > 10.0f);
  uint32_t respawns = sk.respawns;
  float top = 0.0f;
  for (t = 0; sk.respawns == respawns && t < 5 * TICK_HZ; t++) {
    skater_step(&sk, inp(false, false, false, false));
    CHECK(sk.respawns != respawns || sk.tumble == 0.0f); /* standing */
    if (sk.board_pos.y > top) top = sk.board_pos.y;
  }
  CHECK(near_eq((float)t * TICK_DT, CRASHOUT_TIME, 2.0f * TICK_DT));
  CHECK(top > 2.5f); /* thrown well up */

  rider_t nap = k_rider_neutral;
  nap.event = QUIRK_EV_SLEEP;
  nap.event_every = 0.5f;
  nap.event_chance = 1.0f;
  for (int mash = 0; mash < 2; mash++) {
    skater_reset(&sk, 12.0f, 20.0f, 0.0f);
    skater_set_rider(&sk, &nap);
    sk.vel = v3(0.0f, 0.0f, -6.0f);
    while (!skater_asleep(&sk)) skater_step(&sk, inp(!mash, false, false, false));
    vec3_t f0 = sk.fwd;
    float v0 = skater_speed(&sk);
    int asleep = 0;
    for (t = 0; skater_asleep(&sk) && t < 5 * TICK_HZ; t++) {
      /* pushing and carving do nothing; OK pressed every 4 ticks wakes */
      bool push = mash ? t % 4 < 2 : true;
      skater_step(&sk, inp(push, true, false, false));
      sk.pos = v3(12.0f, 0.0f, 20.0f);
      asleep++;
    }
    CHECK(!skater_bailing(&sk));
    CHECK(v3_dot(f0, sk.fwd) > 0.9999f && skater_speed(&sk) < v0);
    printf("quirks: asleep %.2f s %s\n", asleep * TICK_DT,
           mash ? "mashing OK" : "holding OK");
    CHECK(mash ? asleep * TICK_DT < 1.0f
               : near_eq(asleep * TICK_DT, SLEEP_TIME, 2.0f * TICK_DT));
  }
  /* Slowing to a stop asleep: a bail. */
  skater_reset(&sk, 12.0f, 20.0f, 0.0f);
  nap.event_every = 0.05f;
  skater_set_rider(&sk, &nap);
  sk.vel = v3(0.0f, 0.0f, -1.05f);
  for (t = 0; !skater_bailing(&sk) && t < 5 * TICK_HZ; t++)
    skater_step(&sk, inp(false, false, false, false));
  CHECK(skater_bailing(&sk) && sk.bail_reason == BAIL_ASLEEP);
  /* Rolling asleep into the side of the lab's ledge (x -5.1 .. -3.9). */
  skater_reset(&sk, -8.0f, 1.0f, -0.5f * M_PI_F);
  skater_set_rider(&sk, &nap);
  sk.vel = v3(2.5f, 0.0f, 0.0f); /* (faster, head-on is BAIL_WALL) */
  for (t = 0; !skater_bailing(&sk) && t < 5 * TICK_HZ; t++)
    skater_step(&sk, inp(false, false, false, false));
  CHECK(skater_bailing(&sk) && sk.bail_reason == BAIL_ASLEEP &&
        sk.wall_hits > 0);
}

/* Ryan, after each (re)spawn: the first push stands 1 time in 4 (else
 * BAIL_PUSH as it kicks off), tricks land and lock-ons hold 1 in 4; once
 * the push and two tricks have, AURA shows and he rides as the neutral
 * rider until the next bail, which brings it all back. */
static bool ryan_proven(const skater_t *sk) {
  return sk->push_proven && sk->tricks_proven >= 2 &&
         !memcmp(&sk->rider, &k_rider_neutral, sizeof(rider_t));
}

static void test_quirk_ryan(void) {
  const rider_t *ryan = rider_of("RYAN");
  const int n = 400;
  /* The first push off from a standstill. */
  int stood[2] = {0, 0};
  for (int k = 0; k < 2; k++) {
    const rider_t *r = k ? &k_rider_neutral : ryan;
    for (int i = 0; i < n; i++) {
      skater_t sk;
      memset(&sk, 0, sizeof sk);
      park_set_level(&k_level_lab);
      sk.rng = 0xC0FFEEu ^ ((uint32_t)i * 2654435761u);
      skater_reset(&sk, 12.0f, 20.0f, 0.0f);
      skater_set_rider(&sk, r);
      float top = 0.0f;
      int t = 0;
      for (; t < 2 * TICK_HZ && !skater_bailing(&sk); t++) {
        skater_step(&sk, inp(true, false, false, false));
        if (skater_speed(&sk) > top) top = skater_speed(&sk);
      }
      if (!skater_bailing(&sk)) {
        stood[k]++;
        CHECK(top > 3.0f); /* the pushes after the first are safe */
        CHECK(k || (sk.push_proven && sk.tricks_proven == 0));
      } else {
        CHECK(sk.bail_reason == BAIL_PUSH);
        CHECK(t * TICK_DT <= PUSH_STEP_TIME + 2.0f * TICK_DT && top < 0.5f);
      }
    }
  }
  /* Tricks before he has proved himself: 1 in 4. */
  bail_reason_t why = BAIL_NONE;
  int flips = flicks_landed(ryan, 2, 7, n, &why);
  CHECK(why == BAIL_LUCK);
  int ollies = flicks_landed(ryan, 2, 8, n, &why);
  int locks = 0;
  for (int i = 0; i < n; i++) {
    trick_sim_t m;
    grind_sim_reset(&m, 4.1f, 0.66f, v3(0.0f, 0.0f, -5.0f), 0.0f, false);
    m.sk.rng = 99u + (uint32_t)i * 2654435761u;
    skater_set_rider(&m.sk, ryan);
    grind_sim_lock(&m, 0);
    locks += !skater_bailing(&m.sk);
  }
  printf("quirks: Ryan stays on %d of %d first push-offs, lands %d kickflips, "
         "%d ollies, holds %d lock-ons (each 25%%)\n",
         stood[0], n, flips, ollies, locks);
  CHECK(stood[0] > 72 && stood[0] < 128 && stood[1] == n);
  CHECK(flips > 72 && flips < 128 && ollies > 72 && ollies < 128);
  CHECK(locks > 72 && locks < 128);

  /* The whole run: push, ollie, ollie from a standstill, many seeds: all
   * three stand 1 time in 64. Proven: AURA, and nothing bails him. */
  const int runs = 3000;
  int proven = 0, auras = 0;
  for (int i = 0; i < runs; i++) {
    trick_sim_t m;
    quirk_sim(&m, ryan, 7000u + (uint32_t)i, 0.0f);
    for (int t = 0; t < TICK_HZ && !skater_bailing(&m.sk); t++) { /* push */
      skater_input_t in = inp(true, false, false, false);
      tricks_input(&m.tr, &m.sk, BTN_OK, &in);
      skater_step(&m.sk, in);
      tricks_after_step(&m.tr, &m.sk);
    }
    for (int k = 0; k < 2 && !skater_bailing(&m.sk); k++)
      trick_sim_flick(&m, 2, 8, 0);
    if (!ryan_proven(&m.sk)) {
      CHECK(!skater_aura(&m.sk));
      continue;
    }
    proven++;
    auras += skater_aura(&m.sk);
    if (proven > 5) continue;
    /* Rides as anyone: kickflips land, pushes are fine. */
    for (int k = 0; k < 6; k++) {
      trick_sim_flick(&m, 2, 7, 0);
      CHECK(!skater_bailing(&m.sk) && ryan_proven(&m.sk));
      trick_sim_frames(&m, 0, 10);
    }
    CHECK(!skater_aura(&m.sk)); /* the message has gone (AURA_TIME) */
    /* The next bail (here a wall-less respawn) puts him back. */
    skater_respawn(&m.sk);
    CHECK(!memcmp(&m.sk.rider, ryan, sizeof(rider_t)) &&
          !m.sk.push_proven && m.sk.tricks_proven == 0);
  }
  printf("quirks: Ryan proved himself in %d of %d runs (1 in 64: %d)\n",
         proven, runs, runs / 64);
  CHECK(proven > 25 && proven < 70 && auras == proven);

  /* No AURA on a clock any more: standing about for two minutes. */
  skater_t sk;
  memset(&sk, 0, sizeof sk);
  skater_reset(&sk, 12.0f, 20.0f, 0.0f);
  skater_set_rider(&sk, ryan);
  for (int i = 0; i < 120 * TICK_HZ; i++) {
    skater_step(&sk, inp(false, false, false, false));
    CHECK(!skater_aura(&sk));
  }

  /* In the game: proving shows AURA across the top. */
  static color_t fb[FB_H][FB_W];
  title_init(0);
  game_set_quirks(true);
  game_debug_character(character_named("RYAN"));
  CHECK(game_start_level("city"));
  skater_t *gs = (skater_t *)game_skater(); /* (a test may) */
  gs->push_proven = true; /* push and one trick done ... */
  gs->tricks_proven = 1;
  gs->rider.ollie_chance = 1.0f; /* ... and this ollie lands */
  gs->vel = v3(0.0f, 0.0f, 3.0f);
  game_frame(BTN_NUM(2));
  game_frame(BTN_NUM(8));
  for (int i = 0; i < 60 && !gs->landings; i++) game_frame(0);
  CHECK(gs->landings == 1 && gs->bails == 0 && skater_aura(gs));
  CHECK(render_game(fb));
  int glow = 0;
  for (int y = 0; y < 50; y++)
    for (int x = 0; x < FB_W; x++) glow += fb[y][x] == RGB565(70, 30, 110);
  printf("quirks: AURA on screen, %d glow px\n", glow);
  CHECK(glow > 100);
  for (int i = 0; i < (int)(AURA_TIME * 30.0f) + 2; i++) game_frame(0);
  CHECK(!skater_aura(gs) && render_game(fb));
  /* Starting a challenge keeps the proof (only a bail loses it). */
  CHECK(ryan_proven(gs));
  /* pause, DOWN x3 to CHALLENGES (RESUME, RESTART, TELEPORT TO TOP), OK,
   * the first challenge, OK (its card), OK (start) */
  const buttons_t keys[] = {BTN_BACK, BTN_DOWN, BTN_DOWN, BTN_DOWN,
                            BTN_OK,   BTN_OK,   BTN_OK};
  for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    game_frame(0);
    game_frame(keys[i]);
  }
  CHECK(game_state() == 1 && game_chal()->active == 0);
  CHECK(ryan_proven(game_skater()));
  glow = 0;
  for (int y = 0; y < 50; y++)
    for (int x = 0; x < FB_W; x++) glow += fb[y][x] == RGB565(70, 30, 110);
  CHECK(glow == 0);
  game_debug_character(0);
  park_set_level(&k_level_lab);
}

/* QUIRKS OFF: every character rides the neutral rider, so whoever is
 * chosen every challenge plays as the challenge tests (run with quirks
 * off) proved. ON: the table's. The option: on by default, saved from
 * the pause menu and the character screen; game_set_quirks isn't saved. */
static void test_quirks_option(void) {
  s_save_len = 0;
  (game_init)(0); /* the real one: fresh save, quirks on */
  CHECK(game_quirks() && !(game_save()->options & SAVE_OPT_NO_QUIRKS));
  CHECK(!memcmp(&game_skater()->rider, &k_characters[0].rider,
                sizeof(rider_t)));
  for (int c = 0; c < CHARACTER_COUNT; c++) {
    game_debug_character(c);
    game_set_quirks(false);
    CHECK(!memcmp(&game_skater()->rider, &k_rider_neutral, sizeof(rider_t)));
    game_set_quirks(true);
    CHECK(!memcmp(&game_skater()->rider, &k_characters[c].rider,
                  sizeof(rider_t)));
  }
  game_debug_character(0);
  CHECK(s_save_len == 0); /* none of that saved */
  /* Pause menu: BACK, UP UP UP to QUIRKS (above CAMCORDER, QUIT), OK. */
  game_update(0);
  game_update(BTN_OK); /* SKATE */
  CHECK(game_state() == 1 && game_quirks());
  game_frame(BTN_BACK);
  for (int i = 0; i < 3; i++) {
    game_frame(0);
    game_frame(BTN_UP);
  }
  game_frame(0);
  game_frame(BTN_OK);
  CHECK(game_state() == 2 && !game_quirks());
  CHECK(!memcmp(&game_skater()->rider, &k_rider_neutral, sizeof(rider_t)));
  save_t sv;
  CHECK(save_load(&sv) == SAVE_OK && (sv.options & SAVE_OPT_NO_QUIRKS));
  (game_init)(0); /* saved off stays off */
  CHECK(!game_quirks());
  /* The character screen: UP toggles, BACK undoes, OK keeps (saved). */
  game_update(0);
  game_update(BTN_DOWN);
  game_update(0);
  game_update(BTN_OK);
  game_update(0);
  CHECK(game_state() == 5);
  game_update(BTN_UP);
  game_update(0);
  CHECK(game_quirks());
  game_update(BTN_BACK);
  game_update(0);
  CHECK(game_state() == 0 && !game_quirks());
  game_update(BTN_OK);
  game_update(0);
  game_update(BTN_DOWN);
  game_update(0);
  game_update(BTN_OK);
  game_update(0);
  CHECK(game_state() == 0 && game_quirks());
  CHECK(save_load(&sv) == SAVE_OK && !(sv.options & SAVE_OPT_NO_QUIRKS));
  /* PUMP FADE, just above QUIRKS: on in a fresh save; OK turns it off,
   * saved. */
  s_save_len = 0;
  (game_init)(0);
  game_update(0);
  game_update(BTN_OK); /* SKATE */
  game_frame(BTN_BACK);
  for (int i = 0; i < 4; i++) {
    game_frame(0);
    game_frame(BTN_UP);
  }
  game_frame(0);
  CHECK(s_save_len == 0);
  game_frame(BTN_OK);
  CHECK(game_state() == 2);
  CHECK(save_load(&sv) == SAVE_OK && (sv.options & SAVE_OPT_NO_PUMP_FADE) &&
        !(sv.options & SAVE_OPT_NO_QUIRKS));
  s_save_len = 0;
  park_set_level(&k_level_lab);
}

/* In the game: George's crashout fills the screen with its banner and
 * passes; Stefan asleep shows ZZZ and how to wake. */
static void test_quirk_screens(void) {
  static color_t fb[FB_H][FB_W];
  s_save_len = 0;
  for (int who = 0; who < 2; who++) {
    title_init(0);
    game_set_quirks(true);
    game_debug_character(character_named(who ? "STEFAN" : "GEORGE"));
    CHECK(game_start_level("city"));
    skater_t *sk = (skater_t *)game_skater(); /* (a test may) */
    for (int i = 0; i < 30; i++) game_frame(BTN_OK); /* rolling */
    CHECK(skater_speed(sk) > 2.0f);
    const float every = sk->rider.event_every;
    int tries = 0;
    while (!skater_asleep(sk) && !skater_bailing(sk) && tries++ < 60) {
      sk->ride_t = every - TICK_DT; /* the next tick rolls */
      game_frame(0);
    }
    CHECK(who ? skater_asleep(sk)
              : skater_bailing(sk) && sk->bail_reason == BAIL_CRASHOUT);
    game_frame(0);
    CHECK(render_game(fb));
    int banner = 0, zs = 0, hint = 0;
    for (int y = 0; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) {
        banner += fb[y][x] == RGB565(255, 60, 40);
        zs += fb[y][x] == RGB565(240, 240, 255);
        hint += y > FB_H - 24 && fb[y][x] == RGB565(255, 210, 80);
      }
    printf("quirks: %s: banner %d px, Z %d px, hint %d px\n",
           who ? "asleep" : "crashout", banner, zs, hint);
    if (who)
      CHECK(zs > 10 && hint > 20 && banner == 0);
    else
      CHECK(banner > 200 && zs == 0);
    if (!who) {
      for (int i = 0; i < 80; i++) game_frame(0);
      CHECK(!skater_bailing(sk) && sk->respawns == 1);
      CHECK(render_game(fb));
      banner = 0;
      for (int y = 0; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++) banner += fb[y][x] == RGB565(255, 60, 40);
      CHECK(banner == 0);
    }
  }
  game_debug_character(0);
  park_set_level(&k_level_lab);
}

/* Characters: the choice through the title screen and the save. */
static void test_characters(void) {
  /* Title -> CHARACTERS (second item), RIGHT twice, OK: chosen, saved;
   * then RIGHT and BACK: unchanged. */
  s_save_len = 0;
  title_init(0); /* the real one: at the title */
  game_set_camcorder(false);
  const buttons_t keys[] = {0, BTN_DOWN, BTN_OK};
  for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    game_update(keys[i]);
    game_update(0);
  }
  CHECK(game_state() == 5 && game_character() == 0);
  for (int i = 0; i < 2; i++) {
    game_update(BTN_RIGHT);
    game_update(0);
  }
  CHECK(game_character() == 2);
  game_update(BTN_OK);
  game_update(0);
  CHECK(game_state() == 0 && game_character() == 2);
  CHECK(((game_save()->options & SAVE_OPT_CHAR_MASK) >> SAVE_OPT_CHAR_SHIFT) == 2);
  CHECK(game_save()->options & SAVE_OPT_CAMCORDER);
  game_update(BTN_OK); /* CHARACTERS is still under the cursor */
  game_update(0);
  game_update(BTN_LEFT);
  game_update(0);
  CHECK(game_state() == 5 && game_character() == 1);
  game_update(BTN_BACK);
  game_update(0);
  CHECK(game_state() == 0 && game_character() == 2);
  /* LEFT from the first wraps to the last (Ryan). */
  game_debug_character(0);
  game_update(BTN_OK);
  game_update(0);
  game_update(BTN_LEFT);
  game_update(0);
  CHECK(game_character() == CHARACTER_COUNT - 1);
  CHECK(!strcmp(k_characters[CHARACTER_COUNT - 1].name, "RYAN"));
  game_update(BTN_BACK);
  game_update(0);
  /* The choice round-trips through the save record. */
  save_t sv, back;
  save_clear(&sv);
  sv.options = (sv.options & ~SAVE_OPT_CHAR_MASK) | 8u << SAVE_OPT_CHAR_SHIFT;
  sv.options |= SAVE_OPT_NO_QUIRKS;
  uint8_t buf[SAVE_BYTES];
  save_encode(&sv, buf);
  CHECK(save_decode(&back, buf, SAVE_BYTES) && back.options == sv.options);
  game_debug_character(0);
  s_save_len = 0;
  park_set_level(&k_level_lab);
}

/* ------------------------------------------------------------ ALI STRIKE */

/* ALI STRIKE's waits: 2 to 5 minutes, 3 on average, over seeds; and in
 * the game, a rider standing about in free skate (the lab, the clock on)
 * gets one about every 3 minutes, never sooner than 2 apart. */
static void test_strike_rate(void) {
  double sum = 0.0;
  float lo = 1e9f, hi = 0.0f;
  int n = 0, under3 = 0;
  for (uint32_t seed = 0; seed < 2000; seed++) {
    strike_init(seed);
    for (int k = 0; k < 5; k++) {
      const float w = k ? strike_draw_wait() : strike_state()->wait;
      sum += w;
      lo = w < lo ? w : lo;
      hi = w > hi ? w : hi;
      under3 += w < 180.0f;
      n++;
    }
  }
  const double mean = sum / n;
  CHECK(lo >= STRIKE_EVERY_MIN && hi <= STRIKE_EVERY_MAX);
  CHECK(mean > 176.0 && mean < 184.0);
  /* min of two uniforms: P(under a third of the range) = 5/9 */
  CHECK(fabs((double)under3 / n - 5.0 / 9.0) < 0.02);
  printf("waits %.0f..%.0f s, mean %.1f s; ", lo, hi, mean);

  /* The game: 30 minutes of standing about, four seeds. */
  int impacts = 0;
  float gap_lo = 1e9f, gap_hi = 0.0f;
  for (uint32_t seed = 0; seed < 4; seed++) {
    game_init(seed);
    game_set_ali_strike(true);
    uint32_t seen = strike_state()->strikes;
    float last = 0.0f;
    const int ticks = 30 * 60 * TICK_HZ;
    for (int t = 1; t <= ticks; t++) {
      game_update(0);
      if (strike_state()->strikes != seen) {
        seen = strike_state()->strikes;
        const float at = (float)t / TICK_HZ, gap = at - last;
        gap_lo = gap < gap_lo ? gap : gap_lo;
        gap_hi = gap > gap_hi ? gap : gap_hi;
        last = at;
        impacts++;
      }
    }
  }
  /* Impacts come a fall (1.5 s) and the odd retry after the wait. */
  CHECK(gap_lo >= STRIKE_EVERY_MIN && gap_hi <= STRIKE_EVERY_MAX + 3.0f);
  CHECK(impacts >= 32 && impacts <= 48); /* 40 expected */
  printf("%d strikes in 2 h of standing about, %.0f..%.0f s apart\n",
         impacts, gap_lo, gap_hi);
  /* Off: nothing in 10 minutes. */
  game_init(0);
  for (int t = 0; t < 10 * 60 * TICK_HZ; t++) game_update(0);
  CHECK(strike_state()->strikes == 0 && strike_state()->phase == STRIKE_NONE);
}

/* What excludes a strike now (strike.h): the game's own rule, checked
 * from outside. */
static bool strike_excluded(const skater_t *sk) {
  return game_chal()->active >= 0 || game_on_lift() || skater_bailing(sk) ||
         skater_asleep(sk) || sk->event_due || sk->aura_t > 0.0f ||
         !sk->grounded || sk->grind >= 0;
}

/* A strike never starts in a challenge, on a lift, in a bail or a quirk
 * event (asleep, one due, AURA), or with the rider off the ground: city
 * free skate with quirk riders (crashouts, naps, AURA) and random riding,
 * one called every 2 s with the clock on as well; and a challenge and a
 * lift ride with one due all the way. Each excluded state must have come
 * up with one due (the napper, STEFAN, rides more seeds: a nap with one
 * due is rare). */
static void test_strike_excluded(void) {
  int starts = 0, due_bail = 0, due_asleep = 0, due_aura = 0, due_air = 0;
  static const char *const riders[] = {"GEORGE", "STEFAN", "RYAN", "ETHAN"};
  for (int r = 0; r < 4; r++) {
    int ch = -1;
    for (int i = 0; i < CHARACTER_COUNT; i++)
      if (!strcmp(k_characters[i].name, riders[r])) ch = i;
    CHECK(ch >= 0);
    for (uint32_t seed = 0; seed < (r == 1 ? 10u : 4u); seed++) {
      game_init(seed);
      game_debug_character(ch);
      game_set_quirks(true);
      game_set_ali_strike(true);
      CHECK(game_start_level("city"));
      s_lcg = seed * 977u + (uint32_t)r;
      buttons_t held = 0;
      int phase = strike_state()->phase;
      for (int t = 0; t < 4 * 60 * TICK_HZ; t++) {
        if (t % TICK_HZ == 0) { /* new keys each second */
          const uint32_t k = lcg();
          held = (k & 3) ? BTN_OK : 0;
          if (k & 4) held |= (k & 8) ? BTN_LEFT : BTN_RIGHT;
          if ((k & 0x70) == 0x10) held |= BTN_DOWN;
          if ((k & 0x380) == 0x80) held |= BTN_NUM(2); /* pop next tick */
          if ((k & 0x3C00) == 0x400) held |= BTN_EXE;
        } else if (held & BTN_NUM(2)) {
          held = (held & ~BTN_NUM(2)) | BTN_NUM(8);
        } else if (t % TICK_HZ == 4) {
          held &= ~(BTN_NUM(8) | BTN_EXE);
        }
        if (t % (2 * TICK_HZ) == 0) game_ali_strike_now();
        const skater_t *sk = game_skater();
        const bool due = strike_state()->due;
        game_update(held);
        if (game_state() != 1) game_frame(BTN_BACK); /* a card: skate on */
        const int now = strike_state()->phase;
        if (phase == STRIKE_NONE && now == STRIKE_FALL) {
          starts++;
          CHECK(!strike_excluded(sk));
        }
        if (due && now == STRIKE_NONE) {
          due_bail += skater_bailing(sk);
          due_asleep += skater_asleep(sk);
          due_aura += sk->aura_t > 0.0f;
          due_air += !sk->grounded && !skater_bailing(sk);
        }
        phase = now;
      }
    }
  }
  CHECK(starts > 50 && due_bail > 0 && due_asleep > 0 && due_air > 0);
  printf("%d strikes started; due but held back: %d ticks bailing, %d "
         "asleep, %d AURA, %d in the air\n",
         starts, due_bail, due_asleep, due_aura, due_air);

  /* Quirk events held on the skater (AURA rarely comes up riding at
   * random): none falls while one lasts, one falls once it's over. */
  for (int ev = 0; ev < 2; ev++) {
    game_init(0);
    game_set_ali_strike(true);
    skater_t *sk = (skater_t *)game_skater(); /* (the game's, to set) */
    game_ali_strike_now();
    for (int t = 0; t < 2 * TICK_HZ; t++) {
      if (ev == 0) sk->aura_t = 1.0f;
      if (ev == 1) sk->event_due = true;
      game_update(0);
      CHECK(strike_state()->phase == STRIKE_NONE);
    }
    sk->aura_t = 0.0f;
    sk->event_due = false;
    for (int t = 0; t < TICK_HZ; t++) game_update(0);
    CHECK(strike_state()->phase == STRIKE_FALL);
  }

  /* A challenge: due all through, never falls, the clock stopped. */
  game_init(0);
  game_set_ali_strike(true);
  game_debug_challenge(0);
  game_ali_strike_now();
  float wait = strike_state()->wait;
  for (int t = 0; t < 10 * TICK_HZ; t++) {
    game_update(0);
    CHECK(strike_state()->phase == STRIKE_NONE);
  }
  CHECK(game_chal()->active == 0 && strike_state()->due &&
        strike_state()->wait == wait);
  /* A lift ride: the same. */
  const lvl_lift_t *l = &k_level_city.lifts[0];
  game_init(0);
  game_set_ali_strike(true);
  CHECK(game_start_level("city"));
  game_debug_place((l->x0 + l->x1) * 0.5f, 0.0f, (l->z0 + l->z1) * 0.5f, 0);
  game_frame(0);
  CHECK(game_on_lift());
  game_ali_strike_now();
  wait = strike_state()->wait;
  int ticks = 0;
  while (game_on_lift() && ticks < 1000) {
    game_update(0);
    CHECK(game_on_lift() || strike_state()->phase == STRIKE_NONE);
    ticks++;
  }
  CHECK(ticks > 60 && strike_state()->wait == wait);
  park_set_level(&k_level_lab);
}

/* The topmost surface over (x, z) seen from y_from down: its height and
 * whether it's flat ground or a flat top facing up (not a ramp, rail,
 * step), not a hole. */
static bool test_flat(float x, float z, float y_from, float *y) {
  const vec3_t p = v3(x, y_from, z);
  if (park_in_hole(p)) return false;
  park_hit_t h[PARK_MAX_HITS];
  const int n = park_surfaces(p, h, PARK_MAX_HITS);
  int top = -1;
  for (int i = 0; i < n; i++)
    if (top < 0 || h[i].point.y > h[top].point.y) top = i;
  if (top < 0 || h[top].normal.y < 0.99f) return false;
  const surf_kind_t k = park_surface_kind(h[top].id);
  *y = h[top].point.y;
  return k == SURFK_GROUND || k == SURFK_FLAT;
}

/* On screen, k of the half-size in from the edges (0: anywhere). */
static bool test_on_screen(vec3_t p, float k) {
  float sx, sy, iw;
  if (!r_project(p, &sx, &sy, &iw)) return false;
  const float mx = FB_W * 0.5f * k, my = FB_H * 0.5f * k;
  return sx >= mx && sx <= FB_W - mx && sy >= my && sy <= FB_H - my;
}

/* Landing spots, all over the city and the lab (random places, headings,
 * standing or riding off): flat (every point within the body's reach the
 * same flat surface, nothing above), on screen when the shadow starts and
 * at impact, nothing hiding it, 3-6 m from where the rider is at impact
 * (standing: from the rider), clear of the rider's way. */
static void test_strike_spots(void) {
  int placed = 0, spots = 0, moving = 0;
  static color_t fb[FB_H][FB_W];
  s_lcg = 4242;
  for (int i = 0; i < 160; i++) {
    const level_t *lv = i % 4 == 3 ? &k_level_lab : &k_level_city;
    game_init((uint32_t)i);
    CHECK(game_start_level(lv == &k_level_lab ? "lab" : "city"));
    /* A flat place near a random spawn. */
    const lvl_spawn_t *sp = &lv->spawns[lcg() % lv->n_spawns];
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool ok = false;
    for (int k = 0; k < 50 && !ok; k++) {
      x = sp->x + (lcg_unit() - 0.5f) * 30.0f;
      z = sp->z + (lcg_unit() - 0.5f) * 30.0f;
      ok = test_flat(x, z, sp->y + 2.0f, &y) && y < sp->y + 0.5f &&
           !park_solid(v3(x, y + 0.6f, z), 0.5f) && x > lv->x0 + 1.0f &&
           x < lv->x1 - 1.0f && z > lv->z0 + 1.0f && z < lv->z1 - 1.0f;
    }
    if (!ok) continue;
    placed++;
    const bool ride = i % 2 == 1;
    game_debug_place(x, y, z, lcg_unit() * 6.2831853f);
    for (int f = 0; f < (ride ? 20 : 3); f++) game_frame(ride ? BTN_OK : 0);
    game_ali_strike_now();
    int t = 0;
    while (strike_state()->phase == STRIKE_NONE && t < 3 * TICK_HZ) {
      game_update(ride ? BTN_OK : 0);
      t++;
    }
    if (getenv("STRIKE_TRACE"))
      printf("strike near %s: %s\n", sp->name, strike_state()->phase == STRIKE_FALL ? "spot" : "none");
    if (strike_state()->phase != STRIKE_FALL) continue;
    spots++;
    const skater_t *sk = game_skater();
    const strike_t *st = strike_state();
    const vec3_t c = st->spot;
    moving += skater_speed(sk) > 1.0f;
    /* Flat all round, at one height, nothing above (probing from high
     * up: an overhang would be the top). */
    bool flat = true;
    for (float dz = -1.0f; dz <= 1.0f; dz += 0.25f)
      for (float dx = -1.0f; dx <= 1.0f; dx += 0.25f) {
        if (dx * dx + dz * dz > 1.0f) continue;
        float yy;
        flat = flat && test_flat(c.x + dx, c.z + dz, c.y + 20.0f, &yy) &&
               fabsf(yy - c.y) < 0.02f;
      }
    CHECK(flat);
    /* Away from the rider: 3-6 m from where it'll be at impact, and not
     * on its way. */
    const float px = sk->pos.x + sk->vel.x * STRIKE_FALL_TIME,
                pz = sk->pos.z + sk->vel.z * STRIKE_FALL_TIME;
    const float d = sqrtf((c.x - px) * (c.x - px) + (c.z - pz) * (c.z - pz));
    CHECK(d >= STRIKE_DIST_MIN - 0.01f && d <= STRIKE_DIST_MAX + 0.01f);
    CHECK(fabsf(c.y - sk->pos.y) < 0.31f);
    /* On screen now, nothing in front of it (the screen's depth at the
     * point is the ground's, not nearer). */
    CHECK(render_game(fb));
    CHECK(test_on_screen(v3(c.x, c.y + 0.2f, c.z), 0.0f) &&
          test_on_screen(v3(c.x, c.y + 1.0f, c.z), 0.0f));
    /* ... and at impact, the rider clear of it. */
    while (strike_state()->phase == STRIKE_FALL) game_update(ride ? BTN_OK : 0);
    CHECK(render_game(fb));
    if (!test_on_screen(v3(c.x, c.y + 0.2f, c.z), 0.0f))
      printf("strike %d: spot %.1f %.1f %.1f rider %.1f %.1f %.1f\n", i, c.x,
             c.y, c.z, sk->pos.x, sk->pos.y, sk->pos.z);
    CHECK(test_on_screen(v3(c.x, c.y + 0.2f, c.z), 0.0f));
    const float rx = sk->pos.x - c.x, rz = sk->pos.z - c.z;
    CHECK(rx * rx + rz * rz > 1.5f * 1.5f);
  }
  /* (the share moves with the random sample: adding a spawn took it
   * from just over 60 % to 59.5 %, with no spot lost anywhere new) */
  CHECK(placed > 100 && spots > placed * 55 / 100 && moving > 10);
  printf("%d of %d places found a spot (%d riding)\n", spots, placed, moving);
  park_set_level(&k_level_lab);
}

/* The whole thing in the lab (tests/replays/ali_strike.txt): the shadow,
 * the fall, the impact (HUD, shake, the camcorder glitch), lying, up,
 * walking off and gone; an ollie over the outline is an ALI GAP (+500);
 * the outline lasts a minute, fading; one at a time; a new session
 * clears it. And there's no option: the real game always has it on. */
static void test_strike_sequence(void) {
  replay_t r;
  char err[256];
  CHECK(replay_load("tests/replays/ali_strike.txt", &r, err, sizeof err));
  game_init(r.seed);
  int seen[5] = {0};
  bool shook = false, glitched = false, gap = false;
  int prev = STRIKE_NONE;
  for (uint32_t f = 0; f < r.total_frames; f++) {
    if (replay_strike_at(&r, f)) game_ali_strike_now();
    const uint32_t before = game_tricks()->total;
    game_frame(replay_buttons_at(&r, f));
    const strike_t *st = strike_state();
    seen[st->phase]++;
    CHECK(st->phase == prev || st->phase == prev + 1 ||
          (prev == STRIKE_WALK && st->phase == STRIKE_NONE));
    if (prev == STRIKE_FALL && st->phase == STRIKE_DOWN) {
      CHECK(st->hud_t > 0.0f && st->outline_t >= 0.0f && st->strikes == 1);
      const vec3_t d = strike_shake(1234);
      shook = d.x != 0.0f || d.y != 0.0f;
      glitched = strike_glitch() > 0.5f;
    }
    if (st->gaps && !gap) {
      gap = true;
      CHECK(game_tricks()->total == before + STRIKE_GAP_POINTS + 50u);
      CHECK(st->gap_popup_t > 0.0f);
    }
    prev = st->phase;
  }
  replay_free(&r);
  for (int p = 0; p < 5; p++) CHECK(seen[p] > 0);
  CHECK(seen[STRIKE_FALL] == 45 || seen[STRIKE_FALL] == 46); /* 1.5 s */
  CHECK(shook && glitched && gap && strike_state()->gaps == 1);
  CHECK(strike_state()->phase == STRIKE_NONE); /* walked off */
  CHECK(strike_state()->hud_t <= 0.0f);
  /* The outline: there for a minute from impact, then gone. */
  int t = 0;
  while (strike_state()->outline_t >= 0.0f && t < 70 * TICK_HZ) {
    game_update(0);
    t++;
  }
  const float left = (float)t / TICK_HZ;
  CHECK(strike_state()->outline_t < 0.0f && left > 40.0f && left < 60.0f);
  /* One at a time: two in a row, the second's outline is the only one. */
  game_ali_strike_now();
  while (strike_state()->phase != STRIKE_DOWN && t < 80 * TICK_HZ) game_update(0), t++;
  const vec3_t a = strike_state()->outline_at;
  game_ali_strike_now();
  while (strike_state()->phase != STRIKE_NONE) game_update(0); /* walks off */
  while (strike_state()->phase != STRIKE_DOWN) game_update(0);
  CHECK(strike_state()->outline_t < 0.1f && strike_state()->strikes == 3);
  CHECK(a.x != strike_state()->outline_at.x || a.z != strike_state()->outline_at.z);
  /* RESTART: a new session, nothing left. */
  game_frame(0);
  game_frame(BTN_BACK);
  game_frame(0);
  game_frame(BTN_DOWN);
  game_frame(0);
  game_frame(BTN_OK); /* RESUME, RESTART */
  CHECK(game_state() == 1 && strike_state()->phase == STRIKE_NONE &&
        strike_state()->outline_t < 0.0f);

  /* No option: the real game strikes within 5 minutes, even with a
   * save from the day it had one, saved off (bit 3, now ignored). */
  save_t sv;
  save_clear(&sv);
  sv.options |= 1u << 3;
  uint8_t buf[SAVE_BYTES];
  save_encode(&sv, buf);
  CHECK(platform_save_write(buf, SAVE_BYTES));
  (game_init)(0);
  game_start_level("lab");
  for (int k = 0; k < 5 * 60 * TICK_HZ + 3 * TICK_HZ; k++) game_update(0);
  CHECK(strike_state()->strikes == 1);
  s_save_len = 0;
}

/* Replays' `strike` lines (and F8 while recording). */
static void test_replay_strike_lines(void) {
  replay_t r;
  char err[128];
  CHECK(replay_parse("start lab\n10 OK down\n12 strike\n20 OK up\n", &r, err,
                     sizeof err));
  CHECK(!replay_strike_at(&r, 11) && replay_strike_at(&r, 12) &&
        !replay_strike_at(&r, 13));
  CHECK(replay_buttons_at(&r, 12) == BTN_OK && replay_buttons_at(&r, 19) == BTN_OK &&
        replay_buttons_at(&r, 20) == 0);
  CHECK(r.total_frames == 21);
  replay_free(&r);
  CHECK(!replay_parse("12 strike\n10 OK down\n", &r, err, sizeof err));
}

int main(int argc, char **argv) {
  if (argc > 2 && !strcmp(argv[1], "--trace")) return trace_replay(argv[2]);
  s_list = argc > 1 && !strcmp(argv[1], "--list");
  s_only = argv + 1;
  s_n_only = s_list ? 0 : argc - 1;
  RUN(test_upscale);
  RUN(test_tubes);
  RUN(test_lab_loops);
  RUN(test_storm_drain);
  RUN(test_drain_challenges);
  RUN(test_valley);
  RUN(test_drop_ins);
  RUN(test_valley_features);
  RUN(test_valley_challenges);
  RUN(test_ground_over_drain);
  RUN(test_characters);
  RUN(test_character_data);
  RUN(test_quirks_option);
  RUN(test_quirk_landings);
  RUN(test_quirk_stats);
  RUN(test_quirk_transitions);
  RUN(test_quirk_events);
  RUN(test_quirk_event_details);
  RUN(test_quirk_ryan);
  RUN(test_quirk_screens);
  RUN(test_pvs_conservative);
  RUN(test_adaptive_reach);
  RUN(test_fog_thresholds);
  RUN(test_png_checksums);
  RUN(test_png_file);
  RUN(test_replay_parse);
  RUN(test_replay_key_name);
  RUN(test_replay_roundtrip);
  RUN(test_game_deterministic);
  RUN(test_trig);
  RUN(test_projection);
  RUN(test_fill_rule);
  RUN(test_depth_order);
  RUN(test_cull_and_near_clip);
  RUN(test_near_clip_ground);
  RUN(test_near_clip_wall);
  RUN(test_park_no_cracks);
  RUN(test_band_heights_identical);
  RUN(test_lod_dither);
  RUN(test_skyline_layers);
  RUN(test_gouraud);
  RUN(test_prelit_and_shading_lod);
  RUN(test_decals);
  RUN(test_cast_shadow);
  RUN(test_cast_shadow_on);
  RUN(test_glow_and_haze);
  RUN(test_puddle);
  RUN(test_shade_decal);
  RUN(test_sun_flare);
  RUN(test_textured_surfaces);
  RUN(test_tex_mips);
  RUN(test_level_decals);
  RUN(test_park_matches_meshes);
  RUN(test_skater_push_coast_brake);
  RUN(test_skater_carve_circle);
  RUN(test_skater_ramp_air);
  RUN(test_skater_walls);
  RUN(test_skater_fuzz);
  RUN(test_air_spin_keeps_velocity);
  RUN(test_slide_pivot_resists);
  RUN(test_replay_slide90);
  RUN(test_flick_recogniser);
  RUN(test_tricks_gestures);
  RUN(test_tricks_pop_height);
  RUN(test_tricks_catch_and_combo);
  RUN(test_replay_tricks);
  RUN(test_grabs);
  RUN(test_rig_poses);
  RUN(test_push_cycle);
  RUN(test_replay_grabs_and_pushes);
  RUN(test_qp_air_grabs);
  RUN(test_grind_lock);
  RUN(test_grind_ride);
  RUN(test_balance);
  RUN(test_manuals);
  RUN(test_bails);
  RUN(test_quick_reset);
  RUN(test_replay_grinds_bails);
  RUN(test_save);
  RUN(test_camcorder_filter);
  RUN(test_camcorder_option);
  RUN(test_calculator_save_store);
  RUN(test_newer_save_kept);
  RUN(test_title_and_pause);
  RUN(test_replay_challenge);
  RUN(test_markers);
  RUN(test_challenge_kinds);
  RUN(test_city_fuzz);
  RUN(test_city_bank);
  RUN(test_poles_block);
  RUN(test_park_challenges);
  RUN(test_mega_challenges);
  RUN(test_city_roads);
  RUN(test_road_drops);
  RUN(test_big_ramps_session);
  RUN(test_plaza_challenges);
  RUN(test_play_queue_headroom);
  RUN(test_all_challenges_proved);
  RUN(test_mega_rollback);
  RUN(test_sunken_bowls);
  RUN(test_city_no_cracks);
  RUN(test_bowl_airs);
  RUN(test_auto_pump);
  RUN(test_air_out);
  RUN(test_pump_carve);
  RUN(test_air_pump);
  RUN(test_pump_tricks);
  RUN(test_lip_ollie);
  RUN(test_spins_and_flips);
  RUN(test_replay_air_control);
  RUN(test_cam_flip_swing);
  RUN(test_lift_and_teleport);
  RUN(test_replay_strike_lines);
  RUN(test_strike_rate);
  RUN(test_strike_excluded);
  RUN(test_strike_spots);
  RUN(test_strike_sequence);
  if (s_list) return 0;
  printf("%d checks, %d failed\n", s_checks, s_failures);
  return s_failures ? 1 : 0;
}
