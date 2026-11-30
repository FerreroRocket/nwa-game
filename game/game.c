/* Milestone 3: two test scenes for the software rasterizer in game/render/.
 *
 *   OK     switch scene (spinning cube <-> skatepark)
 *   SHIFT  toggle the debug readout (ms per frame, triangles drawn)
 *   arrows (park) up/down walk forward/back, left/right turn
 *   BACK   quit
 */
#include "game.h"

#include <stddef.h>

#include "meshes.h"
#include "render/raster.h"
#include "render/text.h"

enum { SCENE_CUBE, SCENE_PARK, SCENE_COUNT };

#define SKY RGB565(150, 190, 230)

/* Park camera */
#define EYE_HEIGHT 1.4f
#define WALK_SPEED 0.12f     /* m per frame */
#define TURN_SPEED 0.0436f   /* rad per frame (2.5 degrees) */
#define PARK_LIMIT 14.0f     /* camera stays within +-PARK_LIMIT m */
#define GROUND_BLOCKS 12     /* 12 x 12 blocks of 8 m: the ground is 96 m */
#define GROUND_BLOCK_M 8.0f

#define PERF_FRAMES 16 /* readout averages this many frames */
#define BAND_H 20      /* rows rasterised and pushed at a time */

static struct {
  int scene;
  bool debug;
  buttons_t prev;
  float cube_ay, cube_ax;
  float cam_x, cam_z, cam_yaw;
  uint32_t perf_start;
  uint32_t perf_us[PERF_FRAMES];
  uint32_t perf_i;
} s;

void game_init(uint32_t seed) {
  (void)seed; /* nothing random yet */
  s.scene = SCENE_CUBE;
  s.debug = false;
  s.prev = 0;
  s.cube_ay = 0.0f;
  s.cube_ax = 0.0f;
  /* Start off to the right, looking across the park at the quarter pipe. */
  s.cam_x = 8.0f;
  s.cam_z = 6.0f;
  s.cam_yaw = DEG2RAD(35.0f);
  for (int i = 0; i < PERF_FRAMES; i++) s.perf_us[i] = 0;
  s.perf_i = 0;
  s.perf_start = platform_perf_micros();
}

static float wrap_angle(float a) {
  const float two_pi = 2.0f * M_PI_F;
  if (a >= two_pi) a -= two_pi;
  if (a < 0.0f) a += two_pi;
  return a;
}

static float clampf(float v, float lo, float hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

bool game_update(buttons_t held) {
  s.perf_start = platform_perf_micros();
  buttons_t pressed = held & ~s.prev;
  s.prev = held;
  if (held & BTN_BACK) return false;
  if (pressed & BTN_OK) s.scene = (s.scene + 1) % SCENE_COUNT;
  if (pressed & BTN_SHIFT) s.debug = !s.debug;

  /* The cube spins in both scenes' time, so switching back is seamless. */
  s.cube_ay = wrap_angle(s.cube_ay + 0.04f);
  s.cube_ax = wrap_angle(s.cube_ax + 0.027f);

  if (s.scene == SCENE_PARK) {
    if (held & BTN_LEFT) s.cam_yaw = wrap_angle(s.cam_yaw + TURN_SPEED);
    if (held & BTN_RIGHT) s.cam_yaw = wrap_angle(s.cam_yaw - TURN_SPEED);
    float step = 0.0f;
    if (held & BTN_UP) step += WALK_SPEED;
    if (held & BTN_DOWN) step -= WALK_SPEED;
    /* yaw 0 looks down -z; positive yaw turns left */
    s.cam_x = clampf(s.cam_x - m_sinf(s.cam_yaw) * step, -PARK_LIMIT,
                     PARK_LIMIT);
    s.cam_z = clampf(s.cam_z - m_cosf(s.cam_yaw) * step, -PARK_LIMIT,
                     PARK_LIMIT);
  }
  return true;
}

static r_camera_t base_camera(void) {
  r_camera_t c;
  c.fovy_deg = 60.0f;
  c.near = 0.3f;
  c.fog_start = 10.0f;
  c.fog_end = 32.0f;
  c.light_dir = v3(0.4f, -1.0f, -0.25f); /* high sun, from front-left */
  c.ambient = 0.4f;
  c.sky = SKY;
  return c;
}

static void render_cube(void) {
  r_camera_t cam = base_camera();
  cam.eye = v3(0.0f, 1.2f, 4.0f);
  cam.target = v3(0.0f, 0.0f, 0.0f);
  r_begin(&cam);
  mat4_t ry = m4_rotate_y(s.cube_ay), rx = m4_rotate_x(s.cube_ax);
  mat4_t model = m4_mul(&ry, &rx);
  r_draw(&mesh_cube, &model);
}

static void render_park(void) {
  r_camera_t cam = base_camera();
  vec3_t fwd = v3(-m_sinf(s.cam_yaw), 0.0f, -m_cosf(s.cam_yaw));
  cam.eye = v3(s.cam_x, EYE_HEIGHT, s.cam_z);
  /* Look slightly down (about 8.5 degrees). */
  cam.target = v3_add(cam.eye, v3(fwd.x, -0.15f, fwd.z));
  r_begin(&cam);

  const float half = GROUND_BLOCKS * GROUND_BLOCK_M * 0.5f;
  for (int i = 0; i < GROUND_BLOCKS; i++) {
    for (int j = 0; j < GROUND_BLOCKS; j++) {
      mat4_t m = m4_translate(v3(-half + (float)i * GROUND_BLOCK_M, 0.0f,
                                 -half + (float)j * GROUND_BLOCK_M));
      r_draw(&mesh_ground_block, &m);
    }
  }
  mat4_t qp = m4_translate(v3(0.0f, 0.0f, -6.0f));
  r_draw(&mesh_quarter_pipe, &qp);
  mat4_t ledge = m4_translate(v3(-4.5f, 0.0f, 1.0f));
  r_draw(&mesh_ledge, &ledge);
  mat4_t rail = m4_translate(v3(4.5f, 0.0f, 1.0f));
  r_draw(&mesh_rail, &rail);
}

/* Writes v as decimal into buf; returns the end. */
static char *put_uint(char *buf, uint32_t v) {
  char tmp[10];
  int n = 0;
  do {
    tmp[n++] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  while (n) *buf++ = tmp[--n];
  return buf;
}

static void draw_debug(const surface_t *sf, uint32_t tris) {
  uint32_t sum = 0;
  for (int i = 0; i < PERF_FRAMES; i++) sum += s.perf_us[i];
  uint32_t tenths = (sum / PERF_FRAMES + 50) / 100; /* 0.1 ms units */

  char line1[24], line2[24], *p;
  p = put_uint(line1, tenths / 10);
  *p++ = '.';
  p = put_uint(p, tenths % 10);
  *p++ = ' ';
  *p++ = 'M';
  *p++ = 'S';
  *p = '\0';
  p = put_uint(line2, tris);
  *p++ = ' ';
  *p++ = 'T';
  *p++ = 'R';
  *p++ = 'I';
  *p = '\0';

  int w1 = text_width(line1), w2 = text_width(line2);
  int w = (w1 > w2 ? w1 : w2) + 4;
  fill_rect(sf, 0, 0, w, 2 * (TEXT_GLYPH_H + 1) + 3, RGB565(16, 20, 28));
  text_draw(sf, 2, 2, line1, RGB565(255, 255, 255));
  text_draw(sf, 2, 2 + TEXT_GLYPH_H + 2, line2, RGB565(255, 230, 120));
}

/* Each finished band: overlay, then straight to the display. */
static void emit_band(const surface_t *band, void *ctx) {
  (void)ctx;
  if (s.debug) draw_debug(band, r_stats()->tris_drawn);
  platform_present_rows(band->y0, band->h, band->px);
}

void game_render(void) {
  if (s.scene == SCENE_CUBE) {
    render_cube();
  } else {
    render_park();
  }
  r_render(BAND_H, emit_band, NULL);
  /* Time for this frame's update, render and display push. The readout,
   * drawn during the push, shows the average of past frames. */
  s.perf_us[s.perf_i] = platform_perf_micros() - s.perf_start;
  s.perf_i = (s.perf_i + 1) % PERF_FRAMES;
}
