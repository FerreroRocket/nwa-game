#include "flick.h"

void flick_reset(flick_t *f) {
  for (int i = 0; i < FLICK_HISTORY; i++) f->hist[i] = 0;
  f->head = 0;
  f->ticks = 0;
  f->prev_held = 0;
  f->stick = 0;
}

int flick_mirror(int digit) {
  return digit >= 1 && digit <= 9 ? 10 - digit : digit;
}

/* Stick for the held number keys: the newest key pressed this tick (lowest
 * digit if several at once), else the current one if still held, else any
 * still held (lowest digit). 5 and 0 are neutral. */
static uint8_t read_stick(flick_t *f, buttons_t held) {
  buttons_t keys = held & BTN_NUM_MASK & ~BTN_NUM(0) & ~BTN_NUM(5);
  buttons_t fresh = keys & ~f->prev_held;
  f->prev_held = keys;
  for (int d = 1; d <= 9; d++)
    if (fresh & BTN_NUM(d)) return (uint8_t)d;
  if (f->stick && (keys & BTN_NUM(f->stick))) return f->stick;
  for (int d = 1; d <= 9; d++)
    if (keys & BTN_NUM(d)) return (uint8_t)d;
  return 0;
}

int flick_push(flick_t *f, buttons_t held) {
  f->stick = read_stick(f, held);
  f->head = (f->head + 1) % FLICK_HISTORY;
  f->hist[f->head] = f->stick;
  if (f->ticks < FLICK_HISTORY) f->ticks++;
  return f->stick;
}

/* Stick `ago` ticks before the newest (0 = newest). */
static int at(const flick_t *f, int ago) {
  return f->hist[(f->head - ago + FLICK_HISTORY) % FLICK_HISTORY];
}

bool flick_gesture(const flick_t *f, int from, int to, float *flick_s) {
  if (f->ticks < 2 || at(f, 0) != to || at(f, 1) == to) return false;
  /* Back past neutral ticks to the last one with the stick held. */
  int max_ago = (int)(FLICK_WINDOW * (float)TICK_HZ + 0.5f);
  for (int ago = 1; ago <= max_ago && ago < (int)f->ticks; ago++) {
    int d = at(f, ago);
    if (d == 0) continue;
    if (d != from) return false;
    *flick_s = (float)ago * TICK_DT;
    return true;
  }
  return false;
}

float flick_pop_speed(float flick_s) {
  float t = (flick_s - FLICK_FAST) / (FLICK_WINDOW - FLICK_FAST);
  t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
  return POP_SPEED_MAX + (POP_SPEED_MIN - POP_SPEED_MAX) * t;
}
