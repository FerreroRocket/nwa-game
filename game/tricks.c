#include "tricks.h"

#include "tuning.h"

/* Gestures and grab directions are in the rider's stance: 2 = tail,
 * 8 = nose. The flips and shove-its start off the tail like an ollie; the nollie flips start off
 * the nose like a nollie and flick back to the same side (kickflip left,
 * heelflip right). Grabs: 8 nose, 2 tail, 6 toe side (indy), 4 heel side
 * (melon), 9 toe side by the nose (mute), 1 heel side by the tail
 * (stalefish). Flip sign: + = kickflip
 * way. Spin sign: + = backside (pop shove-it). */
const trick_def_t k_tricks[TRICK_COUNT] = {
    /* name            from to pop_only axis      flips  spin   dur   score */
    {"OLLIE",          2, 8, true,  FLIP_NONE, 0.0f,  0.0f,  0.30f, 50, 0, 0},
    {"NOLLIE",         8, 2, true,  FLIP_NONE, 0.0f,  0.0f,  0.30f, 80, 0, 0},
    {"KICKFLIP",       2, 7, false, FLIP_ROLL, 1.0f,  0.0f,  0.42f, 150, 0, 0},
    {"HEELFLIP",       2, 9, false, FLIP_ROLL, -1.0f, 0.0f,  0.42f, 150, 0, 0},
    {"NOLLIE KICKFLIP", 8, 1, false, FLIP_ROLL, 1.0f, 0.0f, 0.42f, 180, 0, 0},
    {"NOLLIE HEELFLIP", 8, 3, false, FLIP_ROLL, -1.0f, 0.0f, 0.42f, 180, 0, 0},
    {"POP SHOVE-IT",   2, 1, false, FLIP_NONE, 0.0f,  0.5f,  0.36f, 100, 0, 0},
    {"FS SHOVE-IT",    2, 3, false, FLIP_NONE, 0.0f,  -0.5f, 0.36f, 100, 0, 0},
    /* name          from to pop_only axis    flips spin  dur  score grab pose */
    {"NOSE GRAB",      0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, 60, 8,
     POSE_GRAB_NOSE},
    {"TAIL GRAB",      0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, 60, 2,
     POSE_GRAB_TAIL},
    {"INDY",           0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, 80, 6,
     POSE_GRAB_INDY},
    {"MELON",          0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, 80, 4,
     POSE_GRAB_MELON},
    {"MUTE",           0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, 90, 9,
     POSE_GRAB_MUTE},
    {"STALEFISH",      0, 0, false, FLIP_NONE, 0.0f, 0.0f, 0.0f, 100, 1,
     POSE_GRAB_STALEFISH},
};

void tricks_reset(tricks_t *tr, const skater_t *sk) {
  tricks_t zero = {0};
  *tr = zero;
  flick_reset(&tr->flick);
  tr->cur = -1;
  tr->landings_seen = sk->landings;
  tr->in_air = !sk->grounded;
}

static void combo_add(tricks_t *tr, int id) {
  if (tr->combo_n >= COMBO_MAX) return;
  tr->combo[tr->combo_n] = (uint8_t)id;
  tr->combo_score[tr->combo_n] = (float)k_tricks[id].score;
  tr->combo_n++;
}

static void start_air(tricks_t *tr, const skater_t *sk) {
  tr->in_air = true;
  tr->fakie = sk->fakie;
  tr->combo_n = 0;
  tr->popup_t = 0.0f;
  tr->grabbing = false;
  tr->grab_t = 0.0f;
}

static void start_trick(tricks_t *tr, int id, float pitch_sign) {
  tr->cur = id;
  tr->t = 0.0f;
  tr->pitch_sign = pitch_sign;
  combo_add(tr, id);
}

/* The board is under the feet: no flip or spin turning it (an ollie's
 * pitch doesn't count: the feet never leave it). */
static bool board_caught(const tricks_t *tr) {
  return tr->cur < 0 || k_tricks[tr->cur].pop_only;
}

void tricks_input(tricks_t *tr, const skater_t *sk, buttons_t held,
                  skater_input_t *in) {
  flick_push(&tr->flick, held);

  /* The board trick turns until its duration is up, then it's caught. */
  if (tr->cur >= 0) {
    tr->t += TICK_DT;
    if (tr->t >= k_tricks[tr->cur].duration) tr->cur = -1;
  }

  /* Gestures, mirrored when riding (or having taken off) fakie. Ignored
   * while 0 is held in the air: that's for grabs. */
  bool fakie = sk->grounded ? sk->fakie : tr->fakie;
  bool grab_key = (held & BTN_NUM(0)) != 0;
  for (int id = 0; id < TRICK_COUNT && !(grab_key && !sk->grounded); id++) {
    const trick_def_t *d = &k_tricks[id];
    if (!d->from) continue;
    int from = fakie ? flick_mirror(d->from) : d->from;
    int to = fakie ? flick_mirror(d->to) : d->to;
    float flick_s;
    if (!flick_gesture(&tr->flick, from, to, &flick_s)) continue;
    if (sk->grounded) {
      start_air(tr, sk);
      in->pop = flick_pop_speed(flick_s);
      start_trick(tr, id, d->from == 2 ? 1.0f : -1.0f);
    } else if (tr->in_air && !d->pop_only && board_caught(tr) &&
               !tr->grabbing) {
      start_trick(tr, id, 0.0f);
    }
    break; /* the stick arrived at one key: one gesture at most */
  }

  /* Grabs: 0 plus a direction, in the air, with the board under the feet;
   * held as long as 0 is. */
  if (tr->grabbing && (!grab_key || sk->grounded)) tr->grabbing = false;
  if (!tr->grabbing && grab_key && !sk->grounded && tr->in_air &&
      board_caught(tr) && tr->flick.stick) {
    int dir = fakie ? flick_mirror(tr->flick.stick) : tr->flick.stick;
    for (int id = 0; id < TRICK_COUNT; id++) {
      if (k_tricks[id].grab != dir) continue;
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
    if (before < GRAB_MIN_TIME && tr->grab_t >= GRAB_MIN_TIME &&
        tr->combo_n < COMBO_MAX) {
      tr->grab_slot = tr->combo_n;
      combo_add(tr, tr->grab_id);
    }
    if (tr->grab_slot >= 0)
      tr->combo_score[tr->grab_slot] =
          (float)k_tricks[tr->grab_id].score +
          GRAB_SCORE_PER_S * (tr->grab_t - GRAB_MIN_TIME);
  }

  in->board_free = !board_caught(tr) || tr->grabbing;
}

float tricks_combo_base(const tricks_t *tr) {
  float base = 0.0f;
  for (int i = 0; i < tr->combo_n; i++) base += tr->combo_score[i];
  return base;
}

void tricks_after_step(tricks_t *tr, const skater_t *sk) {
  if (tr->popup_t > 0.0f) tr->popup_t -= TICK_DT;
  if (!sk->grounded && !tr->in_air) start_air(tr, sk); /* rolled off */
  if (sk->landings != tr->landings_seen) {
    tr->landings_seen = sk->landings;
    tr->in_air = false;
    tr->cur = -1; /* the board is under the feet now, caught or not */
    tr->grabbing = false;
    if (tr->combo_n) {
      static const float k_factor[] = {1.0f, LAND_SKETCHY_SCORE, 0.0f};
      float award = tricks_combo_base(tr) * (float)tr->combo_n *
                    k_factor[sk->land_quality];
      tr->last_award = (uint32_t)(award + 0.5f);
      tr->last_quality = sk->land_quality;
      tr->total += tr->last_award;
      tr->popup_t = POPUP_TIME;
      tr->airs_landed++;
    }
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
