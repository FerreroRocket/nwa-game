#include "challenge.h"

#include "park.h"
#include "tuning.h"

#define GAP_POPUP_TIME 1.5f
/* Grinding "end to end": covering all but this much of the segment (the
 * lock-on window starts GRIND_END_MARGIN in, and a pop near the end still
 * counts). */
#define GRIND_SLACK 1.5f
/* "To the top": the board this far upside down (-up.y; 0.85: within
 * about 30 degrees of the ceiling). */
#define CARVE_TOP_UP 0.85f

void chal_reset(chal_t *c, const level_t *lv, const skater_t *sk,
                const tricks_t *tr) {
  c->lv = lv;
  c->active = -1;
  c->time_left = 0.0f;
  c->score_base = tr->total;
  c->result = 0;
  c->in_air = false;
  c->takeoff = sk->pos;
  c->first_entry = 0;
  c->surface_entries = 0;
  c->landings_seen = sk->landings;
  c->bails_seen = sk->bails;
  c->airs_seen = tr->airs_landed;
  c->grind_seg = -1;
  c->grind_ok = false;
  c->last_gap = -1;
  c->gap_popup_t = 0.0f;
}

void chal_start(chal_t *c, int i, const skater_t *sk, const tricks_t *tr) {
  chal_reset(c, c->lv, sk, tr);
  c->active = i;
  c->time_left = (float)c->lv->challenges[i].time_s;
}

void chal_stop(chal_t *c) { c->active = -1; }

bool chal_trick_matches(uint8_t want, int id) {
  if (want == CH_ANY_GRAB) return k_tricks[id].kind == KIND_GRAB;
  if (want == CH_ANY_FLIP)
    return k_tricks[id].kind == KIND_FLICK &&
           k_tricks[id].flip_axis != FLIP_NONE;
  return id == want;
}

static bool in_rect(vec3_t p, float x0, float z0, float x1, float z1) {
  return p.x >= x0 && p.x <= x1 && p.z >= z0 && p.z <= z1;
}

static bool cleared(const lvl_gap_t *g, vec3_t from, vec3_t to) {
  return in_rect(from, g->fx0, g->fz0, g->fx1, g->fz1) &&
         in_rect(to, g->tx0, g->tz0, g->tx1, g->tz1);
}

/* Position along segment i (m from its start). */
static float seg_param(int i, vec3_t p, float *len) {
  park_seg_t g = park_seg(i);
  vec3_t d = v3_sub(g.b, g.a);
  *len = v3_length(d);
  return v3_dot(v3_sub(p, g.a), v3_scale(d, 1.0f / *len));
}

chal_event_t chal_step(chal_t *c, const skater_t *sk, const tricks_t *tr) {
  const level_t *lv = c->lv;
  const lvl_challenge_t *ch = c->active >= 0 ? &lv->challenges[c->active]
                                              : 0;
  bool done = false;
  if (c->gap_popup_t > 0.0f) c->gap_popup_t -= TICK_DT;

  /* A bail: nothing in progress counts (a clean challenge is over). */
  bool bailed = false;
  if (sk->bails != c->bails_seen) {
    bailed = true;
    c->bails_seen = sk->bails;
    c->landings_seen = sk->landings;
    c->in_air = false;
    c->grind_ok = false;
    c->grind_seg = -1;
  }

  /* Grinding a segment: how much of it has been covered. */
  if (sk->grind >= 0) {
    float len, t = seg_param(sk->grind, sk->pos, &len);
    if (sk->grind != c->grind_seg) {
      c->grind_seg = sk->grind;
      c->g_min = c->g_max = t;
    }
    if (t < c->g_min) c->g_min = t;
    if (t > c->g_max) c->g_max = t;
    if (ch && ch->kind == CH_GRIND && sk->grind == ch->seg &&
        c->g_min <= GRIND_SLACK && c->g_max >= len - GRIND_SLACK)
      c->grind_ok = true;
  } else {
    c->grind_seg = -1;
  }

  /* Airs: takeoff and landing. */
  bool on = skater_on_surface(sk), bailing = skater_bailing(sk);
  if (!on && !bailing && !c->in_air) {
    c->in_air = true;
    c->takeoff = sk->pos;
    c->first_entry = c->surface_entries;
  }
  if (on) {
    if (c->in_air && sk->grind >= 0) c->in_air = false; /* locked on */
    c->surface_entries = tr->combo_open ? tr->combo_n : 0;
  }
  if (sk->landings != c->landings_seen) {
    c->landings_seen = sk->landings;
    if (c->in_air && !bailing && sk->land_quality != LAND_BAD) {
      /* A landed air: gaps, and the challenge's trick. */
      vec3_t to = sk->pos;
      int gap_hit = -1;
      /* The first one listed (levels list the specific ones first). */
      for (int g = 0; g < lv->n_gaps && gap_hit < 0; g++) {
        if (!lv->gaps[g].hidden && cleared(&lv->gaps[g], c->takeoff, to)) {
          gap_hit = g;
          c->last_gap = g;
          c->gap_popup_t = GAP_POPUP_TIME;
        }
      }
      if (ch && ch->kind == CH_GAP &&
          cleared(&lv->gaps[ch->gap], c->takeoff, to))
        done = true;
      if (ch && ch->kind == CH_TRICK &&
          (ch->gap < 0 || cleared(&lv->gaps[ch->gap], c->takeoff, to))) {
        for (int e = c->first_entry; e < tr->combo_n; e++)
          if (chal_trick_matches(ch->trick, tr->combo[e])) done = true;
      }
      if (c->grind_ok) done = true;
    }
    c->in_air = false;
  }

  /* Combos and score. */
  if (tr->airs_landed != c->airs_seen) {
    c->airs_seen = tr->airs_landed;
    if (ch && ch->kind == CH_COMBO && tr->last_quality != LAND_BAD) {
      if (tr->last_award > c->result) c->result = tr->last_award;
      if (tr->last_award >= ch->target) done = true;
    }
  }
  if (ch && (ch->kind == CH_REACH || ch->kind == CH_CARVE)) {
    const lvl_gap_t *g = &lv->gaps[ch->gap];
    const bool in = in_rect(sk->pos, g->tx0, g->tz0, g->tx1, g->tz1);
    if (in && ch->kind == CH_REACH && !bailing) done = true;
    /* upside down on the pipe's ceiling (or a loop's top), riding it */
    if (in && ch->kind == CH_CARVE && sk->grounded && !bailing &&
        sk->up.y < -CARVE_TOP_UP && park_surface_free(sk->surface))
      done = true;
  }
  if (ch && ch->kind == CH_SCORE) {
    c->result = tr->total - c->score_base;
    if (c->result >= ch->target) done = true;
  }

  if (!ch) return CHAL_NONE;
  if (bailed && ch->clean) return CHAL_FAILED; /* (time left: BAILED) */
  if (done) {
    if (ch->kind != CH_SCORE && ch->kind != CH_COMBO)
      c->result = (uint32_t)(c->time_left + 0.5f); /* seconds to spare */
    return CHAL_COMPLETE;
  }
  c->time_left -= TICK_DT;
  if (c->time_left <= 0.0f) {
    c->time_left = 0.0f;
    return CHAL_FAILED;
  }
  return CHAL_NONE;
}
