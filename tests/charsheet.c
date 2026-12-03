/* Character sheet: every character (game/characters.c) from the front,
 * the side and behind, close up (a 160x120 frame each, as the game
 * renders) and at their in-game size (the chase camera's distance,
 * CAM_DIST back and CAM_HEIGHT up: a 1x crop and the same crop 2x).
 *
 * usage: build/test/charsheet OUT.png [OUT_2X.png]   (make charsheet)
 * Writes OUT.png at 1x and, if given, OUT_2X.png doubled for viewing. */
#include <stdio.h>
#include <string.h>

#include "../game/characters.h"
#include "../game/game_debug.h"
#include "../game/meshes.h"
#include "../game/render/raster.h"
#include "../game/render/text.h"
#include "../game/rig.h"
#include "../game/texcache.h"
#include "../game/tuning.h"
#include "../platform/sdl/png.h"

/* ------------------------------------------------- platform stubs ---- */

uint32_t platform_perf_micros(void) { return 0; }
void platform_present_scaled(int y, int h, const color_t *px) {
  (void)y, (void)h, (void)px;
}
void platform_ram_info(uint32_t *s, uint32_t *w) { *s = *w = 0; }
uint32_t platform_save_read(void *buf, uint32_t max) {
  (void)buf, (void)max;
  return 0;
}
const char *platform_save_where(void) { return "TESTS"; }
bool platform_save_write(const void *buf, uint32_t len) {
  (void)buf, (void)len;
  return true;
}

/* -------------------------------------------------------------------- */

#define SKY RGB565(150, 190, 230)
#define BG RGB565(40, 40, 44)
static color_t s_fb[FB_H][FB_W];
static const char *s_label;

static void emit(const surface_t *band, void *ctx) {
  (void)ctx;
  if (s_label) text_draw(band, 3, 3, s_label, RGB565(255, 230, 80));
  for (int r = 0; r < band->h; r++)
    memcpy(s_fb[band->y0 + r], band->px + r * FB_W, FB_W * sizeof(color_t));
}

/* One frame of character c seen from direction `view` (unit, from the
 * rider toward the eye), `dist` m away and `up` m up, looking at height
 * look; on a floor or on plain sky. */
static void render(int c, vec3_t view, float dist, float up, float look,
                   bool floor) {
  const character_t *ch = &k_characters[c];
  rig_t rig;
  rig_reset(&rig);
  static rig_out_t pose;
  rig_build(&rig, &ch->body, &pose);
  r_camera_t cam;
  cam.eye = v3(view.x * dist, up, view.z * dist);
  cam.target = v3(0.0f, look, 0.0f);
  cam.fovy_deg = CAM_FOVY_DEG;
  cam.near = CAM_NEAR;
  cam.fog_start = 40.0f;
  cam.fog_end = 60.0f;
  game_sun_camera(&cam);
  cam.sky = cam.sky_top = SKY; /* flat: the background is found by it */
  cam.tex_far = TEX_FAR;
  cam.tex_lod_bias = TEX_LOD_BIAS;
  cam.tex_dither = 0;
  r_begin(&cam);
  if (floor) {
    mat4_t m = m4_translate(v3(-4.0f, 0.0f, -4.0f));
    r_draw(&mesh_ground_block, &m);
  }
  r_draw(&mesh_board, &pose.board);
  for (int i = 0; i < RIG_PARTS; i++) r_draw(ch->part[i], &pose.part[i]);
  r_render(15, emit, NULL);
}

#define CROP 48
#define BIG 2
#define GAP 8
#define SHEET_W (3 * FB_W + GAP + 3 * CROP + GAP + 3 * CROP * BIG + GAP)
#define SHEET_H (CHARACTER_COUNT * (FB_H + 4))
static color_t s_sheet[SHEET_H][SHEET_W];

static void blit(int x0, int y0, int sx, int sy, int w, int h, int k) {
  for (int y = 0; y < h * k; y++)
    for (int x = 0; x < w * k; x++) {
      int fy = sy + y / k, fx = sx + x / k;
      color_t c = fy >= 0 && fy < FB_H && fx >= 0 && fx < FB_W ? s_fb[fy][fx]
                                                               : SKY;
      s_sheet[y0 + y][x0 + x] = c;
    }
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: charsheet OUT.png\n");
    return 2;
  }
  texcache_init();
  for (int y = 0; y < SHEET_H; y++)
    for (int x = 0; x < SHEET_W; x++) s_sheet[y][x] = BG;
  /* front (+x, the way the rider faces), side (the nose's side, as the
   * chase camera mostly sees it), back */
  const vec3_t views[3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f},
                           {-1.0f, 0.0f, 0.0f}};
  static const char *const names[3] = {"FRONT", "SIDE", "BACK"};
  for (int c = 0; c < CHARACTER_COUNT; c++) {
    const int y0 = c * (FB_H + 4) + 2;
    for (int v = 0; v < 3; v++) {
      char label[48];
      snprintf(label, sizeof label, "%s %s", k_characters[c].name, names[v]);
      s_label = label;
      render(c, views[v], 2.6f, 1.2f, 0.95f, true);
      s_label = NULL;
      blit(v * FB_W, y0, 0, 0, FB_W, FB_H, 1);
      /* In-game size: from the chase camera's distance and height. */
      render(c, views[v], CAM_DIST, CAM_HEIGHT, CAM_LOOK_HEIGHT, false);
      /* The rider's box on the sky, the crop centred on it. */
      int x_lo = FB_W, x_hi = -1, y_lo = FB_H, y_hi = -1;
      for (int y = 0; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++)
          if (s_fb[y][x] != SKY) {
            if (x < x_lo) x_lo = x;
            if (x > x_hi) x_hi = x;
            if (y < y_lo) y_lo = y;
            if (y > y_hi) y_hi = y;
          }
      if (v == 0)
        printf("%-7s in-game size: %d x %d px\n", k_characters[c].name,
               x_hi - x_lo + 1, y_hi - y_lo + 1);
      int cx = (x_lo + x_hi) / 2 - CROP / 2, cy = (y_lo + y_hi) / 2 - CROP / 2;
      blit(3 * FB_W + GAP + v * CROP, y0 + (FB_H - CROP) / 2, cx, cy, CROP,
           CROP, 1);
      blit(3 * FB_W + GAP + 3 * CROP + GAP + v * CROP * BIG,
           y0 + (FB_H - CROP * BIG) / 2, cx, cy, CROP, CROP, BIG);
    }
  }
  if (!png_write_rgb565(argv[1], &s_sheet[0][0], SHEET_W, SHEET_H, 1) ||
      (argc > 2 &&
       !png_write_rgb565(argv[2], &s_sheet[0][0], SHEET_W, SHEET_H, 2))) {
    fprintf(stderr, "charsheet: can't write the sheet\n");
    return 1;
  }
  printf("wrote %s (%dx%d)%s%s\n", argv[1], SHEET_W, SHEET_H,
         argc > 2 ? " and " : "", argc > 2 ? argv[2] : "");
  return 0;
}
