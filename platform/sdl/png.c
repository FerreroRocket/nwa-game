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

static uint8_t *put_chunk(uint8_t *out, const char type[4], const uint8_t *data,
                          size_t len) {
  put_be32(out, (uint32_t)len);
  memcpy(out + 4, type, 4);
  if (len) memcpy(out + 8, data, len);
  /* CRC covers type + data. */
  put_be32(out + 8 + len, png_crc32(out + 4, len + 4));
  return out + 12 + len;
}

uint8_t *png_encode_rgb565(const color_t *pixels, int w, int h, int scale,
                           size_t *out_len) {
  if (scale < 1) scale = 1;
  const size_t ow = (size_t)w * scale, oh = (size_t)h * scale;
  const size_t stride = 1 + ow * 3; /* filter byte + RGB */
  const size_t raw_len = stride * oh;

  uint8_t *raw = malloc(raw_len);
  if (!raw) return NULL;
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
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  /* the file: signature, IHDR (13), IDAT (the zlib stream), IEND */
  uint8_t *file = malloc(8 + (12 + 13) + (12 + z_len) + 12);
  uint8_t *z = malloc(z_len);
  if (!file || !z) {
    free(raw);
    free(file);
    free(z);
    return NULL;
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

  uint8_t *q = file;
  memcpy(q, sig, 8);
  q = put_chunk(q + 8, "IHDR", ihdr, sizeof ihdr);
  q = put_chunk(q, "IDAT", z, (size_t)(p - z));
  q = put_chunk(q, "IEND", NULL, 0);
  free(z);
  *out_len = (size_t)(q - file);
  return file;
}

bool png_write_rgb565(const char *path, const color_t *pixels, int w, int h,
                      int scale) {
  size_t len;
  uint8_t *file = png_encode_rgb565(pixels, w, h, scale, &len);
  if (!file) return false;
  FILE *f = fopen(path, "wb");
  bool ok = f && fwrite(file, 1, len, f) == len;
  if (f && fclose(f) != 0) ok = false;
  free(file);
  return ok;
}
