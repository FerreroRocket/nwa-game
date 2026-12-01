/* The save record: completed challenges and best scores, kept through
 * platform_save_read/write (platform.h).
 *
 * Stored as a fixed little-endian layout with a magic number, a version,
 * the payload size and a CRC-32 over everything before it. Anything that
 * doesn't check out (missing, short, wrong magic/version/size, bad CRC)
 * loads as a fresh save, so a corrupt record can never crash the game or
 * give it nonsense. */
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
} save_t;

/* Fresh: nothing done. */
void save_clear(save_t *sv);
/* Loads the stored record; false (and a fresh save) if there was none or
 * it was invalid. */
bool save_load(save_t *sv);
bool save_store(const save_t *sv);

/* Encoding, exposed for tests. buf needs SAVE_BYTES. */
#define SAVE_BYTES (4 + 2 + 2 + 4 * (1 + SAVE_CHALLENGES + 2) + 4)
void save_encode(const save_t *sv, uint8_t buf[SAVE_BYTES]);
bool save_decode(save_t *sv, const uint8_t *buf, uint32_t len);
uint32_t save_crc32(const uint8_t *p, uint32_t n);

#endif
