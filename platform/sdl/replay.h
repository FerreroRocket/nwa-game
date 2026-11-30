/* Recorded input sequences for the desktop build. Desktop only.
 *
 * Text format, one run per line:
 *
 *   # comment
 *   seed 12345
 *   30 -        30 frames with nothing held
 *   12 R        12 frames holding Right
 *   4 RO        4 frames holding Right + OK
 *
 * Button letters: L U D R (arrows) O (OK) B (Back) S (Shift) A (Alpha)
 * E (EXE). "-" means no buttons.
 */
#ifndef PLATFORM_REPLAY_H
#define PLATFORM_REPLAY_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../platform.h"

typedef struct {
  uint32_t count;
  buttons_t buttons;
} replay_run_t;

typedef struct {
  uint32_t seed;
  bool has_seed;
  replay_run_t *runs;
  size_t n_runs;
  uint32_t total_frames;
} replay_t;

/* Parse replay text. On failure returns false and writes a message to err. */
bool replay_parse(const char *text, replay_t *out, char *err, size_t err_len);
bool replay_load(const char *path, replay_t *out, char *err, size_t err_len);
void replay_free(replay_t *r);

/* Buttons held on a given frame; frames past the end return 0. */
buttons_t replay_buttons_at(const replay_t *r, uint32_t frame);

/* Format buttons as letters ("-" if none). buf needs BTN_COUNT + 1 bytes. */
void replay_format_buttons(buttons_t b, char *buf);

/* Streaming writer used by --record. */
typedef struct {
  FILE *f;
  buttons_t current;
  uint32_t count;
} replay_writer_t;

bool replay_writer_open(replay_writer_t *w, const char *path, uint32_t seed);
void replay_writer_push(replay_writer_t *w, buttons_t b);
void replay_writer_close(replay_writer_t *w);

#endif
