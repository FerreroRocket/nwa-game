/* Challenges (level.h, lvl_challenge_t) and gaps: what the skater has done,
 * checked each tick after the physics and tricks.
 *
 * An "air" runs from leaving a surface (ground or grind) to landing; it is
 * landed if the landing wasn't a bail. A gap is cleared by an air that took
 * off inside its `from` rectangle and landed inside `to`. The tricks of an
 * air are the combo entries added from its takeoff to its landing. */
#ifndef GAME_CHALLENGE_H
#define GAME_CHALLENGE_H

#include <stdbool.h>
#include <stdint.h>

#include "level.h"
#include "skater.h"
#include "tricks.h"

typedef enum { CHAL_NONE, CHAL_COMPLETE, CHAL_FAILED } chal_event_t;

typedef struct {
  const level_t *lv;
  int active;          /* challenge index, -1: free skate */
  float time_left;     /* s */
  uint32_t score_base; /* tricks total when it started */
  uint32_t result;     /* points achieved (score: so far; combo: best) */
  /* The air in progress. */
  bool in_air;
  vec3_t takeoff;
  int first_entry;     /* its first combo entry */
  int surface_entries; /* combo entries open while on a surface */
  uint32_t landings_seen, bails_seen, airs_seen;
  /* Grind-end-to-end tracking. */
  int grind_seg;       /* segment being ground, -1 */
  float g_min, g_max;  /* stretch of it covered (m along it) */
  bool grind_ok;       /* covered end to end; done once landed */
  /* Last gap cleared (any), for the HUD. */
  int last_gap;
  float gap_popup_t;
} chal_t;

void chal_reset(chal_t *c, const level_t *lv, const skater_t *sk,
                const tricks_t *tr);
/* Starts challenge i (the caller has put the skater at its spawn). */
void chal_start(chal_t *c, int i, const skater_t *sk, const tricks_t *tr);
void chal_stop(chal_t *c);
/* One tick, after skater_step and tricks_after_step. */
chal_event_t chal_step(chal_t *c, const skater_t *sk, const tricks_t *tr);

/* Whether trick id matches a challenge's trick field (CH_ANY_*). */
bool chal_trick_matches(uint8_t want, int id);

#endif
