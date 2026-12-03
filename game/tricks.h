/* Tricks: the trick table, the board's flip/spin animation and its catch,
 * grabs, grinds, manuals, combos and scoring.
 *
 * Each tick, before the skater steps, tricks_input() feeds the buttons to
 * the stick recogniser (flick.h). A gesture on the ground (or on a grind)
 * pops (higher for a quicker flick) and starts that trick; in the air, a
 * flip or spin trick can start again once the board is caught. The board
 * turns on its own (the rider doesn't) for the trick's duration, then is
 * caught. Until then the board is free, and landing is a bail (skater.c).
 * Holding 2 or 8 on the ground asks for a manual. After the skater steps,
 * tricks_after_step() follows what it did: a grind lock picks the grind
 * from the board's angle and the stick, landings and let-go manuals finish
 * the combo and score it, a bail loses it.
 *
 * A combo runs from its first trick until the skater rolls away normally:
 * airs, grinds and manuals in between all add to it. Its score is the sum
 * of its entries times their number. Tuning: tuning.h. */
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

typedef enum {
  KIND_FLICK,  /* a gesture: pop, flip, spin */
  KIND_GRAB,   /* 0 + dir, held in the air */
  KIND_GRIND,  /* locked onto a segment; dir held when locking on */
  KIND_MANUAL, /* dir held on the ground */
  KIND_SPIN,   /* body spin in the air (LEFT/RIGHT), by its 180s */
  KIND_BODYFLIP, /* grabbing, UP (frontflip) / DOWN (backflip) */
} trick_kind_t;

typedef struct {
  const char *name;
  uint8_t kind;       /* trick_kind_t */
  uint8_t from, to;   /* flicks: gesture in the rider's stance (flick.h) */
  bool pop_only;      /* only from the ground (ollie, nollie) */
  flip_axis_t flip_axis;
  float flips;        /* turns about flip_axis (sign: which way) */
  float spin;         /* turns about the board's up axis (+ = to the left) */
  float duration;     /* s from start to catch */
  uint16_t score;     /* grabs: once held GRAB_MIN_TIME; grinds, manuals:
                         on starting */
  uint16_t per_s;     /* grabs, grinds, manuals: more per s held */
  uint8_t dir;        /* grabs, grinds, manuals: stick direction (stance;
                         grinds: 0 = none of the others) */
  bool perp;          /* grinds: board across the segment (a slide) */
  uint8_t pose;       /* grabs, grinds, manuals: the rider's POSE_* */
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
  /* Grinds and slides: the board along / across the segment, plus the
   * stick held as it locks on. */
  TRICK_5050,
  TRICK_5_0,
  TRICK_NOSEGRIND,
  TRICK_BOARDSLIDE,
  TRICK_LIPSLIDE,
  /* Manuals. */
  TRICK_MANUAL,
  TRICK_NOSE_MANUAL,
  /* Body spins (frontside = turning toward the rider's chest first) and
   * body flips. */
  TRICK_FS_180,
  TRICK_BS_180,
  TRICK_FS_360,
  TRICK_BS_360,
  TRICK_FS_540,
  TRICK_BS_540,
  TRICK_FRONTFLIP,
  TRICK_BACKFLIP,
  TRICK_DOUBLE_FRONTFLIP,
  TRICK_DOUBLE_BACKFLIP,
  TRICK_TRIPLE_FRONTFLIP,
  TRICK_TRIPLE_BACKFLIP,
  TRICK_QUAD_FRONTFLIP, /* and more turns: + FLIP_EXTRA_SCORE each */
  TRICK_QUAD_BACKFLIP,
  TRICK_COUNT
};
extern const trick_def_t k_tricks[TRICK_COUNT];

#define COMBO_MAX 16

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
  /* Grind or manual in progress (-1: none): TRICK_*, s on, combo entry. */
  int ride_id;
  float ride_t;
  int ride_slot;
  /* This air: its body spin's combo entry (-1: none) and how many 180s
   * it counts; where its entries start in the combo (for the auto-pump's
   * air score); a pop trick started it. */
  int spin_slot, spin_n;
  /* ... its body flip's entry (-1: none), turns counted, the skater's
   * flip_seq it belongs to. */
  int flip_slot, flip_n;
  uint32_t flip_seq;
  int air_first;
  bool popped;
  float pump_key_t;   /* s since PUMP_KEY was last pressed (pumping) */
  bool pump_key_was;  /* ... held last tick */
  float manual_hold;  /* s the stick has been on a manual key, grounded */
  float manual_off;   /* s a manual's key has been let go */
  bool in_air;        /* airborne, not bailing */
  bool fakie;         /* took off (or was last on the ground) fakie */
  /* The combo: open from its first trick until it's finished (landed,
   * manual let go) or lost (bail). Its entries stay after that, for the
   * popup, until the next one starts. */
  bool combo_open;
  bool combo_fakie;   /* started fakie */
  int combo_n;
  uint8_t combo[COMBO_MAX];
  float combo_score[COMBO_MAX];
  uint32_t landings_seen, bails_seen, respawns_seen;
  /* Score and popup. */
  uint32_t total;
  uint32_t last_award;     /* points from the last finished combo */
  land_quality_t last_quality; /* LAND_BAD: lost to a bail */
  float popup_t;           /* s left showing the result */
  uint32_t airs_landed;    /* combos finished with points */
  uint32_t combos_lost;
} tricks_t;

void tricks_reset(tricks_t *tr, const skater_t *sk);
/* Before skater_step: reads the stick, grab and arrows; sets in->pop,
 * in->board_free, in->manual, in->flip, in->air_out, in->pump and
 * in->air_score. */
void tricks_input(tricks_t *tr, const skater_t *sk, buttons_t held,
                  skater_input_t *in);
/* After skater_step: follows airs, grinds, manuals, landings and bails;
 * scores. */
void tricks_after_step(tricks_t *tr, const skater_t *sk);

/* A flip trick's board pose relative to the board's offset (rig.h), for
 * drawing: turns of flip about the long axis and of spin about up, pitch
 * (rad, + nose up), lift (m), and how far the rider tucks up (m). */
typedef struct {
  float flip, spin, pitch, lift, tuck;
} board_pose_t;
board_pose_t tricks_board_pose(const tricks_t *tr);

/* Combo base score (sum of its entries) so far. */
float tricks_combo_base(const tricks_t *tr);

/* The grind for a lock-on: across the segment or along it, with the stick
 * (in the rider's stance) at dir. */
int tricks_grind_for(bool perp, int dir);

#endif
