/* Recorded input scripts for the desktop build. Desktop only.
 *
 * Text format, one event per line:
 *
 *   # comment (also allowed after an event)
 *   seed 12345          RNG seed passed to game_init (default 0)
 *   start lab           skip the title: free skate in that level
 *                       (game_start_level); without it, the game starts
 *                       at its title screen like on the calculator
 *   30 RIGHT down       RIGHT is held from frame 30 ...
 *   60 RIGHT up         ... until frame 60 (frames 30..59)
 *   61 OK down
 *   62 OK up
 *   90 strike           calls an ALI STRIKE at frame 90 (game_ali_strike_now,
 *                       before that frame's updates; desktop key F8)
 *   120 end             optional: replay length in frames
 *
 * Frame N is the (N+1)th rendered frame (frames count from 0); each frame
 * runs TICKS_PER_FRAME calls to game_update with the same buttons. An event
 * at frame N applies to that frame's updates, so its effect first shows in
 * screenshot N+1 (screenshot N is the image after N frames). Events must be in frame
 * order. Keys (case-insensitive): LEFT UP DOWN RIGHT OK BACK SHIFT ALPHA EXE,
 * and the number keys 0 to 9 (`12 2 down`).
 * Without "end", the replay lasts until the frame after the last event.
 */
#ifndef PLATFORM_REPLAY_H
#define PLATFORM_REPLAY_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../platform.h"

typedef struct {
  uint32_t frame;
  buttons_t button; /* exactly one bit; 0: a `strike` line */
  bool down;
} replay_event_t;

typedef struct {
  uint32_t seed;
  bool has_seed;
  char start[16]; /* level to start in ("" = the title screen) */
  replay_event_t *events;
  size_t n_events;
  uint32_t total_frames;
} replay_t;

/* Parse replay text. On failure returns false and writes a message to err. */
bool replay_parse(const char *text, replay_t *out, char *err, size_t err_len);
bool replay_load(const char *path, replay_t *out, char *err, size_t err_len);
void replay_free(replay_t *r);

/* Buttons held on a given frame. Past the last event, keys stay as they were
 * left. */
buttons_t replay_buttons_at(const replay_t *r, uint32_t frame);

/* True if the replay calls an ALI STRIKE at this frame. */
bool replay_strike_at(const replay_t *r, uint32_t frame);

/* Key name for a single button bit ("RIGHT"), or NULL. */
const char *replay_key_name(buttons_t button);

/* Streaming writer used by --record: push the held buttons once per frame. */
typedef struct {
  FILE *f;
  buttons_t held;
  uint32_t frame;
} replay_writer_t;

/* start: the level the game skipped to (written as a `start` line), or
 * NULL. */
bool replay_writer_open(replay_writer_t *w, const char *path, uint32_t seed,
                        const char *start);
void replay_writer_push(replay_writer_t *w, buttons_t held);
/* A `strike` line at the frame about to be pushed. */
void replay_writer_strike(replay_writer_t *w);
/* Writes "<frames> end" so the replay is as long as the recording. */
void replay_writer_close(replay_writer_t *w);

#endif
