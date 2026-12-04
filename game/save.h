/* The save record: completed challenges and best scores, kept through
 * platform_save_read/write (platform.h).
 *
 * Stored as a fixed little-endian layout with a magic number, a version
 * (SAVE_VERSION), the payload size and a CRC-32 over everything before
 * it. Anything that doesn't check out loads as a fresh save, so a missing
 * or corrupt record can never crash the game or give it nonsense. A
 * record from a newer version of the game (a higher version, otherwise
 * intact) also loads fresh, and is never overwritten. */
#ifndef GAME_SAVE_H
#define GAME_SAVE_H

#include <stdbool.h>
#include <stdint.h>

#define SAVE_CHALLENGES 32

typedef struct {
  uint32_t done;                   /* bit i: challenge i completed */
  uint32_t best[SAVE_CHALLENGES];  /* per challenge: best result (points;
                                      0 = none) */
  uint32_t best_combo;             /* best combo landed, any mode */
  uint32_t best_session;           /* best free-skate score */
  uint32_t options;                /* SAVE_OPT_* bits (version 2 on) */
} save_t;

/* Options kept in the save. A fresh save (save_clear) has the defaults:
 * camcorder on. */
#define SAVE_OPT_CAMCORDER (1u << 0) /* the camcorder filter is on */
/* Quirks (character.h) are off: everyone rides with neutral stats. A
 * clear bit is ON, so saves from before the option have them on. */
#define SAVE_OPT_NO_QUIRKS (1u << 1)
/* Pumping never fades (PUMP FADE: OFF; tuning.h). Clear = fades,
 * the default. */
#define SAVE_OPT_NO_PUMP_FADE (1u << 2)
/* Bit 3 was ALI STRIKE: OFF for a day (2026-12-03); it's always on now
 * and the bit is ignored. Don't reuse it. */
/* Night (NIGHT: ON): the city at night, lit by its street lamps. Clear =
 * day, the default. */
#define SAVE_OPT_NIGHT (1u << 4)
/* Bits 8-15: the chosen character (characters.h; 0 = the first, and any
 * number past the last loads as 0). */
#define SAVE_OPT_CHAR_SHIFT 8
#define SAVE_OPT_CHAR_MASK (0xFFu << SAVE_OPT_CHAR_SHIFT)

/* Version 2 added `options`; a version 1 record still loads (with the
 * default options) and is replaced by a version 2 one on the next save. */
#define SAVE_VERSION 2

typedef enum {
  SAVE_OK,      /* loaded */
  SAVE_MISSING, /* nothing stored: fresh */
  SAVE_CORRUPT, /* damaged or not ours: fresh (overwritten on next save) */
  SAVE_NEWER,   /* from a newer version: fresh, and left as it is */
} save_status_t;

/* Fresh: nothing done, default options. */
void save_clear(save_t *sv);
/* Loads the stored record into sv (fresh unless SAVE_OK). */
save_status_t save_load(save_t *sv);
/* Stores sv; false if the platform couldn't. */
bool save_store(const save_t *sv);

/* Encoding, exposed for tests. buf needs SAVE_BYTES (a version 1
 * record is SAVE_BYTES_V1). */
#define SAVE_BYTES (4 + 2 + 2 + 4 * (1 + SAVE_CHALLENGES + 3) + 4)
#define SAVE_BYTES_V1 (SAVE_BYTES - 4)
void save_encode(const save_t *sv, uint8_t buf[SAVE_BYTES]);
bool save_decode(save_t *sv, const uint8_t *buf, uint32_t len);
/* What a stored buffer is (save_decode is SAVE_OK only). */
save_status_t save_check(const uint8_t *buf, uint32_t len);
uint32_t save_crc32(const uint8_t *p, uint32_t n);

#endif
