#include "tricks.h"

#include "tuning.h"

/* Gestures are in the rider's stance: 2 = tail, 8 = nose. The flips and
 * shove-its start off the tail like an ollie; the nollie flips start off
 * the nose like a nollie and flick back to the same side (kickflip left,
 * heelflip right). Flip sign: + = kickflip
 * way. Spin sign: + = backside (pop shove-it). */
const trick_def_t k_tricks[TRICK_COUNT] = {
    /* name            from to pop_only axis      flips  spin   dur   score */
    {"OLLIE",          2, 8, true,  FLIP_NONE, 0.0f,  0.0f,  0.30f, 50},
    {"NOLLIE",         8, 2, true,  FLIP_NONE, 0.0f,  0.0f,  0.30f, 80},
    {"KICKFLIP",       2, 7, false, FLIP_ROLL, 1.0f,  0.0f,  0.42f, 150},
    {"HEELFLIP",       2, 9, false, FLIP_ROLL, -1.0f, 0.0f,  0.42f, 150},
    {"NOLLIE KICKFLIP", 8, 1, false, FLIP_ROLL, 1.0f, 0.0f, 0.42f, 180},
    {"NOLLIE HEELFLIP", 8, 3, false, FLIP_ROLL, -1.0f, 0.0f, 0.42f, 180},
    {"POP SHOVE-IT",   2, 1, false, FLIP_NONE, 0.0f,  0.5f,  0.36f, 100},
    {"FS SHOVE-IT",    2, 3, false, FLIP_NONE, 0.0f,  -0.5f, 0.36f, 100},
    {"GRAB",           0, 0, false, FLIP_NONE, 0.0f,  0.0f,  0.0f,
     (uint16_t)GRAB_SCORE},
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

void tricks_input(tricks_t *tr, const skater_t *sk, buttons_t held,
                  skater_input_t *in) {
  flick_push(&tr->flick, held);

  /* The board trick turns until its duration is up, then it's caught. */
  if (tr->cur >= 0) {
    tr->t += TICK_DT;
    if (tr->t >= k_tricks[tr->cur].duration) tr->cur = -1;
  }

  /* Gestures, mirrored when riding (or having taken off) fakie. */
  bool fakie = sk->grounded ? sk->fakie : tr->fakie;
  for (int id = 0; id < TRICK_COUNT; id++) {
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
    } else if (tr->in_air && !d->pop_only && tr->cur < 0 && !tr->grabbing) {
      start_trick(tr, id, 0.0f);
    }
    break; /* the stick arrived at one key: one gesture at most */
  }

  /* Grab: 0 held in the air with the board under the feet. */
  bool grab_key = (held & BTN_NUM(0)) != 0;
  if (!sk->grounded && tr->in_air && grab_key &&
      (tr->grabbing || tr->cur < 0)) {
    if (!tr->grabbing) {
      tr->grabbing = true;
      tr->grab_t = 0.0f;
    }
    float before = tr->grab_t;
    tr->grab_t += TICK_DT;
    if (before < GRAB_MIN_TIME && tr->grab_t >= GRAB_MIN_TIME)
      combo_add(tr, TRICK_GRAB);
    if (tr->grab_t >= GRAB_MIN_TIME && tr->combo_n &&
        tr->combo[tr->combo_n - 1] == TRICK_GRAB)
      tr->combo_score[tr->combo_n - 1] =
          GRAB_SCORE + GRAB_SCORE_PER_S * (tr->grab_t - GRAB_MIN_TIME);
  } else {
    tr->grabbing = false;
  }

  in->board_free = tr->cur >= 0 || tr->grabbing;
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
  } else if (tr->grabbing) {
    float k = tr->grab_t / 0.1f;
    k = k > 1.0f ? 1.0f : k;
    p.lift = GRAB_LIFT * k;
    p.roll = GRAB_ROLL * k;
  }
  return p;
}
