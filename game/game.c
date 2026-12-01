/* A skater in the park, with a chase camera and flick tricks.
 *
 *   OK     push (hold to keep pushing)
 *   LEFT/RIGHT  carve (in the air: spin)
 *   DOWN   brake / powerslide: the board swings square across the motion
 *          (to the side last steered, or the side LEFT/RIGHT picks) and
 *          skids to a stop in a straight line; never past square
 *   1-9    trick stick (flick.h, tricks.c): 2->8 ollie, 8->2 nollie,
 *          2->7 kickflip, 2->9 heelflip, 2->1 pop shove-it,
 *          2->3 frontside shove-it, 8->1 nollie kickflip,
 *          8->3 nollie heelflip; mirrored when riding fakie
 *   0      grab: in the air, hold 0 and press a direction (8 nose,
 *          2 tail, 6 indy, 4 melon, 9 mute, 1 stalefish); lasts while 0
 *          is held
 *   UP     unused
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
#include "rig.h"
#include "render/text.h"
#include "skater.h"
#include "tricks.h"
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
  tricks_t tricks;
  rig_t rig;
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
  tricks_reset(&s.tricks, &s.sk);
  rig_reset(&s.rig);
  s.band_h = BAND_H_DEFAULT > R_BAND_H_MAX ? R_BAND_H_MAX : BAND_H_DEFAULT;
  for (int i = 0; i < PERF_FRAMES; i++) s.render_us[i] = s.push_us[i] = 0;
  s.perf_i = 0;
  s.frame_open = false;
  s.perf_start = platform_perf_micros();
}

/* The rider's pose: pushing, crouched on a pop key, riding; in the air a
 * grab's pose or a tuck. */
static void update_rig(void) {
  const skater_t *sk = &s.sk;
  const tricks_t *tr = &s.tricks;
  int target = POSE_RIDE, stick = tr->flick.stick;
  float blend = POSE_BLEND_TIME;
  if (sk->grounded) {
    if (sk->push_t >= 0.0f)
      target = RIG_PUSH;
    else if (stick == 2 || stick == 8)
      target = POSE_CROUCH;
  } else if (tr->grabbing) {
    target = k_tricks[tr->grab_id].pose;
    blend = POSE_GRAB_BLEND_TIME;
  } else {
    target = POSE_TUCK;
  }
  rig_update(&s.rig, target, sk->fakie, sk->push_t, blend);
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

  skater_input_t in = {0};
  in.push = (held & BTN_OK) != 0;
  in.left = (held & BTN_LEFT) != 0;
  in.right = (held & BTN_RIGHT) != 0;
  in.brake = (held & BTN_DOWN) != 0;
  tricks_input(&s.tricks, &s.sk, held, &in);
  skater_step(&s.sk, in);
  tricks_after_step(&s.tricks, &s.sk);
  update_rig();
  cam_update(&s.cam, &s.sk);
  return true;
}

const skater_t *game_skater(void) { return &s.sk; }
const tricks_t *game_tricks(void) { return &s.tricks; }
const rig_t *game_rig(void) { return &s.rig; }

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

/* The board and the rider's parts, in the board's riding frame (x right,
 * y up, z toward the tail). The rig (rig.c) poses the rider and offsets the
 * board (grabs); a flip trick turns the board on top of that
 * (tricks_board_pose); the body leans into carves and tucks up over a
 * flip. */
/* Visual only: in the air, the drawn board and rider turn from the
 * takeoff surface's normal toward upright, fully at the top of the air
 * (no vertical speed) and back by the landing. Off the quarter pipe's
 * vertical the physics keeps the board's up horizontal (so it lands back
 * in the transition); drawn that way, the rider would lie end-on to the
 * camera and no pose or grab could be seen. */
static void air_upright(const skater_t *sk, vec3_t *up, vec3_t *fwd) {
  if (sk->grounded || sk->takeoff_speed < 0.5f) return;
  float vy = sk->vel.y < 0.0f ? -sk->vel.y : sk->vel.y;
  float w = 1.0f - vy / sk->takeoff_speed;
  if (w <= 0.0f) return;
  if (w > 1.0f) w = 1.0f;
  vec3_t axis = v3_cross(*up, v3(0.0f, 1.0f, 0.0f));
  float sn = v3_length(axis);
  if (sn < 1e-4f) return;
  float a = m_atan2f(sn, up->y) * w;
  axis = v3_scale(axis, 1.0f / sn);
  *up = v3_rotate(*up, axis, a);
  *fwd = v3_rotate(*fwd, axis, a);
}

static void draw_skater(const skater_t *sk, const tricks_t *tr,
                        const rig_t *rig) {
  vec3_t up = sk->up, fwd = sk->fwd;
  air_upright(sk, &up, &fwd);
  vec3_t back = v3_scale(fwd, -1.0f);
  vec3_t right = v3_cross(up, back);
  mat4_t frame = m4_from_basis(right, up, back, sk->pos);
  static rig_out_t pose; /* ~850 B: kept off Epsilon's shared stack */
  rig_build(rig, &pose);
  board_pose_t p = tricks_board_pose(tr);
  mat4_t board = m4_mul(&frame, &pose.board);
  if (p.flip != 0.0f || p.spin != 0.0f || p.pitch != 0.0f ||
      p.lift != 0.0f) {
    /* T(pivot + lift) * pitch * spin * flip * T(-pivot) */
    mat4_t m = m4_translate(v3(0.0f, RIG_BOARD_PIVOT + p.lift, 0.0f));
    mat4_t r = m4_rotate_x(p.pitch);
    m = m4_mul(&m, &r);
    r = m4_rotate_y(2.0f * M_PI_F * p.spin);
    m = m4_mul(&m, &r);
    r = m4_rotate_z(2.0f * M_PI_F * p.flip);
    m = m4_mul(&m, &r);
    r = m4_translate(v3(0.0f, -RIG_BOARD_PIVOT, 0.0f));
    m = m4_mul(&m, &r);
    board = m4_mul(&board, &m);
  }
  r_draw(&mesh_board, &board);
  mat4_t body = m4_rotate_z(sk->lean * LEAN_ANGLE);
  body = m4_mul(&frame, &body);
  if (p.tuck != 0.0f) {
    mat4_t t = m4_translate(v3(0.0f, p.tuck, 0.0f));
    body = m4_mul(&body, &t);
  }
  for (int i = 0; i < RIG_PARTS; i++) {
    mat4_t m = m4_mul(&body, &pose.part[i]);
    r_draw(k_rig_meshes[i], &m);
  }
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
  draw_skater(&s.sk, &s.tricks, &s.rig);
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
 *   KEYS LK28 STK 8     keys held now: arrows L U D R, OK as K, number
 *                       keys as digits; the trick stick (0 = neutral). To
 *                       check the calculator reads several keys at once.
 *   173 TRI BAND 15     triangles drawn, band height in rows
 *   RAM 30/149 KB       static RAM / the app's RAM window (calculator only) */
static void draw_debug(const surface_t *sf) {
  enum { LINES = 6 };
  char text[LINES][32], *p;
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
  p = put_str(text[3], "KEYS ");
  static const struct {
    buttons_t b;
    char c;
  } k_keys[] = {{BTN_LEFT, 'L'}, {BTN_UP, 'U'}, {BTN_DOWN, 'D'},
                {BTN_RIGHT, 'R'}, {BTN_OK, 'K'}};
  for (unsigned i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
    if (s.prev & k_keys[i].b) *p++ = k_keys[i].c;
  for (int d = 0; d <= 9; d++)
    if (s.prev & BTN_NUM(d)) *p++ = (char)('0' + d);
  p = put_str(p, " STK ");
  p = put_uint(p, s.tricks.flick.stick);
  *p = '\0';
  p = put_uint(text[4], r_stats()->tris_drawn);
  p = put_str(p, " TRI BAND ");
  p = put_uint(p, (uint32_t)s.band_h);
  *p = '\0';
  uint32_t ram_static, ram_window;
  platform_ram_info(&ram_static, &ram_window);
  int lines = 5;
  if (ram_window) {
    p = put_str(text[5], "RAM ");
    p = put_uint(p, (ram_static + 1023) / 1024);
    *p++ = '/';
    p = put_uint(p, ram_window / 1024);
    p = put_str(p, " KB");
    *p = '\0';
    lines = 6;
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
      RGB565(230, 170, 255), RGB565(255, 230, 120), RGB565(150, 230, 160)};
  for (int i = 0; i < lines; i++)
    text_draw(sf, 2, 2 + i * pitch, text[i], colors[i]);
}

/* Text with a dark drop shadow, readable over the park. */
static void shadow_text(const surface_t *sf, int x, int y, const char *str,
                        color_t color) {
  text_draw(sf, x + 1, y + 1, str, RGB565(16, 20, 28));
  text_draw(sf, x, y, str, color);
}

static void centred_text(const surface_t *sf, int y, const char *str,
                         color_t color) {
  shadow_text(sf, (FB_W - text_width(str)) / 2, y, str, color);
}

/* Trick HUD: total score top right (once there is one), and below the
 * middle of the sky the tricks of the current (or just landed) air:
 *   KICKFLIP + GRAB          the tricks, in order (FAKIE if taken off fakie)
 *   400 X2                   in the air: their sum x their number
 *   INDY 0.8S                a grab being held, and for how long
 *   CLEAN +800               landed: quality and points (SKETCHY halves,
 *                            BAD scores nothing) */
#define HUD_POPUP_Y 30
static void draw_hud(const surface_t *sf) {
  const tricks_t *tr = &s.tricks;
  char buf[64], *p;
  if (tr->total) {
    p = put_str(buf, "SCORE ");
    p = put_uint(p, tr->total);
    *p = '\0';
    shadow_text(sf, FB_W - text_width(buf) - 3, 2, buf,
                RGB565(255, 255, 255));
  }
  bool airborne = tr->in_air && tr->combo_n;
  if (!airborne && tr->popup_t <= 0.0f) return;
  if (!tr->combo_n) return;

  /* The names, joined; if too wide, only the newest ones that fit. */
  const int max_w = FB_W - 8;
  int first = 0;
  for (;;) {
    p = buf;
    if (tr->fakie) p = put_str(p, "FAKIE ");
    if (first) p = put_str(p, "... ");
    for (int i = first; i < tr->combo_n; i++) {
      if (i > first) p = put_str(p, " + ");
      p = put_str(p, k_tricks[tr->combo[i]].name);
    }
    *p = '\0';
    if (text_width(buf) <= max_w || first == tr->combo_n - 1) break;
    first++;
  }
  centred_text(sf, HUD_POPUP_Y, buf, RGB565(255, 255, 255));

  if (airborne) {
    p = put_uint(buf, (uint32_t)(tricks_combo_base(tr) + 0.5f));
    p = put_str(p, " X");
    p = put_uint(p, (uint32_t)tr->combo_n);
    *p = '\0';
    centred_text(sf, HUD_POPUP_Y + 8, buf, RGB565(255, 230, 120));
    if (tr->grabbing && tr->grab_slot >= 0) {
      /* The grab being held, and for how long: INDY 0.8S */
      uint32_t tenths = (uint32_t)(tr->grab_t * 10.0f);
      p = put_str(buf, k_tricks[tr->grab_id].name);
      *p++ = ' ';
      p = put_uint(p, tenths / 10);
      *p++ = '.';
      p = put_uint(p, tenths % 10);
      p = put_str(p, "S");
      *p = '\0';
      centred_text(sf, HUD_POPUP_Y + 16, buf, RGB565(120, 220, 255));
    }
    return;
  }
  static const char *const k_quality[] = {"CLEAN +", "SKETCHY +",
                                          "BAD LANDING"};
  static const color_t k_quality_color[] = {
      RGB565(120, 240, 140), RGB565(255, 210, 90), RGB565(255, 110, 100)};
  p = put_str(buf, k_quality[tr->last_quality]);
  if (tr->last_quality != LAND_BAD) p = put_uint(p, tr->last_award);
  *p = '\0';
  centred_text(sf, HUD_POPUP_Y + 8, buf, k_quality_color[tr->last_quality]);
}

/* Each finished band: overlay, then straight to the display. */
static void emit_band(const surface_t *band, void *ctx) {
  (void)ctx;
  draw_hud(band);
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
