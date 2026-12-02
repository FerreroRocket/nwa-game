/* Contract between game/ and the platform backends (platform/eadk, platform/sdl).
 *
 * game/ may include this header and nothing else from platform/. It must never
 * include eadk.h or SDL.h. The backend owns main() and the frame loop, and
 * drives the game through the functions in game/game.h. The game draws the
 * screen in horizontal bands and sends each to platform_present_rows().
 */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdbool.h>
#include <stdint.h>

/* Logical framebuffer. Backends scale it SCREEN_SCALE x to the 320x240 panel. */
#define FB_W 160
#define FB_H 120
#define SCREEN_SCALE 2
#define SCREEN_W (FB_W * SCREEN_SCALE)
#define SCREEN_H (FB_H * SCREEN_SCALE)

/* Timing. game_update() is one fixed physics tick of 1/TICK_HZ s; the screen
 * is drawn (game_render) at most RENDER_HZ times a second. Each rendered
 * frame the backend reads the buttons once, then calls game_update() with
 * them TICKS_PER_FRAME times (desktop and replays: always exactly that, so
 * a recorded input sequence replays identically). The calculator keeps
 * physics in real time if a frame runs late: it runs up to
 * MAX_TICKS_PER_FRAME ticks before the next render, and drops any backlog
 * beyond that. */
#define TICK_HZ 60
#define RENDER_HZ 30
#define TICKS_PER_FRAME (TICK_HZ / RENDER_HZ)
#define MAX_TICKS_PER_FRAME 4

/* RGB565, the calculator's native pixel format. */
typedef uint16_t color_t;
#define RGB565(r, g, b) \
  ((color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | (((b) & 0xFF) >> 3)))

/* Abstract buttons, named after the calculator keys they map to. Any number
 * can be held at once (the calculator scans its whole key matrix at once). */
typedef uint32_t buttons_t;
enum {
  BTN_LEFT = 1u << 0,
  BTN_UP = 1u << 1,
  BTN_DOWN = 1u << 2,
  BTN_RIGHT = 1u << 3,
  BTN_OK = 1u << 4,
  BTN_BACK = 1u << 5,
  BTN_SHIFT = 1u << 6,
  BTN_ALPHA = 1u << 7,
  BTN_EXE = 1u << 8,
  /* Number keys 0..9: BTN_NUM(d) is digit d. */
  BTN_0 = 1u << 9,
};
#define BTN_NUM(d) ((buttons_t)(BTN_0 << (d)))
#define BTN_NUM_MASK ((buttons_t)(0x3FFu << 9))
#define BTN_COUNT 19

/* Free-running microsecond counter, implemented by each backend. For
 * performance readouts ONLY: game state must never depend on it, or replays
 * stop being deterministic. Headless desktop runs (replays) always return 0,
 * so screenshots of a readout are reproducible. Resolution is 1 ms on the
 * calculator (EADK only has a millisecond clock). Wraps after ~71 minutes;
 * differences of two readings are still correct across the wrap. */
uint32_t platform_perf_micros(void);

/* Show screen rows y .. y + h - 1: FB_W * h pixels, row-major, at 1x (the
 * backend scales them SCREEN_SCALE x). game_render() calls this once per
 * band, top to bottom, and covers all FB_H rows every frame. `rows` is only
 * valid during the call. */
void platform_present_rows(int y, int h, const color_t *rows);

/* Scanlines in the SCREEN_SCALE x scale-up: from the next
 * platform_present_rows on, the last panel row of every screen row is
 * dimmed by `quarters` quarters of its brightness (0 = off, 1..3). Both
 * backends scale with the shared upscale_row(), so desktop screenshots
 * match the calculator. The game sets it every frame. */
void platform_set_scanlines(int quarters);

/* For the debug readout: the app's static RAM (.data + .bss) and the whole
 * RAM window the firmware gave it (static + heap), in bytes. On the
 * calculator the window is the real one: the .nwa is linked at install time
 * with the firmware's bounds. Both 0 where unknown (desktop). */
void platform_ram_info(uint32_t *static_bytes, uint32_t *window_bytes);

/* Persistent storage for the game's one small save record (completed
 * challenges, best scores). read copies up to `max` bytes of the stored
 * record into buf and returns how many (0: nothing stored); the game checks
 * the record itself (it carries a version and a checksum), so a short,
 * stale or corrupt one is harmless. write replaces the record; false if it
 * couldn't be stored.
 * Calculator: in Epsilon's file storage (records "skate.a.sav" and
 * "skate.b.sav") through the community NumWorks Extapp Storage library,
 * since EADK has no storage API; if the storage can't be found safely,
 * only for this session. Desktop: a file (--save), none in replays. */
#define PLATFORM_SAVE_MAX 512
uint32_t platform_save_read(void *buf, uint32_t max);
bool platform_save_write(const void *buf, uint32_t len);
/* Where saves go, for the title screen (uppercase, short). */
const char *platform_save_where(void);

#endif
