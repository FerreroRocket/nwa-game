/* Milestone 4: a skater in the park, with a chase camera.
 *
 *   UP     push (hold to keep kicking)
 *   LEFT/RIGHT  carve (in the air: spin)
 *   DOWN   powerslide: alone, the board swings 90 degrees across the
 *          motion and brakes hard; with LEFT/RIGHT it pivots freely
 *          (e.g. a 180 into fakie)
 *   SHIFT  toggle the debug readout (ms per frame: render and display push;
 *          speed and grounded/airborne; triangles; band height; RAM)
 *   ALPHA  cycle the band height (8, 15 or 20 rows; the image is the same)
 *   BACK   quit
 *
 * game_update() is one physics tick (TICK_HZ); the backend calls it
 * TICKS_PER_FRAME times per rendered frame. Physics: skater.c on park.c's
 * colliders; camera: camera.c; tuning: tuning.h. */
#include "game.h"

#include <stddef.h>

#include "camera.h"
#include "game_debug.h"
#include "meshes.h"
#include "park.h"
#include "render/raster.h"
#include "render/text.h"
#include "skater.h"
#include "tuning.h"

#define SKY RGB565(150, 190, 230)
#define GROUND_BLOCKS 12     /* 12 x 12 blocks of 8 m: the ground is 96 m */
#define GROUND_BLOCK_M 8.0f

/* Where a new session starts: on the ground, facing the quarter pipe. */
#define START_X 0.0f
#define START_Z 10.0f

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
  bool debug;
  buttons_t prev;
  skater_t sk;
  chase_cam_t cam;
  int band_h;
  bool frame_open;     /* a tick ran since the last render */
  uint32_t perf_start; /* start of this frame's first game_update */
  uint32_t push_acc;   /* this frame's display push so far */
  uint32_t render_us[PERF_FRAMES]; /* updates + rasterise (excl. push) */
  uint32_t push_us[PERF_FRAMES];
  uint32_t perf_i;
} s;

void game_init(uint32_t seed) {
  (void)seed; /* nothing random yet */
  s.debug = false;
  s.prev = 0;
  skater_reset(&s.sk, START_X, START_Z, 0.0f);
  cam_reset(&s.cam, &s.sk);
  s.band_h = BAND_H_DEFAULT > R_BAND_H_MAX ? R_BAND_H_MAX : BAND_H_DEFAULT;
  for (int i = 0; i < PERF_FRAMES; i++) s.render_us[i] = s.push_us[i] = 0;
  s.perf_i = 0;
  s.frame_open = false;
  s.perf_start = platform_perf_micros();
}

bool game_update(buttons_t held) {
  if (!s.frame_open) {
    s.perf_start = platform_perf_micros();
    s.frame_open = true;
  }
  buttons_t pressed = held & ~s.prev;
  s.prev = held;
  if (held & BTN_BACK) return false;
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

  skater_input_t in;
  in.push = (held & BTN_UP) != 0;
  in.left = (held & BTN_LEFT) != 0;
  in.right = (held & BTN_RIGHT) != 0;
  in.brake = (held & BTN_DOWN) != 0;
  skater_step(&s.sk, in);
  cam_update(&s.cam, &s.sk);
  return true;
}

const skater_t *game_skater(void) { return &s.sk; }

static void draw_park(void) {
  const float half = GROUND_BLOCKS * GROUND_BLOCK_M * 0.5f;
  for (int i = 0; i < GROUND_BLOCKS; i++) {
    for (int j = 0; j < GROUND_BLOCKS; j++) {
      mat4_t m = m4_translate(v3(-half + (float)i * GROUND_BLOCK_M, 0.0f,
                                 -half + (float)j * GROUND_BLOCK_M));
      r_draw(&mesh_ground_block, &m);
    }
  }
  mat4_t qp = m4_translate(v3(0.0f, 0.0f, PARK_QP_Z));
  r_draw(&mesh_quarter_pipe, &qp);
  mat4_t ledge = m4_translate(v3(PARK_LEDGE_X, 0.0f, PARK_LEDGE_Z));
  r_draw(&mesh_ledge, &ledge);
  mat4_t rail = m4_translate(v3(PARK_RAIL_X, 0.0f, PARK_RAIL_Z));
  r_draw(&mesh_rail, &rail);
}

/* Board and rider in the board's frame (x right, y up, z toward the tail);
 * the rider also leans into carves. */
static void draw_skater(const skater_t *sk) {
  vec3_t up = sk->up, back = v3_scale(sk->fwd, -1.0f);
  vec3_t right = v3_cross(up, back);
  mat4_t board = m4_from_basis(right, up, back, sk->pos);
  r_draw(&mesh_board, &board);
  mat4_t lean = m4_rotate_z(sk->lean * LEAN_ANGLE);
  mat4_t rider = m4_mul(&board, &lean);
  r_draw(&mesh_rider, &rider);
}

static void render_scene(void) {
  r_camera_t cam;
  cam.eye = s.cam.eye;
  cam.target = s.cam.focus;
  cam.fovy_deg = CAM_FOVY_DEG;
  cam.near = CAM_NEAR;
  cam.fog_start = 10.0f;
  cam.fog_end = 32.0f;
  cam.light_dir = v3(0.4f, -1.0f, -0.25f); /* high sun, from front-left */
  cam.ambient = 0.4f;
  cam.sky = SKY;
  r_begin(&cam);
  draw_park();
  draw_skater(&s.sk);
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
 *   FRAME 8.3 MS        updates + render + display push (average)
 *   REN 5.2 PUSH 3.1    the same split: everything but the push / the push
 *   SPD 6.2 M/S AIR     skater speed, GND (grounded) or AIR, FAKIE if
 *                       rolling tail first
 *   173 TRI BAND 15     triangles drawn, band height in rows
 *   RAM 30/149 KB       static RAM / the app's RAM window (calculator only) */
static void draw_debug(const surface_t *sf) {
  enum { LINES = 5 };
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
  uint32_t tenths = (uint32_t)(skater_speed(&s.sk) * 10.0f + 0.5f);
  p = put_str(text[2], "SPD ");
  p = put_uint(p, tenths / 10);
  *p++ = '.';
  p = put_uint(p, tenths % 10);
  p = put_str(p, s.sk.grounded ? " M/S GND" : " M/S AIR");
  if (s.sk.fakie) p = put_str(p, " FAKIE");
  *p = '\0';
  p = put_uint(text[3], r_stats()->tris_drawn);
  p = put_str(p, " TRI BAND ");
  p = put_uint(p, (uint32_t)s.band_h);
  *p = '\0';
  uint32_t ram_static, ram_window;
  platform_ram_info(&ram_static, &ram_window);
  int lines = 4;
  if (ram_window) {
    p = put_str(text[4], "RAM ");
    p = put_uint(p, (ram_static + 1023) / 1024);
    *p++ = '/';
    p = put_uint(p, ram_window / 1024);
    p = put_str(p, " KB");
    *p = '\0';
    lines = 5;
  }

  int w = 0;
  for (int i = 0; i < lines; i++) {
    int wi = text_width(text[i]);
    if (wi > w) w = wi;
  }
  const int pitch = TEXT_GLYPH_H + 2;
  fill_rect(sf, 0, 0, w + 4, lines * pitch + 2, RGB565(16, 20, 28));
  static const color_t colors[LINES] = {
      RGB565(255, 255, 255), RGB565(200, 210, 230), RGB565(120, 220, 255),
      RGB565(255, 230, 120), RGB565(150, 230, 160)};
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
  render_scene();
  s.push_acc = 0;
  r_render(s.band_h, emit_band, NULL);
  /* This frame's updates + render + push, split into the push and the rest.
   * The readout, drawn during the push, shows the average of past frames. */
  uint32_t total = platform_perf_micros() - s.perf_start;
  s.push_us[s.perf_i] = s.push_acc;
  s.render_us[s.perf_i] = total - s.push_acc;
  s.perf_i = (s.perf_i + 1) % PERF_FRAMES;
  s.frame_open = false;
}
