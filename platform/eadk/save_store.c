#include "save_store.h"

#include <string.h>

/* One slot: its generation and the record after it; false if missing. */
static bool slot(const store_ops_t *ops, const char *name, uint8_t *gen,
                 const char **data, size_t *len) {
  size_t n = 0;
  const char *p = ops->read(name, &n);
  if (!p || n < 2) return false;
  *gen = (uint8_t)p[0];
  *data = p + 1;
  *len = n - 1;
  return true;
}

/* -1 if neither slot holds a record, else 0 (A) or 1 (B): the newer. */
static int newest(const store_ops_t *ops, uint8_t gen[2]) {
  const char *d;
  size_t n;
  bool a = slot(ops, SAVE_STORE_A, &gen[0], &d, &n);
  bool b = slot(ops, SAVE_STORE_B, &gen[1], &d, &n);
  if (a && b) return (int8_t)(uint8_t)(gen[1] - gen[0]) > 0 ? 1 : 0;
  return a ? 0 : b ? 1 : -1;
}

uint32_t save_store_read(const store_ops_t *ops, void *buf, uint32_t max) {
  uint8_t gen[2];
  int s = newest(ops, gen);
  if (s < 0) return 0;
  const char *d;
  size_t n;
  if (!slot(ops, s ? SAVE_STORE_B : SAVE_STORE_A, &gen[s], &d, &n) ||
      n > max)
    return 0;
  memcpy(buf, d, n);
  return (uint32_t)n;
}

bool save_store_write(const store_ops_t *ops, const void *data,
                      uint32_t len) {
  static char rec[1 + SAVE_STORE_MAX]; /* off Epsilon's shared stack */
  if (len > SAVE_STORE_MAX) return false;
  uint8_t gen[2] = {0, 0};
  int s = newest(ops, gen);
  /* Replace the other slot: the older one, or the missing one. */
  const char *target = s == 0 ? SAVE_STORE_B : SAVE_STORE_A;
  rec[0] = (char)(s < 0 ? 1 : gen[s] + 1);
  memcpy(rec + 1, data, len);
  /* The usual case: the slot is there and the same size. Overwrite its
   * bytes where they are, so no record in Epsilon's storage moves
   * (Epsilon caches a pointer to the last record it looked up; an erase
   * would move every record after ours behind its back). Reads find the
   * same (first) copy of a name that this writes. The generation goes
   * last: a write cut short leaves the slot the older one. */
  size_t n = 0;
  char *p = (char *)ops->read(target, &n); /* (in RAM: writable) */
  if (p && n == 1 + len) {
    memcpy(p + 1, rec + 1, len);
    p[0] = rec[0];
    return true;
  }
  /* The library can hold duplicates of a name: clear them all. */
  for (int i = 0; i < 8 && ops->exists(target); i++) ops->erase(target);
  return ops->write(target, rec, 1 + len);
}
