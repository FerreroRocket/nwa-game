/* Minimal PNG writer (8-bit RGB, uncompressed deflate). Desktop only. */
#ifndef PLATFORM_PNG_H
#define PLATFORM_PNG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../platform.h"

uint32_t png_crc32(const uint8_t *data, size_t len);
uint32_t png_adler32(const uint8_t *data, size_t len);

/* Write a w x h RGB565 image, each pixel repeated scale x scale. */
bool png_write_rgb565(const char *path, const color_t *pixels, int w, int h,
                      int scale);

#endif
