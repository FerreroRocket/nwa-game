/* Milestone 3: two test scenes for the software rasterizer in game/render/.
 *
 *   OK     switch scene (spinning cube <-> skatepark)
 *   SHIFT  toggle the debug readout (ms per frame: render and display push,
 *          triangles drawn, band height, RAM on the calculator)
 *   ALPHA  cycle the band height (8 or 15 rows; the image is the same)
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

/* The readout averages this many frames. The calculator's clock ticks in
 * whole ms, so each band's push reads 0 or 1 ms; since pushes don't line up
 * with the ticks, the average over many is still right. */
#define PERF_FRAMES 32

/* Rows rasterised and pushed at a time. ALPHA cycles the listed heights
 * that fit the band buffers (R_BAND_H_MAX, FB_W * 4 B per row). 15 was
 * chosen on a real N0120 (2026-11-30): as fast as 20, 3.2 KB less RAM;
 * 8 was slower and less steady. Build with BAND_H=20 to compare again. */
#ifndef BAND_H_DEFAULT
#define BAND_H_DEFAULT 15
#endif
static const int k_band_heights[] = {8, 15, 20};
#define N_BAND_HEIGHTS ((int)(sizeof k_band_heights / sizeof k_band_heights[0]))

static struct {
  int scene;
  bool debug;
  buttons_t prev;
  float cube_ay, cube_ax;
  float cam_x, cam_z, cam_yaw;
  int band_h;
  uint32_t perf_start; /* start of this frame's game_update */
  uint32_t push_acc;   /* this frame's display push so far */
  uint32_t render_us[PERF_FRAMES]; /* update + rasterise (excl. push) */
  uint32_t push_us[PERF_FRAMES];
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
  s.band_h = BAND_H_DEFAULT > R_BAND_H_MAX ? R_BAND_H_MAX : BAND_H_DEFAULT;
  for (int i = 0; i < PERF_FRAMES; i++) s.render_us[i] = s.push_us[i] = 0;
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
  if (pressed & BTN_ALPHA) {
    /* Next listed height that fits the band buffers, wrapping around. */
    int i = 0;
    while (i < N_BAND_HEIGHTS && k_band_heights[i] != s.band_h) i++;
    for (int tries = 0; tries < N_BAND_HEIGHTS; tries++) {
      i = (i + 1) % N_BAND_HEIGHTS;
      if (k_band_heights[i] <= R_BAND_H_MAX) {
        s.band_h = k_band_heights[i];
        break;
      }
    }
  }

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

static char *put_str(char *buf, const char *str) {
  while (*str) *buf++ = *str++;
  return buf;
}

/* Average of a PERF_FRAMES ring in us, written as ms with one decimal. */
static char *put_ms(char *buf, const uint32_t us[PERF_FRAMES]) {
  uint32_t sum = 0;
  for (int i = 0; i < PERF_FRAMES; i++) sum += us[i];
  uint32_t tenths = (sum / PERF_FRAMES + 50) / 100; /* 0.1 ms units */
  buf = put_uint(buf, tenths / 10);
  *buf++ = '.';
  return put_uint(buf, tenths % 10);
}

/* Debug readout, top left:
 *   FRAME 8.3 MS        update + render + display push (average)
 *   REN 5.2 PUSH 3.1    the same split: everything but the push / the push
 *   173 TRI BAND 20     triangles drawn, band height in rows
 *   RAM 30/123 KB       static RAM / the app's RAM window (calculator only) */
static void draw_debug(const surface_t *sf) {
  enum { LINES = 4 };
  char text[LINES][24], *p;
  uint32_t frame_us[PERF_FRAMES];
  for (int i = 0; i < PERF_FRAMES; i++)
    frame_us[i] = s.render_us[i] + s.push_us[i];
  p = put_str(text[0], "FRAME ");
  p = put_ms(p, frame_us);
  p = put_str(p, " MS");
  *p = '\0';
  p = put_str(text[1], "REN ");
  p = put_ms(p, s.render_us);
  p = put_str(p, " PUSH ");
  p = put_ms(p, s.push_us);
  *p = '\0';
  p = put_uint(text[2], r_stats()->tris_drawn);
  p = put_str(p, " TRI BAND ");
  p = put_uint(p, (uint32_t)s.band_h);
  *p = '\0';
  uint32_t ram_static, ram_window;
  platform_ram_info(&ram_static, &ram_window);
  int lines = 3;
  if (ram_window) {
    p = put_str(text[3], "RAM ");
    p = put_uint(p, (ram_static + 1023) / 1024);
    *p++ = '/';
    p = put_uint(p, ram_window / 1024);
    p = put_str(p, " KB");
    *p = '\0';
    lines = 4;
  }

  int w = 0;
  for (int i = 0; i < lines; i++) {
    int wi = text_width(text[i]);
    if (wi > w) w = wi;
  }
  const int pitch = TEXT_GLYPH_H + 2;
  fill_rect(sf, 0, 0, w + 4, lines * pitch + 2, RGB565(16, 20, 28));
  static const color_t colors[LINES] = {
      RGB565(255, 255, 255), RGB565(200, 210, 230), RGB565(255, 230, 120),
      RGB565(150, 230, 160)};
  for (int i = 0; i < lines; i++)
    text_draw(sf, 2, 2 + i * pitch, text[i], colors[i]);
}

/* Each finished band: overlay, then straight to the display. */
static void emit_band(const surface_t *band, void *ctx) {
  (void)ctx;
  if (s.debug) draw_debug(band);
  uint32_t t0 = platform_perf_micros();
  platform_present_rows(band->y0, band->h, band->px);
  s.push_acc += platform_perf_micros() - t0;
}

void game_render(void) {
  if (s.scene == SCENE_CUBE) {
    render_cube();
  } else {
    render_park();
  }
  s.push_acc = 0;
  r_render(s.band_h, emit_band, NULL);
  /* This frame's update + render + push, split into the push and the rest.
   * The readout, drawn during the push, shows the average of past frames. */
  uint32_t total = platform_perf_micros() - s.perf_start;
  s.push_us[s.perf_i] = s.push_acc;
  s.render_us[s.perf_i] = total - s.push_acc;
  s.perf_i = (s.perf_i + 1) % PERF_FRAMES;
}
