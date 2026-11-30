/* Desktop backend (SDL2). Mirrors the calculator: 160x120 framebuffer scaled
 * 2x to 320x240, fixed FRAME_MS step. Adds input replay/recording and PNG
 * frame dumps so rendering can be checked without a calculator. */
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
#include "../common/upscale.h"
#include "png.h"
#include "replay.h"

typedef struct {
  const char *replay_path;
  const char *record_path;
  const char *dump_dir;
  uint32_t dump_every;
  int png_scale;
  long max_frames; /* -1 = unlimited */
  bool headless;
  bool fast;
  bool has_seed;
  uint32_t seed;
  int window_scale;
} options_t;

static color_t s_fb[FB_H][FB_W];
static color_t s_screen[SCREEN_W * SCREEN_H];

static void usage(const char *argv0) {
  fprintf(stderr,
          "usage: %s [options]\n"
          "  --replay FILE      play inputs from FILE instead of the keyboard;\n"
          "                     exits when the replay ends\n"
          "  --record FILE      record keyboard input to FILE\n"
          "  --seed N           RNG seed (default: replay's seed, else time)\n"
          "  --frames N         stop after N frames\n"
          "  --dump DIR         save frames as DIR/frame_NNNNNN.png\n"
          "  --dump-every N     only save every Nth frame (default 1); the\n"
          "                     final frame is always saved\n"
          "  --png-scale N      PNG pixel scale (default 1 = 160x120)\n"
          "  --headless         no window; needs --replay or --frames\n"
          "  --fast             don't wait FRAME_MS between frames\n"
          "  --window-scale N   window = 320x240 * N (default 2)\n"
          "keys: arrows, Enter/Z = OK, Backspace/X = Back, LShift = Shift,\n"
          "      LCtrl = Alpha, Space = EXE, Esc = quit\n",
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
  o->dump_every = 1;
  o->png_scale = 1;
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
    } else if (!strcmp(a, "--dump")) {
      NEED_VALUE o->dump_dir = v;
    } else if (!strcmp(a, "--dump-every")) {
      NEED_UINT o->dump_every = n ? (uint32_t)n : 1;
    } else if (!strcmp(a, "--png-scale")) {
      NEED_UINT o->png_scale = n ? (int)n : 1;
    } else if (!strcmp(a, "--frames")) {
      NEED_UINT o->max_frames = (long)n;
    } else if (!strcmp(a, "--seed")) {
      NEED_UINT o->seed = (uint32_t)n;
      o->has_seed = true;
    } else if (!strcmp(a, "--window-scale")) {
      NEED_UINT o->window_scale = n ? (int)n : 1;
    } else if (!strcmp(a, "--headless")) {
      o->headless = true;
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
  return b;
}

static bool dump_frame(const options_t *o, uint32_t frame) {
  char path[1024];
  snprintf(path, sizeof path, "%s/frame_%06lu.png", o->dump_dir,
           (unsigned long)frame);
  if (!png_write_rgb565(path, &s_fb[0][0], FB_W, FB_H, o->png_scale)) {
    fprintf(stderr, "failed to write %s\n", path);
    return false;
  }
  return true;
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
  uint32_t seed = o.has_seed          ? o.seed
                  : replay.has_seed   ? replay.seed
                                      : (uint32_t)time(NULL);

  if (o.dump_dir) make_dir(o.dump_dir); /* ok if it already exists */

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
  if (o.record_path && !replay_writer_open(&rec, o.record_path, seed)) {
    fprintf(stderr, "cannot write %s\n", o.record_path);
    return 1;
  }

  game_init(seed);
  int status = 0;
  uint32_t frame = 0;
  Uint64 next = SDL_GetTicks64();
  bool running = true;
  while (running) {
    if (o.max_frames >= 0 && frame >= (uint32_t)o.max_frames) break;
    if (o.replay_path && frame >= replay.total_frames) break;

    buttons_t held = 0;
    if (!o.headless) {
      SDL_Event e;
      while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT ||
            (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) {
          running = false;
        }
      }
      if (!running) break;
      held = keyboard_buttons();
    }
    if (o.replay_path) held = replay_buttons_at(&replay, frame);
    replay_writer_push(&rec, held);

    bool keep = game_update(held);
    game_render(s_fb);
    frame++;

    bool last = !keep ||
                (o.max_frames >= 0 && frame >= (uint32_t)o.max_frames) ||
                (o.replay_path && frame >= replay.total_frames);
    if (o.dump_dir && (frame % o.dump_every == 0 || last)) {
      if (!dump_frame(&o, frame)) {
        status = 1;
        break;
      }
    }

    if (!o.headless) {
      upscale_frame((const color_t(*)[FB_W])s_fb, s_screen);
      SDL_UpdateTexture(texture, NULL, s_screen, SCREEN_W * sizeof(color_t));
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
    }
    if (!keep) break;

    if (!o.fast && !o.headless) {
      next += FRAME_MS;
      Uint64 now = SDL_GetTicks64();
      if (now < next) {
        SDL_Delay((Uint32)(next - now));
      } else {
        next = now;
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
