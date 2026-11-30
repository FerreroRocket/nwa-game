/* The number pad as a trick stick, and the gesture recogniser.
 *
 * Each physics tick the held buttons go in (flick_push); the stick is the
 * number key pressed most recently among those still held (so rolling the
 * thumb from 2 onto 8 reads 2 then 8 even while both are down), or neutral
 * (0) with none, or with 5. The last FLICK_HISTORY ticks are kept in a
 * ring. A gesture A->B matches on the tick the stick arrives at B if it was
 * at A no more than FLICK_WINDOW before, with only neutral in between.
 *
 * Directions are number-pad digits, laid out like the keys:
 *     7 8 9
 *     4 . 6        8 = nose, 2 = tail (in the rider's stance)
 *     1 2 3
 * Riding fakie the stick is turned 180 degrees (flick_mirror): the camera
 * follows the motion, so the tail is now at the top of the screen.
 * Tuning: tuning.h. */
#ifndef GAME_FLICK_H
#define GAME_FLICK_H

#include <stdbool.h>
#include <stdint.h>

#include "../platform/platform.h"
#include "tuning.h"

typedef struct {
  uint8_t hist[FLICK_HISTORY]; /* stick per tick; hist[head] is the newest */
  int head;
  uint32_t ticks;      /* ticks pushed so far (saturates the history) */
  buttons_t prev_held; /* number keys held last tick */
  uint8_t stick;       /* current stick digit, 0 = neutral */
} flick_t;

void flick_reset(flick_t *f);
/* One tick of held buttons (only the number keys matter). Returns the stick
 * digit, 0 for neutral. */
int flick_push(flick_t *f, buttons_t held);
/* Stick digit turned 180 degrees (1<->9, 2<->8, 3<->7, 4<->6). */
int flick_mirror(int digit);
/* Did the gesture from -> to just complete (this tick)? If so, *flick_s is
 * the time from the last tick at `from` to this one. */
bool flick_gesture(const flick_t *f, int from, int to, float *flick_s);
/* Pop speed (m/s) for a flick time: quicker flicks pop higher. */
float flick_pop_speed(float flick_s);

#endif
