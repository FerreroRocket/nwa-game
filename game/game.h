/* Interface every backend calls. Implemented entirely in game/. */
#ifndef GAME_H
#define GAME_H

#include "../platform/platform.h"

/* Name shown on the calculator home screen and in the desktop window title
 * (the title screen draws it too: draw_title in game.c). */
#define GAME_TITLE "Skate"

/* Called once at startup. All randomness must derive from seed so that
 * replays are deterministic. */
void game_init(uint32_t seed);

/* Skip the title screen and start free skating in the named level ("lab":
 * the test park; "city": the game's world) at its first spawn. For replays
 * and tests. False if there is no such level. */
bool game_start_level(const char *name);

/* Turns the camcorder filter on or off for this run without saving it
 * (the saved option, on by default, applies at game_init). Desktop
 * replays turn it off, so their screenshots show the plain image unless
 * the replay turns it on through the pause menu. */
void game_set_camcorder(bool on);

/* Turns night (the NIGHT option: the second lighting set, street lamps)
 * on or off for this run without saving it (the saved option, off by
 * default, applies at game_init). */
void game_set_night(bool on);

/* Turns character quirks (rider_t, skater.h) on or off for this run
 * without saving it (the saved option, on by default, applies at
 * game_init). Desktop replays and recordings turn them off, so physics
 * replays ride the same whoever is chosen, unless the replay turns them on
 * through the pause menu or the character screen. */
void game_set_quirks(bool on);

/* ALI STRIKE (game/strike.h): turns its clock on or off for this run
 * (it's always on in the game; there is no option). Desktop replays and
 * recordings turn it off, so nothing falls out of the sky unless they
 * ask (game_ali_strike_now). */
void game_set_ali_strike(bool on);
/* Calls an ALI STRIKE in free skate: it falls as soon as it may (the
 * rider rolling, a spot found), its clock on or off. The desktop's F8
 * and replays' `<frame> strike` lines. */
void game_ali_strike_now(void);

/* Advance one physics tick (1/TICK_HZ s) with the buttons currently held.
 * Called TICKS_PER_FRAME times per rendered frame (see platform.h).
 * Return false to quit. Must not allocate memory. */
bool game_update(buttons_t held);

/* Draw the current state, sending the FB_W x FB_H screen to the display band
 * by band, scaled, through platform_present_scaled() (game/present.c). */
void game_render(void);

#endif
