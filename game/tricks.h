/* Flick tricks: the trick table, the board's flip/spin animation and its
 * catch, grabs, combos within one air and scoring.
 *
 * Each tick, before the skater steps, tricks_input() feeds the buttons to
 * the stick recogniser (flick.h). A gesture on the ground pops (higher for
 * a quicker flick) and starts that trick; in the air, a flip or spin trick
 * can start again once the board is caught. The board turns on its own
 * (the rider doesn't) for the trick's duration, then is caught. Until then
 * the board is free, and landing is BAD (skater.c). After the skater steps,
 * tricks_after_step() closes the air when it lands and scores it.
 * Tuning: tuning.h. */
#ifndef GAME_TRICKS_H
#define GAME_TRICKS_H

#include <stdbool.h>
#include <stdint.h>

#include "../platform/platform.h"
#include "flick.h"
#include "rig.h"
#include "skater.h"

typedef enum {
  FLIP_NONE,
  FLIP_ROLL, /* about the board's long axis (kickflip, heelflip) */
} flip_axis_t;

typedef struct {
  const char *name;
  uint8_t from, to;   /* gesture in the rider's stance (flick.h); 0 = none */
  bool pop_only;      /* only from the ground (ollie, nollie) */
  flip_axis_t flip_axis;
  float flips;        /* turns about flip_axis (sign: which way) */
  float spin;         /* turns about the board's up axis (+ = to the left) */
  float duration;     /* s from start to catch */
  uint16_t score;     /* grabs: once held GRAB_MIN_TIME, then more per s */
  uint8_t grab;       /* grabs: stick direction with 0 held (stance) */
  uint8_t pose;       /* grabs: the rider's POSE_GRAB_* */
} trick_def_t;

enum {
  TRICK_OLLIE,
  TRICK_NOLLIE,
  TRICK_KICKFLIP,
  TRICK_HEELFLIP,
  TRICK_NOLLIE_KICKFLIP,
  TRICK_NOLLIE_HEELFLIP,
  TRICK_POP_SHOVE,
  TRICK_FS_SHOVE,
  /* Grabs: 0 + a direction, in the air. */
  TRICK_NOSE_GRAB,
  TRICK_TAIL_GRAB,
  TRICK_INDY,
  TRICK_MELON,
  TRICK_MUTE,
  TRICK_STALEFISH,
  TRICK_COUNT
};
extern const trick_def_t k_tricks[TRICK_COUNT];

#define COMBO_MAX 8

typedef struct {
  flick_t flick;
  /* The board trick in progress (-1: board under the feet). */
  int cur;
  float t;            /* s since it started */
  float pitch_sign;   /* popped it: +1 off the tail, -1 off the nose, else 0 */
  /* Grab (0 + a direction, held in the air). */
  bool grabbing;
  int grab_id;        /* TRICK_* of the grab */
  float grab_t;       /* s held */
  int grab_slot;      /* its combo entry once it counts, else -1 */
  /* This air. */
  bool in_air;
  bool fakie;         /* took off fakie */
  int combo_n;
  uint8_t combo[COMBO_MAX];
  float combo_score[COMBO_MAX];
  uint32_t landings_seen;
  /* Score and popup. */
  uint32_t total;
  uint32_t last_award;     /* points from the last landed air */
  land_quality_t last_quality;
  float popup_t;           /* s left showing the landing result */
  uint32_t airs_landed;
} tricks_t;

void tricks_reset(tricks_t *tr, const skater_t *sk);
/* Before skater_step: reads the stick and grab; sets in->pop and
 * in->board_free. */
void tricks_input(tricks_t *tr, const skater_t *sk, buttons_t held,
                  skater_input_t *in);
/* After skater_step: starts/ends the air, scores a landing. */
void tricks_after_step(tricks_t *tr, const skater_t *sk);

/* A flip trick's board pose relative to the board's offset (rig.h), for
 * drawing: turns of flip about the long axis and of spin about up, pitch
 * (rad, + nose up), lift (m), and how far the rider tucks up (m). */
typedef struct {
  float flip, spin, pitch, lift, tuck;
} board_pose_t;
board_pose_t tricks_board_pose(const tricks_t *tr);

/* Combo base score (sum of the tricks) so far this air. */
float tricks_combo_base(const tricks_t *tr);

#endif
