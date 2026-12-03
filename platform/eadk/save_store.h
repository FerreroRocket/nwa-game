/* The save record on a calculator's file storage (Epsilon's records, the
 * ones Python scripts live in), kept so that an interrupted or failed
 * save never loses the last good one.
 *
 * Two records, SAVE_STORE_A and SAVE_STORE_B, each a generation byte then
 * the game's record. Reading takes the newer one (generations compare
 * modulo 256). Saving replaces only the older (or missing) one, so the
 * newest good record is never touched while writing. Once a slot exists
 * it is overwritten in place, so saving never moves any record in
 * Epsilon's storage (Epsilon caches record pointers).
 *
 * Written against store_ops_t so the host tests run it on a fake storage;
 * on the calculator the ops are NumWorks Extapp Storage (extapp_storage/),
 * whose write appends a record without replacing one of the same name. */
#ifndef PLATFORM_EADK_SAVE_STORE_H
#define PLATFORM_EADK_SAVE_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SAVE_STORE_A "skate.a.sav"
#define SAVE_STORE_B "skate.b.sav"
#define SAVE_STORE_MAX 512 /* largest game record */

typedef struct {
  const char *(*read)(const char *name, size_t *len); /* NULL: none */
  bool (*write)(const char *name, const char *data, size_t len);
  bool (*erase)(const char *name); /* false: wasn't there */
  bool (*exists)(const char *name);
} store_ops_t;

/* Copies the newest stored record into buf; returns its length (0: none,
 * or longer than max). */
uint32_t save_store_read(const store_ops_t *ops, void *buf, uint32_t max);
/* Stores data (at most SAVE_STORE_MAX bytes) as the newest record. False
 * if it couldn't (storage full): the previous record is still there. */
bool save_store_write(const store_ops_t *ops, const void *data,
                      uint32_t len);

#endif
