#include "tricks.h"

#include "tuning.h"

/* Gestures and directions are in the rider's stance: 2 = tail, 8 = nose.
 * The flips and shove-its start off the tail like an ollie; the nollie
 * flips start off the nose like a nollie and flick back to the same side
 * (kickflip left, heelflip right). Grabs (0 held): 8 nose, 2 tail, 6 toe
 * side (indy), 4 heel side (melon), 9 toe side by the nose (mute), 1 heel
 * side by the tail (stalefish). Grinds, by the stick held as the board
 * locks on: along the segment, none (or any other key) 50-50, 2 5-0 (on
 * the back truck), 8 nosegrind; across it, none boardslide, 2 lipslide.
 * Manuals: 2 manual, 8 nose manual. Flip sign: + = kickflip way. Spin
 * sign: + = backside (pop shove-it). */
#define FLICK(name, from, to, pop_only, axis, flips, spin, dur, score) \
  {name, KIND_FLICK, from, to, pop_only, axis, flips, spin, dur, score, 0, \
   0, false, 0}
#define HELD(name, kind, dir, perp, score, per_s, pose) \
  {name, kind, 0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, score, per_s, dir, \
   perp, pose}
#define BODY(name, kind, score) \
  {name, kind, 0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, score, 0, 0, false, 0}
const trick_def_t k_tricks[TRICK_COUNT] = {
    /*    name            from to pop_only axis    flips  spin  dur  score */
    FLICK("OLLIE",          2, 8, true,  FLIP_NONE, 0.0f,  0.0f, 0.30f, 50),
    FLICK("NOLLIE",         8, 2, true,  FLIP_NONE, 0.0f,  0.0f, 0.30f, 80),
    FLICK("KICKFLIP",       2, 7, false, FLIP_ROLL, 1.0f,  0.0f, 0.42f, 150),
    FLICK("HEELFLIP",       2, 9, false, FLIP_ROLL, -1.0f, 0.0f, 0.42f, 150),
    FLICK("NOLLIE KICKFLIP", 8, 1, false, FLIP_ROLL, 1.0f, 0.0f, 0.42f, 180),
    FLICK("NOLLIE HEELFLIP", 8, 3, false, FLIP_ROLL, -1.0f, 0.0f, 0.42f, 180),
    FLICK("POP SHOVE-IT",   2, 1, false, FLIP_NONE, 0.0f,  0.5f, 0.36f, 100),
    FLICK("FS SHOVE-IT",    2, 3, false, FLIP_NONE, 0.0f, -0.5f, 0.36f, 100),
    /*   name          kind        dir perp  score per_s pose */
    HELD("NOSE GRAB",  KIND_GRAB,  8, false, 60, GRAB_SCORE_PER_S,
         POSE_GRAB_NOSE),
    HELD("TAIL GRAB",  KIND_GRAB,  2, false, 60, GRAB_SCORE_PER_S,
         POSE_GRAB_TAIL),
    HELD("INDY",       KIND_GRAB,  6, false, 80, GRAB_SCORE_PER_S,
         POSE_GRAB_INDY),
    HELD("MELON",      KIND_GRAB,  4, false, 80, GRAB_SCORE_PER_S,
         POSE_GRAB_MELON),
    HELD("MUTE",       KIND_GRAB,  9, false, 90, GRAB_SCORE_PER_S,
         POSE_GRAB_MUTE),
    HELD("STALEFISH",  KIND_GRAB,  1, false, 100, GRAB_SCORE_PER_S,
         POSE_GRAB_STALEFISH),
    HELD("50-50",      KIND_GRIND, 0, false, 100, 150, POSE_GRIND_5050),
    HELD("5-0",        KIND_GRIND, 2, false, 120, 170, POSE_GRIND_5_0),
    HELD("NOSEGRIND",  KIND_GRIND, 8, false, 140, 180, POSE_GRIND_NOSE),
    HELD("BOARDSLIDE", KIND_GRIND, 0, true,  120, 160, POSE_BOARDSLIDE),
    HELD("LIPSLIDE",   KIND_GRIND, 2, true,  150, 180, POSE_LIPSLIDE),
    HELD("MANUAL",     KIND_MANUAL, 2, false, 40, 100, POSE_MANUAL),
    HELD("NOSE MANUAL", KIND_MANUAL, 8, false, 60, 120, POSE_NOSE_MANUAL),
    /*   name         kind            score */
    BODY("FS 180",    KIND_SPIN,      100),
    BODY("BS 180",    KIND_SPIN,      100),
    BODY("FS 360",    KIND_SPIN,      250),
    BODY("BS 360",    KIND_SPIN,      250),
    BODY("FS 540",    KIND_SPIN,      400),
    BODY("BS 540",    KIND_SPIN,      400),
    BODY("FRONTFLIP", KIND_BODYFLIP,  500),
    BODY("BACKFLIP",  KIND_BODYFLIP,  500),
    BODY("DOUBLE FRONTFLIP", KIND_BODYFLIP, 1200),
    BODY("DOUBLE BACKFLIP",  KIND_BODYFLIP, 1200),
    BODY("TRIPLE FRONTFLIP", KIND_BODYFLIP, 2000),
    BODY("TRIPLE BACKFLIP",  KIND_BODYFLIP, 2000),
    BODY("QUAD FRONTFLIP",   KIND_BODYFLIP, 3000),
    BODY("QUAD BACKFLIP",    KIND_BODYFLIP, 3000),
};

void tricks_reset(tricks_t *tr, const skater_t *sk) {
  tricks_t zero = {0};
  *tr = zero;
  flick_reset(&tr->flick);
  tr->cur = -1;
  tr->ride_id = -1;
  tr->grab_slot = -1;
  tr->ride_slot = -1;
  tr->spin_slot = -1;
  tr->flip_slot = -1;
  tr->flip_seq = sk->flip_seq;
  tr->landings_seen = sk->landings;
  tr->bails_seen = sk->bails;
  tr->respawns_seen = sk->respawns;
  tr->in_air = !sk->grounded && sk->grind < 0 && !skater_bailing(sk);
}

int tricks_grind_for(bool perp, int dir) {
  int fallback = -1;
  for (int id = 0; id < TRICK_COUNT; id++) {
    const trick_def_t *d = &k_tricks[id];
    if (d->kind != KIND_GRIND || d->perp != perp) continue;
    if (d->dir == dir) return id;
    if (d->dir == 0 && fallback < 0) fallback = id;
  }
  return fallback;
}

/* Adds a trick to the combo, starting a new combo if none is open.
 * Returns its entry, or -1 if the combo is full. */
static int combo_add(tricks_t *tr, int id, bool fakie) {
  if (!tr->combo_open) {
    tr->combo_open = true;
    tr->combo_fakie = fakie;
    tr->combo_n = 0;
    tr->popup_t = 0.0f;
  }
  if (tr->combo_n >= COMBO_MAX) return -1;
  tr->combo[tr->combo_n] = (uint8_t)id;
  tr->combo_score[tr->combo_n] = (float)k_tricks[id].score;
  return tr->combo_n++;
}

float tricks_combo_base(const tricks_t *tr) {
  float base = 0.0f;
  for (int i = 0; i < tr->combo_n; i++) base += tr->combo_score[i];
  return base;
}

/* Rolled away: the combo scores, by how the last landing went. */
static void finish_combo(tricks_t *tr, land_quality_t quality) {
  if (!tr->combo_open) return;
  static const float k_factor[] = {1.0f, LAND_SKETCHY_SCORE, 0.0f};
  float award = tricks_combo_base(tr) * (float)tr->combo_n * k_factor[quality];
  tr->combo_open = false;
  tr->last_award = (uint32_t)(award + 0.5f);
  tr->last_quality = quality;
  tr->total += tr->last_award;
  tr->popup_t = POPUP_TIME;
  tr->airs_landed++;
}

/* Board under the feet again; nothing held. */
static void settle(tricks_t *tr) {
  tr->cur = -1;
  tr->grabbing = false;
  tr->ride_id = -1;
  tr->manual_hold = 0.0f;
  tr->manual_off = 0.0f;
}

static void start_trick(tricks_t *tr, int id, float pitch_sign, bool fakie) {
  tr->cur = id;
  tr->t = 0.0f;
  tr->pitch_sign = pitch_sign;
  combo_add(tr, id, fakie);
}

/* The board is under the feet: no flip or spin turning it (an ollie's
 * pitch doesn't count: the feet never leave it). */
static bool board_caught(const tricks_t *tr) {
  return tr->cur < 0 || k_tricks[tr->cur].pop_only;
}

void tricks_input(tricks_t *tr, const skater_t *sk, buttons_t held,
                  skater_input_t *in) {
  flick_push(&tr->flick, held);
  if (skater_bailing(sk)) {
    settle(tr);
    return;
  }

  /* The board trick turns until its duration is up, then it's caught. */
  if (tr->cur >= 0) {
    tr->t += TICK_DT;
    if (tr->t >= k_tricks[tr->cur].duration) tr->cur = -1;
  }

  /* Gestures, mirrored when riding (or having taken off) fakie. Ignored
   * while 0 is held in the air: that's for grabs. On the ground or a grind
   * they pop. */
  bool on = skater_on_surface(sk), air = !on;
  bool fakie = on ? sk->fakie : tr->fakie;
  bool grab_key = (held & BTN_NUM(0)) != 0;
  /* PUMP_KEY pumps (always that key, whichever way the rider faces;
   * tuning.h "Pumping"). Pressed late in a lip air (an air pump), or
   * held as a pump and not pressed within FLICK_WINDOW, starts no flick. */
  bool pkey = (held & BTN_NUM(PUMP_KEY)) != 0;
  if (pkey && !tr->pump_key_was) tr->pump_key_t = 0.0f;
  else tr->pump_key_t += TICK_DT;
  tr->pump_key_was = pkey;
  bool pkey_pumped = sk->pump_late ||
                     (sk->pump_run && tr->pump_key_t > FLICK_WINDOW + 1e-4f);
  for (int id = 0; id < TRICK_COUNT && !(grab_key && air); id++) {
    const trick_def_t *d = &k_tricks[id];
    if (d->kind != KIND_FLICK) continue;
    int from = fakie ? flick_mirror(d->from) : d->from;
    int to = fakie ? flick_mirror(d->to) : d->to;
    if (from == PUMP_KEY && pkey_pumped) continue;
    float flick_s;
    if (!flick_gesture(&tr->flick, from, to, &flick_s)) continue;
    if (on) {
      in->pop = flick_pop_speed(flick_s);
      tr->fakie = fakie;
      tr->grabbing = false;
      start_trick(tr, id, d->from == 2 ? 1.0f : -1.0f, fakie);
      /* this air's tricks start with the pop's */
      tr->air_first = tr->combo_n - 1;
      tr->popped = true;
    } else if (!d->pop_only && board_caught(tr) && !tr->grabbing) {
      start_trick(tr, id, 0.0f, fakie);
    }
    break; /* the stick arrived at one key: one gesture at most */
  }

  /* Grabs: 0 plus a direction, in the air, with the board under the feet;
   * held as long as 0 is. */
  if (tr->grabbing && (!grab_key || on)) tr->grabbing = false;
  if (!tr->grabbing && grab_key && air && board_caught(tr) &&
      tr->flick.stick) {
    int dir = fakie ? flick_mirror(tr->flick.stick) : tr->flick.stick;
    for (int id = 0; id < TRICK_COUNT; id++) {
      if (k_tricks[id].kind != KIND_GRAB || k_tricks[id].dir != dir) continue;
      tr->grabbing = true;
      tr->cur = -1; /* an ollie's pitch gives way to the grab */
      tr->grab_id = id;
      tr->grab_t = 0.0f;
      tr->grab_slot = -1;
      break;
    }
  }
  if (tr->grabbing) {
    float before = tr->grab_t;
    tr->grab_t += TICK_DT;
    if (before < GRAB_MIN_TIME && tr->grab_t >= GRAB_MIN_TIME)
      tr->grab_slot = combo_add(tr, tr->grab_id, fakie);
    if (tr->grab_slot >= 0)
      tr->combo_score[tr->grab_slot] =
          (float)k_tricks[tr->grab_id].score +
          (float)k_tricks[tr->grab_id].per_s * (tr->grab_t - GRAB_MIN_TIME);
  }

  /* Manuals: the stick on 2 (manual) or 8 (nose manual), in stance. */
  int stick = fakie ? flick_mirror(tr->flick.stick) : tr->flick.stick;
  int want = stick == 2 ? 1 : stick == 8 ? -1 : 0;
  in->manual = 0;
  if (in->pop > 0.0f) {
    tr->manual_hold = 0.0f;
  } else if (sk->grounded && sk->manual) {
    /* Keep it while its key is held, and briefly after letting go (time to
     * flick out of it); another key ends it. */
    if (want == sk->manual) {
      tr->manual_off = 0.0f;
      in->manual = sk->manual;
    } else if (stick == 0) {
      tr->manual_off += TICK_DT;
      if (tr->manual_off < MANUAL_RELEASE_TIME) in->manual = sk->manual;
    }
  } else if (sk->grounded) {
    tr->manual_off = 0.0f;
    tr->manual_hold = want ? tr->manual_hold + TICK_DT : 0.0f;
    if (tr->manual_hold >= MANUAL_HOLD_TIME - 1e-4f) in->manual = want;
  } else {
    /* In the air: land into one if the key is held. */
    tr->manual_hold = 0.0f;
    tr->manual_off = 0.0f;
    if (air) in->manual = want;
  }

  /* Body flips: grabbing, UP = frontflip, DOWN = backflip; held, it
   * keeps going round (double, triple ...: tricks_after_step names it),
   * grab or not. Not grabbing or flipping, UP held off a vertical lip
   * airs out. */
  in->flip = 0;
  bool flipping = sk->body_flip != sk->body_flip_to;
  if (air && (tr->grabbing || flipping) && (held & (BTN_UP | BTN_DOWN))) {
    bool front = (held & BTN_UP) != 0;
    /* backflip: the nose comes up first, or the tail if fakie */
    in->flip = (front ? -1 : 1) * (fakie ? -1 : 1);
  }
  in->air_out = (held & BTN_UP) && !tr->grabbing && !flipping;
  in->pump = pkey && !grab_key && !tr->grabbing;

  /* The points of this air's tricks so far. */
  in->air_score = 0.0f;
  in->air_trick = false;
  if (tr->combo_open)
    for (int i = tr->air_first; i < tr->combo_n; i++) {
      in->air_score += tr->combo_score[i];
      if (!k_tricks[tr->combo[i]].pop_only) in->air_trick = true;
    }

  in->board_free = !board_caught(tr) || tr->grabbing;
}

/* The body flip of this air: a combo entry as it starts, named and
 * scored by its turns (double, triple, quad; more turns add
 * FLIP_EXTRA_SCORE each). */
static void update_flip(tricks_t *tr, const skater_t *sk) {
  if (!sk->flip_turns) return;
  bool fresh = sk->flip_seq != tr->flip_seq;
  if (!fresh && sk->flip_turns <= tr->flip_n) return;
  /* frontflip: nose down first, or the tail if fakie */
  bool front = (sk->flip_dir < 0) != tr->fakie;
  int n = sk->flip_turns < 4 ? sk->flip_turns : 4;
  int id = TRICK_FRONTFLIP + 2 * (n - 1) + (front ? 0 : 1);
  float score = (float)k_tricks[id].score +
                FLIP_EXTRA_SCORE * (float)(sk->flip_turns - n);
  if (fresh) {
    tr->flip_seq = sk->flip_seq;
    tr->flip_slot = combo_add(tr, id, tr->fakie);
  } else if (tr->flip_slot >= 0) {
    tr->combo[tr->flip_slot] = (uint8_t)id;
  }
  if (tr->flip_slot >= 0) tr->combo_score[tr->flip_slot] = score;
  tr->flip_n = sk->flip_turns;
}

/* The body spin of this air: a combo entry once it's within SPIN_SLACK
 * of a 180, upgraded as it turns on (360, 540). */
static void update_spin(tricks_t *tr, const skater_t *sk) {
  float a = sk->air_spin < 0.0f ? -sk->air_spin : sk->air_spin;
  int n = (int)((a + SPIN_SLACK) / M_PI_F);
  if (n > 3) n = 3;
  if (n <= tr->spin_n) return;
  tr->spin_n = n;
  /* turning left with the chest leading (regular) is frontside */
  bool fs = (sk->air_spin > 0.0f) != tr->fakie;
  int id = TRICK_FS_180 + 2 * (n - 1) + (fs ? 0 : 1);
  if (tr->spin_slot < 0) {
    tr->spin_slot = combo_add(tr, id, tr->fakie);
  } else {
    tr->combo[tr->spin_slot] = (uint8_t)id;
    tr->combo_score[tr->spin_slot] = (float)k_tricks[id].score;
  }
}

/* Starts a grind or manual: a combo entry that grows while it lasts. */
static void start_ride(tricks_t *tr, int id, bool fakie) {
  tr->cur = -1;
  tr->grabbing = false;
  tr->ride_id = id;
  tr->ride_t = 0.0f;
  tr->ride_slot = combo_add(tr, id, fakie);
}

void tricks_after_step(tricks_t *tr, const skater_t *sk) {
  if (tr->popup_t > 0.0f) tr->popup_t -= TICK_DT;

  /* A bail loses the combo; so does a reset. */
  if (sk->bails != tr->bails_seen) {
    tr->bails_seen = sk->bails;
    tr->landings_seen = sk->landings;
    if (!tr->combo_open) tr->combo_n = 0;
    tr->combo_open = false;
    tr->last_award = 0;
    tr->last_quality = LAND_BAD;
    tr->popup_t = POPUP_TIME;
    tr->combos_lost++;
    tr->in_air = false;
    settle(tr);
    return;
  }
  if (sk->respawns != tr->respawns_seen) {
    tr->respawns_seen = sk->respawns;
    tr->landings_seen = sk->landings;
    if (tr->combo_open) {
      tr->combo_open = false;
      tr->combo_n = 0;
      tr->combos_lost++;
    }
    tr->in_air = false;
    settle(tr);
    return;
  }

  bool air = !skater_on_surface(sk) && !skater_bailing(sk);
  if (air && !tr->in_air) {
    tr->fakie = sk->fakie; /* popped or rolled off */
    tr->spin_slot = -1;
    tr->spin_n = 0;
    tr->flip_slot = -1;
    tr->flip_n = 0;
    tr->flip_seq = sk->flip_seq;
    if (!tr->popped) tr->air_first = tr->combo_open ? tr->combo_n : 0;
  }
  if (air || tr->in_air) tr->popped = false;
  tr->in_air = air;
  /* Body spin, up to and including the landing tick. */
  if (air || sk->landings != tr->landings_seen) {
    update_spin(tr, sk);
    update_flip(tr, sk);
  }

  /* Landed: rolling away finishes the combo, unless straight into a
   * manual. */
  if (sk->landings != tr->landings_seen) {
    tr->landings_seen = sk->landings;
    settle(tr);
    if (!sk->manual) finish_combo(tr, sk->land_quality);
  }

  /* A grind or manual in progress: grows while it lasts. A manual let go
   * on the ground finishes the combo (popping out of it doesn't). */
  if (tr->ride_id >= 0) {
    const trick_def_t *d = &k_tricks[tr->ride_id];
    bool still = d->kind == KIND_GRIND ? sk->grind >= 0 : sk->manual != 0;
    if (still) {
      tr->ride_t += TICK_DT;
      if (tr->ride_slot >= 0)
        tr->combo_score[tr->ride_slot] =
            (float)d->score + (float)d->per_s * tr->ride_t;
    } else {
      tr->ride_id = -1;
      if (d->kind == KIND_MANUAL && sk->grounded) finish_combo(tr, LAND_CLEAN);
    }
  }
  if (tr->ride_id < 0 && sk->grind >= 0) {
    /* Which grind: the board's angle to the segment and the stick. */
    int stick = sk->fakie ? flick_mirror(tr->flick.stick) : tr->flick.stick;
    start_ride(tr, tricks_grind_for(sk->grind_perp, stick), sk->fakie);
  } else if (tr->ride_id < 0 && sk->grounded && sk->manual) {
    start_ride(tr, sk->manual > 0 ? TRICK_MANUAL : TRICK_NOSE_MANUAL,
               sk->fakie);
  }
}

static float sin_hump(float u) {
  u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
  return m_sinf(M_PI_F * u);
}

board_pose_t tricks_board_pose(const tricks_t *tr) {
  board_pose_t p = {0};
  if (tr->cur >= 0) {
    const trick_def_t *d = &k_tricks[tr->cur];
    float u = tr->t / d->duration;
    p.flip = d->flips * u;
    p.spin = d->spin * u;
    p.pitch = tr->pitch_sign * POP_PITCH * sin_hump(tr->t / POP_PITCH_TIME);
    if (d->flips != 0.0f || d->spin != 0.0f) {
      p.lift = FLIP_LIFT * sin_hump(u);
      p.tuck = FLIP_TUCK * sin_hump(u);
    }
  }
  return p;
}
