/* Desktop backend (SDL2). Mirrors the calculator: 160x120 framebuffer scaled
 * 2x to 320x240, RENDER_HZ frames of TICKS_PER_FRAME physics ticks. Adds input replay/recording and PNG
 * screenshots so rendering can be checked without a calculator. */
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir(p) mkdir(p, 0755)
#endif

#include "../../game/game.h"
#include "png.h"
#include "replay.h"

typedef struct {
  const char *replay_path;
  const char *record_path;
  const char *out_dir;
  bool hash; /* --hash: print each screenshot's CRC-32, don't write it */
  const char *start;     /* --start LEVEL */
  const char *save_path; /* --save FILE */
  uint32_t shot_every;
  long max_frames; /* -1 = unlimited */
  bool headless;
  bool window;
  bool fast;
  bool has_seed;
  uint32_t seed;
  int window_scale;
} options_t;

/* The desktop keeps a whole frame (assembled from the game's pushes) for
 * screenshots and the window: as pushed (2x, s_screen), and at 1x (s_fb:
 * the first panel row and column of each screen pixel, which the scale-up
 * copies unchanged; the second row may be a dimmed scanline). */
static color_t s_fb[FB_H][FB_W];
static color_t s_screen[SCREEN_W * SCREEN_H];

/* Desktop RAM isn't constrained; the readout leaves it out. */
void platform_ram_info(uint32_t *static_bytes, uint32_t *window_bytes) {
  *static_bytes = 0;
  *window_bytes = 0;
}

void platform_present_scaled(int y, int h, const color_t *px) {
  if (y < 0 || h < 0 || y + h > FB_H) return;
  memcpy(s_screen + (size_t)y * SCREEN_SCALE * SCREEN_W, px,
         (size_t)h * SCREEN_SCALE * SCREEN_W * sizeof(color_t));
  for (int r = 0; r < h; r++)
    for (int x = 0; x < FB_W; x++)
      s_fb[y + r][x] = px[(size_t)r * SCREEN_SCALE * SCREEN_W + x * SCREEN_SCALE];
}

/* Save record: a file, or (replays) only in memory. */
static const char *s_save_path;
static uint8_t s_save_mem[PLATFORM_SAVE_MAX];
static uint32_t s_save_mem_len;

uint32_t platform_save_read(void *buf, uint32_t max) {
  if (!s_save_path) {
    uint32_t n = s_save_mem_len < max ? s_save_mem_len : max;
    memcpy(buf, s_save_mem, n);
    return n;
  }
  FILE *f = fopen(s_save_path, "rb");
  if (!f) return 0;
  size_t n = fread(buf, 1, max, f);
  fclose(f);
  return (uint32_t)n;
}

bool platform_save_write(const void *buf, uint32_t len) {
  if (len > PLATFORM_SAVE_MAX) return false;
  if (!s_save_path) {
    memcpy(s_save_mem, buf, len);
    s_save_mem_len = len;
    return true;
  }
  /* Write a temporary file, then rename it over the old one, so a crash
   * mid-write never leaves a half-written save. */
  char tmp[1024];
  snprintf(tmp, sizeof tmp, "%s.tmp", s_save_path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return false;
  bool ok = fwrite(buf, 1, len, f) == len;
  ok = fclose(f) == 0 && ok;
  if (ok) {
    remove(s_save_path);
    ok = rename(tmp, s_save_path) == 0;
  }
  return ok;
}

const char *platform_save_where(void) {
  return s_save_path ? "SAVES TO A FILE" : "REPLAY: SAVES NOT KEPT";
}

/* Real clock only with a window; headless runs read 0 so replays (and
 * screenshots of the debug readout) are deterministic. */
static bool s_perf_clock;

uint32_t platform_perf_micros(void) {
  if (!s_perf_clock) return 0;
  static Uint64 freq;
  if (!freq) freq = SDL_GetPerformanceFrequency();
  Uint64 t = SDL_GetPerformanceCounter();
  return (uint32_t)((t / freq) * 1000000u + (t % freq) * 1000000u / freq);
}

static void usage(const char *argv0) {
  fprintf(stderr,
          "usage: %s [options]\n"
          "  --replay FILE      play inputs from FILE (format: platform/sdl/\n"
          "                     replay.h); runs headless unless --window;\n"
          "                     stops at the replay's end unless --frames\n"
          "  --record FILE      record keyboard input to FILE (needs a window)\n"
          "  --seed N           RNG seed (default: replay's seed, else 0 with\n"
          "                     --replay, else time)\n"
          "  --start LEVEL      skip the title: free skate in LEVEL (lab, city)\n"
          "  --save FILE        save file (default save.dat; replays: none)\n"
          "  --frames N         stop after N frames\n"
          "  --out DIR          save screenshots as DIR/frame_NNNNNN.png\n"
          "                     (160x120) and DIR/frame_NNNNNN_2x.png (320x240)\n"
          "  --shot-every N     screenshot every Nth frame (default 1); frame 0\n"
          "                     and the final frame are always saved\n"
          "  --hash             print each screenshot's name and the CRC-32 of\n"
          "                     its PNG file (as --out would write it) instead\n"
          "                     of writing it (with --out: both)\n"
          "  --headless         no window; needs --replay or --frames\n"
          "  --window           show a window even with --replay\n"
          "  --fast             don't wait 1/RENDER_HZ s between frames\n"
          "  --window-scale N   window = 320x240 * N (default 2)\n"
          "keys: arrows, Enter/Z = OK, Backspace/X = Back, LShift = Shift,\n"
          "      LCtrl = Alpha, Space = EXE, F8 = ALI STRIKE now, Esc = quit\n",
          argv0);
}

static bool parse_uint(const char *s, unsigned long *out) {
  char *end;
  errno = 0;
  unsigned long v = strtoul(s, &end, 10);
  if (errno || end == s || *end) return false;
  *out = v;
  return true;
}

static bool parse_args(int argc, char **argv, options_t *o) {
  memset(o, 0, sizeof *o);
  o->shot_every = 1;
  o->max_frames = -1;
  o->window_scale = 2;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    const char *v = (i + 1 < argc) ? argv[i + 1] : NULL;
    unsigned long n;
#define NEED_VALUE \
  if (!v) {        \
    fprintf(stderr, "%s needs a value\n", a); \
    return false;  \
  }                \
  i++;
#define NEED_UINT                                         \
  NEED_VALUE if (!parse_uint(v, &n)) {                    \
    fprintf(stderr, "%s: expected a number, got %s\n", a, v); \
    return false;                                         \
  }
    if (!strcmp(a, "--replay")) {
      NEED_VALUE o->replay_path = v;
    } else if (!strcmp(a, "--record")) {
      NEED_VALUE o->record_path = v;
    } else if (!strcmp(a, "--out")) {
      NEED_VALUE o->out_dir = v;
    } else if (!strcmp(a, "--start")) {
      NEED_VALUE o->start = v;
    } else if (!strcmp(a, "--save")) {
      NEED_VALUE o->save_path = v;
    } else if (!strcmp(a, "--shot-every")) {
      NEED_UINT o->shot_every = n ? (uint32_t)n : 1;
    } else if (!strcmp(a, "--frames")) {
      NEED_UINT o->max_frames = (long)n;
    } else if (!strcmp(a, "--seed")) {
      NEED_UINT o->seed = (uint32_t)n;
      o->has_seed = true;
    } else if (!strcmp(a, "--window-scale")) {
      NEED_UINT o->window_scale = n ? (int)n : 1;
    } else if (!strcmp(a, "--hash")) {
      o->hash = true;
    } else if (!strcmp(a, "--headless")) {
      o->headless = true;
    } else if (!strcmp(a, "--window")) {
      o->window = true;
    } else if (!strcmp(a, "--fast")) {
      o->fast = true;
    } else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
      return false;
    } else {
      fprintf(stderr, "unknown option %s\n", a);
      return false;
    }
#undef NEED_VALUE
#undef NEED_UINT
  }
  if (o->headless && o->window) {
    fprintf(stderr, "--headless and --window conflict\n");
    return false;
  }
  if (o->replay_path && o->record_path) {
    fprintf(stderr, "--record records the keyboard; it can't be used with "
                    "--replay\n");
    return false;
  }
  /* Replays are for checking output, so they need no window by default. */
  if (o->replay_path && !o->window) o->headless = true;
  if (o->headless && !o->replay_path && o->max_frames < 0) {
    fprintf(stderr, "--headless needs --replay or --frames\n");
    return false;
  }
  if (o->headless && o->record_path) {
    fprintf(stderr, "--record needs a window\n");
    return false;
  }
  return true;
}

static buttons_t keyboard_buttons(void) {
  const Uint8 *k = SDL_GetKeyboardState(NULL);
  buttons_t b = 0;
  if (k[SDL_SCANCODE_LEFT]) b |= BTN_LEFT;
  if (k[SDL_SCANCODE_UP]) b |= BTN_UP;
  if (k[SDL_SCANCODE_DOWN]) b |= BTN_DOWN;
  if (k[SDL_SCANCODE_RIGHT]) b |= BTN_RIGHT;
  if (k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_Z]) b |= BTN_OK;
  if (k[SDL_SCANCODE_BACKSPACE] || k[SDL_SCANCODE_X]) b |= BTN_BACK;
  if (k[SDL_SCANCODE_LSHIFT]) b |= BTN_SHIFT;
  if (k[SDL_SCANCODE_LCTRL]) b |= BTN_ALPHA;
  if (k[SDL_SCANCODE_SPACE]) b |= BTN_EXE;
  /* Number keys: the keypad, the top row, or (no keypad) a letter grid for
   * the right hand laid out like the calculator's:
   *   U I O = 7 8 9,  J K L = 4 5 6,  M , . = 1 2 3,  N = 0 */
  static const struct {
    SDL_Scancode kp, top, grid;
  } nums[10] = {
      {SDL_SCANCODE_KP_0, SDL_SCANCODE_0, SDL_SCANCODE_N},
      {SDL_SCANCODE_KP_1, SDL_SCANCODE_1, SDL_SCANCODE_M},
      {SDL_SCANCODE_KP_2, SDL_SCANCODE_2, SDL_SCANCODE_COMMA},
      {SDL_SCANCODE_KP_3, SDL_SCANCODE_3, SDL_SCANCODE_PERIOD},
      {SDL_SCANCODE_KP_4, SDL_SCANCODE_4, SDL_SCANCODE_J},
      {SDL_SCANCODE_KP_5, SDL_SCANCODE_5, SDL_SCANCODE_K},
      {SDL_SCANCODE_KP_6, SDL_SCANCODE_6, SDL_SCANCODE_L},
      {SDL_SCANCODE_KP_7, SDL_SCANCODE_7, SDL_SCANCODE_U},
      {SDL_SCANCODE_KP_8, SDL_SCANCODE_8, SDL_SCANCODE_I},
      {SDL_SCANCODE_KP_9, SDL_SCANCODE_9, SDL_SCANCODE_O},
  };
  for (int d = 0; d < 10; d++)
    if (k[nums[d].kp] || k[nums[d].top] || k[nums[d].grid]) b |= BTN_NUM(d);
  return b;
}

/* mkdir -p. Errors surface later as a failed PNG write. */
static void make_dirs(const char *path) {
  char buf[1024];
  snprintf(buf, sizeof buf, "%s", path);
  for (char *p = buf + 1; *p; p++) {
    if (*p == '/' || *p == '\\') {
      char c = *p;
      *p = '\0';
      make_dir(buf);
      *p = c;
    }
  }
  make_dir(buf);
}

/* One screenshot: written to DIR/NAME (--out) and/or its PNG file's
 * CRC-32 printed (--hash: the golden check compares it with the file's). */
static bool shot_file(const options_t *o, const char *name, const color_t *px,
                      int w, int h) {
  size_t len;
  uint8_t *file = png_encode_rgb565(px, w, h, 1, &len);
  if (!file) return false;
  bool ok = true;
  if (o->hash) printf("%s %08lx\n", name, (unsigned long)png_crc32(file, len));
  if (o->out_dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", o->out_dir, name);
    FILE *f = fopen(path, "wb");
    ok = f && fwrite(file, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = false;
    if (!ok) fprintf(stderr, "failed to write %s\n", path);
  }
  free(file);
  return ok;
}

/* Saves the frame at 1x, and at 2x as pushed (what the panel shows). */
static bool save_shot(const options_t *o, uint32_t frame) {
  char name[64];
  snprintf(name, sizeof name, "frame_%06lu.png", (unsigned long)frame);
  if (!shot_file(o, name, &s_fb[0][0], FB_W, FB_H)) return false;
  snprintf(name, sizeof name, "frame_%06lu_2x.png", (unsigned long)frame);
  return shot_file(o, name, s_screen, SCREEN_W, SCREEN_H);
}

int main(int argc, char **argv) {
  options_t o;
  if (!parse_args(argc, argv, &o)) {
    usage(argv[0]);
    return 2;
  }

  replay_t replay = {0};
  if (o.replay_path) {
    char err[256];
    if (!replay_load(o.replay_path, &replay, err, sizeof err)) {
      fprintf(stderr, "replay: %s\n", err);
      return 1;
    }
  }
  /* A replay without a seed must still run the same way every time. */
  uint32_t seed = o.has_seed          ? o.seed
                  : replay.has_seed   ? replay.seed
                  : o.replay_path     ? 0
                                      : (uint32_t)time(NULL);
  long limit = o.max_frames >= 0 ? o.max_frames
               : o.replay_path   ? (long)replay.total_frames
                                 : -1;

  if (o.out_dir) make_dirs(o.out_dir);

  SDL_Window *window = NULL;
  SDL_Renderer *renderer = NULL;
  SDL_Texture *texture = NULL;
  if (!o.headless) {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
      fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
      return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    window = SDL_CreateWindow(GAME_TITLE, SDL_WINDOWPOS_CENTERED,
                              SDL_WINDOWPOS_CENTERED,
                              SCREEN_W * o.window_scale,
                              SCREEN_H * o.window_scale, 0);
    renderer = window ? SDL_CreateRenderer(window, -1, 0) : NULL;
    texture = renderer ? SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565,
                                           SDL_TEXTUREACCESS_STREAMING,
                                           SCREEN_W, SCREEN_H)
                       : NULL;
    if (!texture) {
      fprintf(stderr, "SDL setup: %s\n", SDL_GetError());
      SDL_Quit();
      return 1;
    }
  }

  replay_writer_t rec = {0};
  if (o.record_path && !replay_writer_open(&rec, o.record_path, seed, o.start)) {
    fprintf(stderr, "cannot write %s\n", o.record_path);
    return 1;
  }

  s_perf_clock = !o.headless;
  /* Replays never touch a save file (they must run the same every time),
   * unless one is named. Interactive runs default to save.dat. */
  s_save_path = o.save_path          ? o.save_path
                : o.replay_path      ? NULL
                                     : "save.dat";
  game_init(seed);
  /* Replays run with the camcorder filter off (it defaults to on), so
   * their screenshots are the plain image; a replay can turn it on
   * through the pause menu. */
  if (o.replay_path) game_set_camcorder(false);
  /* Replays and recordings ride with character quirks off (they default
   * to on), so a script plays the same whoever is chosen and a recording
   * replays as it was played; either can turn them on through the pause
   * menu or the character screen. */
  if (o.replay_path || o.record_path) game_set_quirks(false);
  /* ... and with ALI STRIKE's clock off, so nothing falls on them by
   * chance; `strike` lines (F8 while recording) still call one. */
  if (o.replay_path || o.record_path) game_set_ali_strike(false);
  const char *level = o.start ? o.start : replay.start[0] ? replay.start : NULL;
  if (level && !game_start_level(level)) {
    fprintf(stderr, "no level named %s\n", level);
    return 1;
  }
  int status = 0;
  uint32_t frame = 0;
  /* Frame 0: the state before any input. */
  const bool shots = o.out_dir || o.hash;
  if (shots) {
    game_render();
    if (!save_shot(&o, 0)) status = 1;
  }
  Uint64 start = o.headless ? 0 : SDL_GetTicks64();
  bool running = status == 0;
  while (running) {
    if (limit >= 0 && frame >= (uint32_t)limit) break;

    buttons_t held = 0;
    bool strike = o.replay_path && replay_strike_at(&replay, frame);
    if (!o.headless) {
      SDL_Event e;
      while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT ||
            (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) {
          running = false;
        }
        /* F8: an ALI STRIKE now (debug; recorded as a `strike` line). */
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_F8 &&
            !e.key.repeat && !o.replay_path)
          strike = true;
      }
      if (!running) break;
      held = keyboard_buttons();
    }
    if (o.replay_path) held = replay_buttons_at(&replay, frame);
    if (strike) {
      replay_writer_strike(&rec);
      game_ali_strike_now();
    }
    replay_writer_push(&rec, held);

    /* Always TICKS_PER_FRAME ticks: replays must not depend on timing. */
    bool keep = true;
    for (int t = 0; t < TICKS_PER_FRAME && keep; t++) keep = game_update(held);
    game_render();
    frame++;

    bool last = !keep || (limit >= 0 && frame >= (uint32_t)limit);
    if (shots && (frame % o.shot_every == 0 || last)) {
      if (!save_shot(&o, frame)) {
        status = 1;
        break;
      }
    }

    if (!o.headless) {
      SDL_UpdateTexture(texture, NULL, s_screen, SCREEN_W * sizeof(color_t));
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
    }
    if (!keep) break;

    if (!o.fast && !o.headless) {
      /* Frame k is due k / RENDER_HZ s after start; if running slow,
       * restart the schedule rather than catch up. */
      static uint32_t paced;
      paced++;
      Uint64 next = start + (Uint64)paced * 1000u / RENDER_HZ;
      Uint64 now = SDL_GetTicks64();
      if (now < next) {
        SDL_Delay((Uint32)(next - now));
      } else {
        start = now;
        paced = 0;
      }
    }
  }

  replay_writer_close(&rec);
  replay_free(&replay);
  if (!o.headless) {
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
  }
  printf("ran %lu frames (seed %lu)\n", (unsigned long)frame,
         (unsigned long)seed);
  return status;
}
