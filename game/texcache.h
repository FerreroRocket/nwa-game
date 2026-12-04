/* Surface textures in RAM (game/textures.c is their art in flash): the
 * texels copied over, and each texture's palette pre-darkened to every
 * shade level the rasteriser draws with (R_TEX_SHADES). */
#ifndef GAME_TEXCACHE_H
#define GAME_TEXCACHE_H

#include <stdbool.h>

/* Builds the cache and hands it to the rasteriser
 * (r_set_surface_textures). Call once at start. */
void texcache_init(void);
/* Re-tints the palettes' shade levels for the day (the golden-hour sun)
 * or the night (moonlight when dark, lamp light when bright; tuning.h
 * NIGHT_*, LAMP_*). */
void texcache_set_night(bool night);

#endif
