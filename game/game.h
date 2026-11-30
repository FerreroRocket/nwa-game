/* Interface every backend calls. Implemented entirely in game/. */
#ifndef GAME_H
#define GAME_H

#include "../platform/platform.h"

/* Name shown on the calculator home screen and in the desktop window title.
 * Placeholder until the game is named. */
#define GAME_TITLE "Proto"

/* Called once at startup. All randomness must derive from seed so that
 * replays are deterministic. */
void game_init(uint32_t seed);

/* Advance one fixed step (FRAME_MS) with the buttons currently held.
 * Return false to quit. Must not allocate memory. */
bool game_update(buttons_t held);

/* Draw the current state into the FB_W x FB_H framebuffer. */
void game_render(color_t fb[FB_H][FB_W]);

#endif
