#include "save.h"

#include "../platform/platform.h"

#define SAVE_MAGIC 0x53384B53u /* "SK8S" */
#define PAYLOAD (4 * (1 + SAVE_CHALLENGES + 3))
#define PAYLOAD_V1 (4 * (1 + SAVE_CHALLENGES + 2))

void save_clear(save_t *sv) {
  sv->done = 0;
  for (int i = 0; i < SAVE_CHALLENGES; i++) sv->best[i] = 0;
  sv->best_combo = 0;
  sv->best_session = 0;
  sv->options = SAVE_OPT_CAMCORDER; /* the default */
}

/* CRC-32 (IEEE 802.3, reflected), bitwise: small and fast enough for a
 * 160-byte record. */
uint32_t save_crc32(const uint8_t *p, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  for (uint32_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

static uint8_t *put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
  return p + 4;
}

static uint32_t get32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

void save_encode(const save_t *sv, uint8_t buf[SAVE_BYTES]) {
  uint8_t *p = put32(buf, SAVE_MAGIC);
  *p++ = SAVE_VERSION & 0xFF;
  *p++ = SAVE_VERSION >> 8;
  *p++ = PAYLOAD & 0xFF;
  *p++ = PAYLOAD >> 8;
  p = put32(p, sv->done);
  for (int i = 0; i < SAVE_CHALLENGES; i++) p = put32(p, sv->best[i]);
  p = put32(p, sv->best_combo);
  p = put32(p, sv->best_session);
  p = put32(p, sv->options);
  put32(p, save_crc32(buf, (uint32_t)(p - buf)));
}

bool save_decode(save_t *sv, const uint8_t *buf, uint32_t len) {
  save_clear(sv);
  if (len < 12 || get32(buf) != SAVE_MAGIC) return false;
  /* Version 2, or version 1 (no options). */
  const uint32_t version = (uint32_t)(buf[4] | buf[5] << 8);
  const uint32_t payload = version == 1 ? PAYLOAD_V1 : PAYLOAD;
  if (version != 1 && version != SAVE_VERSION) return false;
  if (len != 8 + payload + 4) return false;
  if ((uint32_t)(buf[6] | buf[7] << 8) != payload) return false;
  if (get32(buf + len - 4) != save_crc32(buf, len - 4)) return false;
  const uint8_t *p = buf + 8;
  sv->done = get32(p);
  p += 4;
  for (int i = 0; i < SAVE_CHALLENGES; i++, p += 4) sv->best[i] = get32(p);
  sv->best_combo = get32(p);
  sv->best_session = get32(p + 4);
  if (version >= 2) sv->options = get32(p + 8);
  return true;
}

save_status_t save_check(const uint8_t *buf, uint32_t len) {
  if (len == 0) return SAVE_MISSING;
  if (len < 12 || get32(buf) != SAVE_MAGIC) return SAVE_CORRUPT;
  /* A newer version may be laid out differently: only its header, and
   * a CRC over all of it but the last 4 bytes, are trusted. */
  uint32_t version = (uint32_t)(buf[4] | buf[5] << 8);
  if (get32(buf + len - 4) != save_crc32(buf, len - 4)) return SAVE_CORRUPT;
  if (version > SAVE_VERSION) return SAVE_NEWER;
  save_t tmp;
  return save_decode(&tmp, buf, len) ? SAVE_OK : SAVE_CORRUPT;
}

save_status_t save_load(save_t *sv) {
  static uint8_t buf[PLATFORM_SAVE_MAX]; /* off Epsilon's shared stack */
  uint32_t n = platform_save_read(buf, sizeof buf);
  save_status_t st = save_check(buf, n);
  if (st == SAVE_OK) save_decode(sv, buf, n);
  else save_clear(sv);
  return st;
}

bool save_store(const save_t *sv) {
  static uint8_t buf[SAVE_BYTES];
  save_encode(sv, buf);
  return platform_save_write(buf, SAVE_BYTES);
}
