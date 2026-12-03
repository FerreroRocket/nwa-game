#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t png_crc32(const uint8_t *data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
  }
  return crc ^ 0xFFFFFFFFu;
}

uint32_t png_adler32(const uint8_t *data, size_t len) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < len; i++) {
    a = (a + data[i]) % 65521u;
    b = (b + a) % 65521u;
  }
  return (b << 16) | a;
}

static void put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static bool write_chunk(FILE *f, const char type[4], const uint8_t *data,
                        size_t len) {
  uint8_t hdr[8];
  put_be32(hdr, (uint32_t)len);
  memcpy(hdr + 4, type, 4);
  /* CRC covers type + data. */
  uint8_t *buf = malloc(len + 4);
  if (!buf) return false;
  memcpy(buf, type, 4);
  if (len) memcpy(buf + 4, data, len);
  uint8_t crc[4];
  put_be32(crc, png_crc32(buf, len + 4));
  free(buf);
  return fwrite(hdr, 1, 8, f) == 8 &&
         (len == 0 || fwrite(data, 1, len, f) == len) &&
         fwrite(crc, 1, 4, f) == 4;
}

bool png_write_rgb565(const char *path, const color_t *pixels, int w, int h,
                      int scale) {
  if (scale < 1) scale = 1;
  const size_t ow = (size_t)w * scale, oh = (size_t)h * scale;
  const size_t stride = 1 + ow * 3; /* filter byte + RGB */
  const size_t raw_len = stride * oh;

  uint8_t *raw = malloc(raw_len);
  if (!raw) return false;
  for (size_t y = 0; y < oh; y++) {
    uint8_t *row = raw + y * stride;
    *row++ = 0; /* filter: none */
    const color_t *src = pixels + (y / scale) * (size_t)w;
    for (size_t x = 0; x < ow; x++) {
      color_t c = src[x / scale];
      uint8_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
      *row++ = (uint8_t)((r << 3) | (r >> 2));
      *row++ = (uint8_t)((g << 2) | (g >> 4));
      *row++ = (uint8_t)((b << 3) | (b >> 2));
    }
  }

  /* zlib stream made of stored (uncompressed) deflate blocks. */
  const size_t nblocks = raw_len / 65535 + 1;
  const size_t z_len = 2 + raw_len + nblocks * 5 + 4;
  uint8_t *z = malloc(z_len);
  if (!z) {
    free(raw);
    return false;
  }
  uint8_t *p = z;
  *p++ = 0x78;
  *p++ = 0x01;
  size_t left = raw_len, off = 0;
  do {
    uint16_t n = (uint16_t)(left > 65535 ? 65535 : left);
    *p++ = (left == n) ? 1 : 0; /* BFINAL, BTYPE=00 */
    *p++ = (uint8_t)n;
    *p++ = (uint8_t)(n >> 8);
    *p++ = (uint8_t)~n;
    *p++ = (uint8_t)(~n >> 8);
    memcpy(p, raw + off, n);
    p += n;
    off += n;
    left -= n;
  } while (left);
  put_be32(p, png_adler32(raw, raw_len));
  p += 4;
  free(raw);

  uint8_t ihdr[13];
  put_be32(ihdr, (uint32_t)ow);
  put_be32(ihdr + 4, (uint32_t)oh);
  ihdr[8] = 8;  /* bit depth */
  ihdr[9] = 2;  /* colour type: RGB */
  ihdr[10] = 0; /* compression */
  ihdr[11] = 0; /* filter */
  ihdr[12] = 0; /* interlace */

  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  FILE *f = fopen(path, "wb");
  bool ok = f && fwrite(sig, 1, 8, f) == 8 &&
            write_chunk(f, "IHDR", ihdr, sizeof ihdr) &&
            write_chunk(f, "IDAT", z, (size_t)(p - z)) &&
            write_chunk(f, "IEND", NULL, 0);
  if (f && fclose(f) != 0) ok = false;
  free(z);
  return ok;
}
