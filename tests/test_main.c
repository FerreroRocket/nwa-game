/* Host unit tests. Run with `make test`. No framework: CHECK() and a count. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "../game/game.h"
#include "../game/meshes.h"
#include "../game/render/math3d.h"
#include "../game/render/raster.h"
#include "../platform/common/upscale.h"
#include "../platform/sdl/png.h"
#include "../platform/sdl/replay.h"

static int s_failures, s_checks;

/* The game reads a clock only for its debug readout; tests run without one. */
uint32_t platform_perf_micros(void) { return 0; }

void platform_ram_info(uint32_t *static_bytes, uint32_t *window_bytes) {
  *static_bytes = 0;
  *window_bytes = 0;
}

/* Bands the game presents land here, and must cover the screen each frame. */
static color_t s_presented[FB_H][FB_W];
static int s_presented_rows, s_present_next_y;

void platform_present_rows(int y, int h, const color_t *rows) {
  if (y != s_present_next_y || h < 1 || y + h > FB_H) {
    fprintf(stderr, "bad band: rows %d..%d, expected %d next\n", y,
            y + h - 1, s_present_next_y);
    s_present_next_y = -1000; /* fail the frame */
    return;
  }
  memcpy(s_presented[y], rows, (size_t)h * FB_W * sizeof(color_t));
  s_present_next_y = y + h;
  s_presented_rows += h;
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
  CHECK(replay_writer_open(&w, path, 7));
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
                              142.0f};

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
                              7.1f};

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

/* The park ground must have no cracks: below the horizon, no pixel may be
 * the sky colour (top-left pixel, debug readout off). */
static void test_park_no_cracks(void) {
  static color_t fb[FB_H][FB_W];
  game_init(0);
  game_update(BTN_OK); /* switch to the park */
  for (int f = 0; f < 120; f++) {
    buttons_t b = f < 40 ? BTN_UP : f < 70 ? BTN_LEFT : BTN_UP | BTN_RIGHT;
    game_update(b);
    CHECK(render_game(fb));
    color_t sky = fb[0][0];
    int bad = 0;
    for (int y = FB_H * 2 / 3; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) bad += fb[y][x] == sky;
    CHECK(bad == 0);
  }
}

/* Rendering in bands must give the same image whatever the band height,
 * including heights that don't divide FB_H. Park frames, through the whole
 * pipeline; the same scene is queued again for each height. Also checks the
 * triangle queue never overflows while walking the park. */
static void test_band_heights_identical(void) {
  static color_t ref[FB_H][FB_W], fb[FB_H][FB_W];
  game_init(0);
  game_update(BTN_OK); /* switch to the park */
  uint32_t max_queued = 0;
  for (int f = 0; f < 160; f++) {
    buttons_t b = f < 50 ? BTN_UP : f < 90 ? BTN_LEFT | BTN_UP : BTN_RIGHT;
    game_update(b);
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

/* Same seed + same inputs must give the same frames. */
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

int main(void) {
  test_upscale();
  test_png_checksums();
  test_png_file();
  test_replay_parse();
  test_replay_key_name();
  test_replay_roundtrip();
  test_game_deterministic();
  test_trig();
  test_projection();
  test_fill_rule();
  test_depth_order();
  test_cull_and_near_clip();
  test_near_clip_ground();
  test_near_clip_wall();
  test_park_no_cracks();
  test_band_heights_identical();
  printf("%d checks, %d failed\n", s_checks, s_failures);
  return s_failures ? 1 : 0;
}
