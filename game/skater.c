#include "skater.h"

#include "park.h"
#include "tuning.h"

/* catch_age stops counting here: long enough ago is all that matters. */
#define CATCH_AGE_MAX 10.0f

static const vec3_t k_gravity = {0.0f, -GRAVITY, 0.0f};

const rider_t k_rider_neutral = {
    .land_chance = 1.0f, .ollie_chance = 1.0f, .grind_chance = 1.0f,
    .trans_bail = 0.0f, .ollie_max_pop = 0.0f, .push_bail = 0.0f,
    .prove_tricks = 0, .pop_height = 1.0f,
    .push_speed = 1.0f, .pump_speed = 1.0f, .carve = 1.0f, .spin = 1.0f,
    .land_limit = 1.0f, .bail_drama = 1.0f, .bail_slide = 1.0f,
    .event = QUIRK_EV_NONE, .event_every = 0.0f, .event_chance = 0.0f};

/* Per-tick blend factor for a lag (time constant) in seconds. */
static float lag_k(float lag) { return TICK_DT / (lag + TICK_DT); }

static float clampf(float v, float lo, float hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

/* v without its component along the unit normal n. */
static vec3_t tangent(vec3_t v, vec3_t n) {
  return v3_sub(v, v3_scale(n, v3_dot(v, n)));
}

/* Unit vector perpendicular to n, as close as possible to the first of
 * a, b, c that isn't (nearly) parallel to n. */
static vec3_t ortho_dir(vec3_t n, vec3_t a, vec3_t b, vec3_t c) {
  const vec3_t cand[3] = {a, b, c};
  for (int i = 0; i < 3; i++) {
    vec3_t t = tangent(cand[i], n);
    float len = v3_length(t);
    if (len > 1e-3f * (v3_length(cand[i]) + 1e-6f) && len > 1e-6f)
      return v3_scale(t, 1.0f / len);
  }
  /* n is along all three: any perpendicular will do. */
  vec3_t t = tangent(v3(1.0f, 0.0f, 0.0f), n);
  if (v3_length(t) < 0.1f) t = tangent(v3(0.0f, 0.0f, 1.0f), n);
  return v3_normalize(t);
}

/* Grounded: the topmost surface within snapping range whose normal is close
 * enough to the board's up; on a surface ridden any way up (a pipe, a
 * loop, a lofted ramp: park_surface_free), any part of the same collider
 * whatever its angle (what holds the board on there is the curve:
 * attached). */
static bool find_ground(vec3_t p, vec3_t up, int surface, park_hit_t *out) {
  const float min_cos = m_cosf(SNAP_MAX_TURN);
  bool found = false;
  park_hit_t hits[PARK_MAX_HITS];
  int n = park_surfaces(p, hits, PARK_MAX_HITS);
  for (int i = 0; i < n; i++) {
    park_hit_t h = hits[i];
    if (h.dist > SNAP_ABOVE || h.dist < -SNAP_BELOW) continue;
    if (v3_dot(h.normal, up) < min_cos &&
        !(park_surface_free(h.id) && park_same_collider(h.id, surface)))
      continue;
    if (!found || h.dist < out->dist) {
      *out = h;
      found = true;
    }
  }
  return found;
}

/* On a surface ridden any way up, the curve has to hold the board on: it
 * stays while v^2 x the bend (the push the surface has to give to turn the
 * motion) is more than the part of gravity pulling it off. Anything else
 * holds whenever it's within reach. */
static bool surface_holds(const park_hit_t *h, vec3_t v) {
  if (!park_surface_free(h->id)) return true;
  vec3_t vt = v3_sub(v, v3_scale(h->normal, v3_dot(v, h->normal)));
  float sp = v3_length(vt);
  float bend =
      sp > 1e-3f ? park_surface_bend(h->id, h->point, v3_scale(vt, 1.0f / sp))
                 : 0.0f;
  return v3_dot(vt, vt) * bend + GRAVITY * h->normal.y >= 0.0f;
}

/* How hard the surface presses the board (in g) on a pipe or a loop: what
 * holds it on, v^2 x the bend plus gravity's push into it. The wheels'
 * grip and rolling resistance go with it (tuning.h, TUBE_*). 1 anywhere
 * else (the usual grip and friction). */
static float tube_load(int id, vec3_t p, vec3_t n, vec3_t v) {
  surf_kind_t k = park_surface_kind(id);
  if (k != SURFK_PIPE && k != SURFK_LOOP) return 1.0f;
  vec3_t vt = v3_sub(v, v3_scale(n, v3_dot(v, n)));
  float sp = v3_length(vt);
  float bend = sp > 1e-3f ? park_surface_bend(id, p, v3_scale(vt, 1.0f / sp))
                          : 0.0f;
  float g = (sp * sp * bend + GRAVITY * n.y) / GRAVITY;
  return g > 0.0f ? g : 0.0f;
}

/* Airborne: a surface the board went through this tick, moving into it.
 * Deeper than one tick of travel means it came in from the side (a wall's
 * job, not a landing). */
/* A landing from the air at p (from prev this tick): the nearest surface
 * p is just under, coming down onto it. Deeper than this tick's speed
 * into it, only if this tick crossed it: prev was over it (or not over
 * it at all: off a coping, onto the steep transition just below, falling
 * along it) and it's no more than LAND_CROSS_DEPTH deep. */
static bool find_landing(vec3_t prev, vec3_t p, vec3_t v, park_hit_t *out) {
  bool found = false;
  park_hit_t hits[PARK_MAX_HITS];
  int n = park_surfaces(p, hits, PARK_MAX_HITS);
  for (int i = 0; i < n; i++) {
    park_hit_t h = hits[i];
    if (h.dist >= 0.0f) continue;
    float vn = v3_dot(v, h.normal);
    if (vn >= 0.0f) continue;
    if (h.dist < vn * TICK_DT - 0.02f) {
      park_hit_t hp;
      if (h.dist < -LAND_CROSS_DEPTH ||
          (park_surface(h.id, prev, &hp) && hp.dist < -0.02f))
        continue;
    }
    /* not onto a ceiling that wouldn't hold it (just off it, falling) */
    if (!surface_holds(&h, v)) continue;
    if (!found || h.dist < out->dist) {
      *out = h;
      found = true;
    }
  }
  return found;
}

void skater_reset(skater_t *sk, float x, float z, float yaw) {
  skater_t zero = {0};
  uint32_t rng = sk->rng;
  *sk = zero;
  sk->rng = rng;
  sk->rider = sk->base = k_rider_neutral; /* skater_set_rider after this */
  sk->pos = v3(x, 0.0f, z);
  sk->vel = v3(0.0f, 0.0f, 0.0f);
  sk->up = v3(0.0f, 1.0f, 0.0f);
  sk->fwd = v3(-m_sinf(yaw), 0.0f, -m_cosf(yaw));
  sk->grounded = true;
  sk->surface = SURF_GROUND;
  sk->slide_dir = 1.0f;
  sk->fakie = false;
  sk->catch_age = CATCH_AGE_MAX;
  sk->push_t = -1.0f;
  sk->grind = -1;
  sk->relock_seg = -1;
  sk->bail_t = -1.0f;
  sk->pump_ref_t = -1.0f;
  sk->pump_hold_t = -1.0f;
  sk->reentry = true;
  for (int i = 0; i < 2; i++) {
    sk->safe_pos[i] = sk->pos;
    sk->safe_dir[i] = sk->fwd;
    sk->safe_surface[i] = SURF_GROUND;
  }
}

void skater_respawn(skater_t *sk) {
  vec3_t pos = sk->safe_pos[1], dir = sk->safe_dir[1];
  int surface = sk->safe_surface[1];
  /* Everything but the counters and the random state starts afresh. */
  skater_t keep = *sk;
  skater_reset(sk, pos.x, pos.z, m_atan2f(-dir.x, -dir.z));
  sk->pos = pos;
  sk->surface = surface;
  for (int i = 0; i < 2; i++) {
    sk->safe_pos[i] = pos;
    sk->safe_surface[i] = surface;
  }
  sk->landings = keep.landings;
  sk->bails = keep.bails;
  sk->bail_reason = keep.bail_reason;
  sk->wall_hits = keep.wall_hits;
  sk->pops = keep.pops;
  sk->pushes = keep.pushes;
  sk->grinds = keep.grinds;
  sk->pumps = keep.pumps;
  sk->airs_out = keep.airs_out;
  sk->respawns = keep.respawns + 1;
  sk->land_quality = keep.land_quality;
  sk->rider = sk->base = keep.base; /* (proving again, if it was proven) */
  sk->ride_t = keep.ride_t;
  sk->event_due = keep.event_due;
}

void skater_set_rider(skater_t *sk, const rider_t *r) {
  sk->rider = *r;
  if (!(sk->rider.bail_drama > 0.0f)) sk->rider.bail_drama = 1.0f;
  if (!(sk->rider.bail_slide >= 1.0f)) sk->rider.bail_slide = 1.0f;
  sk->base = sk->rider;
  sk->push_proven = false;
  sk->tricks_proven = 0;
  sk->sleep_t = 0.0f;
  sk->aura_t = 0.0f;
  sk->event_due = false;
  sk->climbing = false;
}

bool skater_asleep(const skater_t *sk) { return sk->sleep_t > 0.0f; }
bool skater_aura(const skater_t *sk) { return sk->aura_t > 0.0f; }

bool skater_on_surface(const skater_t *sk) {
  return sk->bail_t < 0.0f && (sk->grounded || sk->grind >= 0);
}

bool skater_bailing(const skater_t *sk) { return sk->bail_t >= 0.0f; }

float skater_speed(const skater_t *sk) { return v3_length(sk->vel); }

/* v with its magnitude scaled to `speed`. */
static vec3_t with_speed(vec3_t v, float speed) {
  float len = v3_length(v);
  return len > 1e-6f ? v3_scale(v, speed / len) : v;
}

/* Energy per kg at speed v and height y (auto-pump). */
static float energy(float v, float y) { return 0.5f * v * v + GRAVITY * y; }

/* ------------------------------------------------------- pumping */

/* A curved wall to pump on (tuning.h "Pumping"; not a kicker). */
static bool is_wall(int id) { return park_pump_wall(id); }

bool skater_on_wall(const skater_t *sk) {
  return sk->grounded && sk->bail_t < 0.0f && is_wall(sk->surface);
}

/* A timing error (s, either way) as a score: 1 within `sweet`, falling
 * linearly to 0 at PUMP_TIMING_ZERO. */
static float pump_timing(float err, float sweet) {
  if (err < 0.0f) err = -err;
  if (err <= sweet) return 1.0f;
  if (err >= PUMP_TIMING_ZERO) return 0.0f;
  return 1.0f - (err - sweet) / (PUMP_TIMING_ZERO - sweet);
}

/* The surface's pull shape: 0 on flat and on vertical, 1 at 45 degrees. */
static float pump_shape(vec3_t n) {
  float c = n.y < 0.0f ? 0.0f : n.y > 1.0f ? 1.0f : n.y;
  return 2.0f * c * m_sqrtf(1.0f - c * c);
}

/* Adds energy per kg (less if de < 0) to the motion, keeping its line. */
static void add_energy(skater_t *sk, float de) {
  float sp = v3_length(sk->vel);
  float e = 0.5f * sp * sp + de;
  sk->vel = with_speed(sk->vel, e > 0.0f ? m_sqrtf(2.0f * e) : 0.0f);
}

/* The gain's fade with the height the energy would carry the rider above
 * the wall's coping (tuning.h). */
static float pump_fade(const skater_t *sk, bool no_fade) {
  float y, h;
  if (no_fade || !park_surface_coping(sk->surface, sk->pos, &y, &h))
    return 1.0f;
  float sp = v3_length(sk->vel);
  float a = 0.5f * sp * sp / GRAVITY + sk->pos.y - y;
  if (a <= 0.0f) return 1.0f;
  float ps = sk->rider.pump_speed;
  float ref = h * PUMP_FADE_AIR_FRAC;
  if (ref < PUMP_FADE_AIR_MIN) ref = PUMP_FADE_AIR_MIN;
  float r = a / (ref * ps * ps);
  return 1.0f / (1.0f + r * r);
}

/* A pass starts (its top): press quality qp (< 0: not pressed yet). */
static void pass_begin(skater_t *sk, float qp) {
  sk->pass = 1;
  sk->pass_t = 0.0f;
  sk->pass_qp = qp;
  sk->pass_gain = 0.0f;
  sk->pass_rel_t = -1.0f;
}

/* A pass ends: the release timing scored, what it missed taken back. */
static void pass_score(skater_t *sk, float rel_err) {
  float qr = pump_timing(rel_err, PUMP_SWEET);
  if (sk->pass_gain > 0.0f) add_energy(sk, -sk->pass_gain * (1.0f - qr));
  float q = sk->pass_qp * qr;
  if (q >= PUMP_GOOD_Q) {
    sk->pump_q = q;
    sk->pump_popup_t = PUMP_POPUP_TIME;
  }
  sk->carve_pumps++;
  sk->pass = 0;
}

/* Grounded, after following the surface (vy0: the vertical speed before
 * this tick, dy: the height change). */
static void pump_ground(skater_t *sk, const skater_input_t *in, float vy0,
                        float dy) {
  const bool wall = is_wall(sk->surface), held = in->pump;
  const float vy = sk->vel.y;
  /* held going down a wall: a pump (held climbing, it may still be the
   * start of an ollie at the lip) */
  if (wall && held && vy < 0.0f) sk->pump_run = true;
  if (wall && vy < 0.0f && vy0 >= 0.0f) { /* the top of a pass */
    if (sk->pass == 2) pass_score(sk, sk->pass_t);
    pass_begin(sk, held ? pump_timing(sk->pump_hold_t, PUMP_SWEET) : -1.0f);
  } else if (held && wall && dy > 0.0f && sk->pass != 1) {
    /* holding it down on the way up costs speed */
    add_energy(sk, -PUMP_CLIMB_LOSS * GRAVITY * pump_shape(sk->up) * dy);
  }
  if (sk->pass != 1) return;
  if (held && sk->pass_qp < 0.0f && sk->pass_rel_t < 0.0f)
    sk->pass_qp = pump_timing(sk->pass_t, PUMP_SWEET); /* pressed now */
  if (!held && sk->pass_qp >= 0.0f && sk->pass_rel_t < 0.0f)
    sk->pass_rel_t = 0.0f; /* let go now */
  if (held && sk->pass_qp > 0.0f && sk->pass_rel_t < 0.0f && wall &&
      dy < 0.0f) {
    float de = PUMP_ACCEL * sk->pass_qp * GRAVITY * pump_shape(sk->up) *
               -dy * pump_fade(sk, in->pump_no_fade);
    add_energy(sk, de);
    sk->pass_gain += de;
  }
  if (!wall || vy >= 0.0f) { /* the bottom */
    if (sk->pass_qp < 0.0f)
      sk->pass = 0;
    else if (sk->pass_rel_t >= 0.0f)
      pass_score(sk, sk->pass_rel_t);
    else {
      sk->pass = 2;
      sk->pass_t = 0.0f;
    }
    return;
  }
  sk->pass_t += TICK_DT;
  if (sk->pass_rel_t >= 0.0f) sk->pass_rel_t += TICK_DT;
}

/* Predicted s until an air comes back down to its takeoff height. */
static float time_to_land(const skater_t *sk) {
  float vy = sk->vel.y, d = sk->pos.y - sk->takeoff_y;
  float disc = vy * vy + 2.0f * GRAVITY * d;
  if (disc < 0.0f) return 0.0f;
  return (vy + m_sqrtf(disc)) / GRAVITY;
}

/* PUMP_KEY, each tick: how long it's held; a fresh press late in a lip
 * air is an air pump, not a flick; let go after pumping, the legs
 * extend. A held pass's release is scored here. */
static void pump_key(skater_t *sk, const skater_input_t *in) {
  const float dt = TICK_DT;
  if (in->pump) {
    if (sk->pump_hold_t < 0.0f) {
      sk->pump_hold_t = 0.0f;
      sk->pump_run = false;
      sk->pump_late = !sk->grounded && sk->grind < 0 && sk->lip_id != 0 &&
                      !sk->aired_out && time_to_land(sk) <= AIR_PUMP_WINDOW;
    } else {
      sk->pump_hold_t += dt;
    }
  } else {
    if (sk->pump_hold_t >= 0.0f && sk->pump_run && sk->grounded)
      sk->pump_extend_t = PUMP_EXTEND_TIME;
    sk->pump_hold_t = -1.0f;
  }
  if (sk->pass == 2) {
    sk->pass_t += dt;
    if (!in->pump || sk->pass_t >= PUMP_TIMING_ZERO)
      pass_score(sk, sk->pass_t);
  }
  if (sk->pump_extend_t > 0.0f) sk->pump_extend_t -= dt;
  if (sk->pump_popup_t > 0.0f) sk->pump_popup_t -= dt;
}

/* A new air begins: nothing spun or flipped yet, the re-entry helper on. */
static void air_begin(skater_t *sk) {
  sk->takeoff_y = sk->pos.y;
  sk->air_spin = 0.0f;
  sk->body_flip = sk->body_flip_to = 0.0f;
  sk->flip_dir = sk->flip_turns = 0;
  sk->aired_out = false;
  sk->air_pop = 0.0f;
}

/* Signed angle (rad) from unit a to unit b about the unit axis n. */
static float angle_about(vec3_t a, vec3_t b, vec3_t n) {
  return m_atan2f(v3_dot(v3_cross(a, b), n), v3_dot(a, b));
}

/* xorshift32: deterministic from the seed (game_init). */
static uint32_t rng_next(skater_t *sk) {
  uint32_t x = sk->rng ? sk->rng : 0x9E3779B9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  sk->rng = x;
  return x;
}

/* Uniform in -1..1. */
static float rng_signed(skater_t *sk) {
  return (float)(rng_next(sk) >> 8) * (2.0f / 16777215.0f) - 1.0f;
}

/* True with chance p. Rolls only for 0 < p < 1, so a rider without the
 * quirk leaves the random state untouched. */
static bool happens(skater_t *sk, float p) {
  if (p <= 0.0f) return false;
  if (p >= 1.0f) return true;
  return (float)(rng_next(sk) >> 8) * (1.0f / 16777216.0f) < p;
}

/* A push or trick that the rider's chances let stand: once the first
 * push and prove_tricks tricks have, AURA, and the neutral rider until the
 * next bail (the respawn brings back sk->base). */
static void proved(skater_t *sk, bool push) {
  if (sk->rider.prove_tricks <= 0) return;
  if (push) sk->push_proven = true;
  else sk->tricks_proven++;
  if (sk->push_proven && sk->tricks_proven >= sk->rider.prove_tricks) {
    sk->rider = k_rider_neutral;
    sk->aura_t = AURA_TIME;
  }
}

/* A landing that would stand: does the rider make it (rider_t)? A trick
 * in the air rolls land_chance; an ollie (popped, no other trick) bails
 * if popped harder than ollie_max_pop, else rolls ollie_chance; a plain
 * air (rolled off something) always stands. */
static bail_reason_t landing_luck(skater_t *sk, const skater_input_t *in) {
  const rider_t *r = &sk->rider;
  if (in->air_trick)
    return happens(sk, 1.0f - r->land_chance) ? BAIL_LUCK : BAIL_NONE;
  if (sk->air_pop <= 0.0f) return BAIL_NONE;
  if (r->ollie_max_pop > 0.0f && sk->air_pop > r->ollie_max_pop)
    return BAIL_OLLIE;
  return happens(sk, 1.0f - r->ollie_chance) ? BAIL_LUCK : BAIL_NONE;
}

static void bal_start(skater_t *sk) {
  balance_t *b = &sk->bal;
  float side = rng_signed(sk) < 0.0f ? -1.0f : 1.0f;
  b->x = side * BAL_START;
  b->v = side * BAL_START_V;
  b->t = 0.0f;
  b->wobble = rng_signed(sk);
  b->wobble_t = BAL_WOBBLE_PERIOD;
}

/* One tick of the balance meter; steer is +1 LEFT / -1 RIGHT. True when it
 * fails. */
static bool bal_step(skater_t *sk, float steer) {
  const float dt = TICK_DT;
  balance_t *b = &sk->bal;
  b->t += dt;
  b->wobble_t -= dt;
  if (b->wobble_t <= 0.0f) {
    b->wobble = rng_signed(sk);
    b->wobble_t += BAL_WOBBLE_PERIOD;
  }
  float acc = (BAL_TIP + BAL_TIP_GROW * b->t) * b->x +
              BAL_WOBBLE * (1.0f + BAL_WOBBLE_GROW * b->t) * b->wobble -
              BAL_STEER * steer;
  b->v += acc * dt;
  b->v -= b->v * BAL_DAMP * dt;
  b->x += b->v * dt;
  if (b->x >= 1.0f || b->x <= -1.0f) {
    b->x = clampf(b->x, -1.0f, 1.0f);
    return true;
  }
  return false;
}

/* Walls for the board at p (velocity v). True for a head-on crash. */
static bool hit_walls(skater_t *sk, vec3_t *p, vec3_t *v) {
  vec3_t before = *v;
  if (!park_walls(p, v, BOARD_RADIUS, WALL_BOUNCE)) return false;
  sk->wall_hits++;
  float into = v3_length(v3_sub(*v, before)) / (1.0f + WALL_BOUNCE);
  return into >= WALL_BAIL_SPEED &&
         into >= WALL_BAIL_HEAD_ON * v3_length(before);
}

/* Horizontal unit direction of v, or of `fallback` if v is (nearly)
 * vertical. */
static vec3_t flat_dir(vec3_t v, vec3_t fallback) {
  const vec3_t up = {0.0f, 1.0f, 0.0f};
  return ortho_dir(up, v, fallback, v3(0.0f, 0.0f, -1.0f));
}

/* Off the board: the rider tumbles on from pos with BAIL_KEEP of vel, and
 * the board flies off. */
static void start_bail(skater_t *sk, bail_reason_t why) {
  const vec3_t up = {0.0f, 1.0f, 0.0f};
  vec3_t dir = flat_dir(sk->vel, sk->fwd);
  vec3_t side = v3_cross(up, dir);
  float scatter = rng_signed(sk);
  sk->bails++;
  sk->bail_reason = why;
  sk->bail_t = 0.0f;
  sk->grind = -1;
  sk->lip_id = 0;
  sk->manual = 0;
  sk->push_t = -1.0f;
  sk->grounded = false;
  sk->air_time = 0.0f;
  sk->body_flip = sk->body_flip_to = 0.0f;
  sk->pump_ref_t = -1.0f;
  sk->sleep_t = 0.0f;
  sk->aura_t = 0.0f;
  sk->climbing = false;
  /* The board: from where it is, up and off to a random side, spinning
   * about its long axis and up. */
  sk->board_pos = v3_add(sk->pos, v3_scale(sk->up, 0.06f));
  const float drama = sk->rider.bail_drama;
  sk->board_vel = v3_add(
      v3_add(v3_scale(sk->vel, 0.8f), v3_scale(up, BAIL_BOARD_UP * drama)),
      v3_scale(side,
               BAIL_BOARD_SIDE * drama * (scatter < 0.0f ? -1.0f : 1.0f)));
  sk->board_fwd = sk->fwd;
  sk->board_up = sk->up;
  sk->board_spin = v3_add(v3_scale(sk->fwd, 9.0f * scatter + 3.0f),
                          v3_scale(sk->up, 4.0f));
  /* The rider: upright, rolling over forward along the motion. */
  sk->vel = v3_scale(sk->vel, BAIL_KEEP);
  if (drama > 1.0f) /* thrown up off the board */
    sk->vel.y += BAIL_DRAMA_HOP * (drama - 1.0f);
  sk->fwd = flat_dir(sk->fwd, dir);
  sk->up = up;
  sk->bail_axis = v3_normalize(v3_cross(up, dir));
  sk->tumble = 0.0f;
  sk->lean = 0.0f;
}

/* CRASHOUT (QUIRK_EV_CRASHOUT): a bail where the rider stops dead,
 * standing, and throws the board ahead, high and spinning. */
static void start_crashout(skater_t *sk) {
  const vec3_t up = {0.0f, 1.0f, 0.0f};
  vec3_t dir = flat_dir(sk->fakie ? v3_scale(sk->fwd, -1.0f) : sk->fwd,
                        sk->vel);
  start_bail(sk, BAIL_CRASHOUT);
  sk->vel = v3(0.0f, 0.0f, 0.0f);
  sk->board_pos = v3_add(sk->pos, v3_scale(up, 1.2f)); /* from the hands */
  sk->board_vel = v3_add(v3_scale(dir, CRASHOUT_THROW),
                         v3_scale(up, CRASHOUT_THROW_UP));
  sk->board_spin = v3_add(v3_scale(sk->board_fwd, CRASHOUT_SPIN),
                          v3_scale(up, 0.4f * CRASHOUT_SPIN));
}

/* A loose point (the tumbling rider, or the board's centre held `lift`
 * above what it rests on) under gravity: walls, then the shallowest surface
 * it went into, bouncing `bounce` of the speed into it and sliding with
 * `friction` m/s^2. True if it touched a surface. */
static bool loose_step(vec3_t *p, vec3_t *v, float lift, float bounce,
                       float friction) {
  const float dt = TICK_DT;
  *v = v3_add(*v, v3_scale(k_gravity, dt));
  vec3_t q = v3_add(*p, v3_scale(*v, dt));
  park_walls(&q, v, 0.2f, WALL_BOUNCE);
  park_hit_t best = {0};
  bool found = false;
  park_hit_t hits[PARK_MAX_HITS];
  int n = park_surfaces(q, hits, PARK_MAX_HITS);
  for (int i = 0; i < n; i++) {
    park_hit_t h = hits[i];
    float d = h.dist - lift;
    if (d >= 0.0f || d < -0.4f) continue;
    if (!found || h.dist > best.dist) {
      best = h;
      found = true;
    }
  }
  if (found) {
    vec3_t n = best.normal;
    q = v3_add(best.point, v3_scale(n, lift));
    float vn = v3_dot(*v, n);
    if (vn < 0.0f)
      *v = v3_sub(*v, v3_scale(n, vn * (vn < -1.0f ? 1.0f + bounce : 1.0f)));
    vec3_t vt = tangent(*v, n);
    float st = v3_length(vt), f = friction * dt;
    *v = v3_add(v3_scale(n, v3_dot(*v, n)),
                st > f ? v3_scale(vt, (st - f) / st) : v3(0.0f, 0.0f, 0.0f));
  }
  *p = q;
  return found;
}

static void bail_step(skater_t *sk) {
  const float dt = TICK_DT;
  sk->bail_t += dt;
  const bool crashout = sk->bail_reason == BAIL_CRASHOUT;
  loose_step(&sk->pos, &sk->vel, 0.0f, 0.0f,
             BAIL_FRICTION / sk->rider.bail_slide);
  /* Roll over at the sliding speed; once slow, settle lying flat (a
   * quarter turn, or three, ... : the nearest). A crashout stands. */
  float speed = v3_length(sk->vel);
  if (crashout) {
    /* standing where he stopped: no roll */
  } else if (speed > 1.0f) {
    const float drama = sk->rider.bail_drama;
    float rate = speed / BAIL_ROLL_RADIUS * drama, cap = 12.0f * drama;
    sk->tumble += (rate < cap ? rate : cap) * dt;
  } else {
    /* (tumble only grows from 0, so this rounds a value >= 0) */
    float k = (float)(int)((sk->tumble - 0.5f * M_PI_F) / M_PI_F + 0.5f);
    float target = 0.5f * M_PI_F + k * M_PI_F;
    if (target < sk->tumble - 0.01f) target += M_PI_F; /* only forward */
    sk->tumble += (target - sk->tumble) * lag_k(0.08f);
  }

  /* The board. */
  bool down = loose_step(&sk->board_pos, &sk->board_vel, 0.06f,
                         BAIL_BOARD_BOUNCE, BAIL_FRICTION);
  float spin = v3_length(sk->board_spin);
  if (spin > 1e-4f) {
    vec3_t axis = v3_scale(sk->board_spin, 1.0f / spin);
    sk->board_fwd = v3_normalize(v3_rotate(sk->board_fwd, axis, spin * dt));
    sk->board_up = v3_normalize(v3_rotate(sk->board_up, axis, spin * dt));
  }
  if (down) {
    /* On the ground: the spin dies away and it falls flat, wheels down or
     * up, whichever is nearer. */
    sk->board_spin = v3_scale(sk->board_spin, 0.85f);
    vec3_t up = v3(0.0f, sk->board_up.y < 0.0f ? -1.0f : 1.0f, 0.0f);
    sk->board_up = v3_normalize(v3_lerp(sk->board_up, up, lag_k(0.06f)));
    sk->board_fwd = ortho_dir(sk->board_up, sk->board_fwd,
                              v3(0.0f, 0.0f, -1.0f), v3(1.0f, 0.0f, 0.0f));
  }
  /* Over after BAIL_TIME; a long slide (bail_slide > 1) gets up to
   * bail_slide times that to come to a stop. */
  bool over = crashout ? sk->bail_t >= CRASHOUT_TIME
                       : sk->bail_t >= BAIL_TIME &&
                             (speed < 0.5f ||
                              sk->bail_t >= BAIL_TIME * sk->rider.bail_slide);
  if (over) skater_respawn(sk);
}

/* In the air: lock onto the best grind segment for the board at p moving
 * at v, if one is in all the windows (tuning.h, "Grinds"). Returns the
 * segment, or -1. */
static int find_grind(const skater_t *sk, vec3_t p, vec3_t v) {
  if (v.y > GRIND_SNAP_VY) return -1;
  const float min_cos = m_cosf(GRIND_MAX_APPROACH);
  float hs = m_sqrtf(v.x * v.x + v.z * v.z);
  int best = -1;
  float best_d = 0.0f;
  const uint16_t *near;
  int n_near = park_segs_near(p, &near);
  for (int k = 0; k < n_near; k++) {
    int i = near[k];
    park_seg_t seg = park_seg(i);
    const park_seg_t *g = &seg;
    if (g->flags & SEG_LIP) continue;
    if (i == sk->relock_seg && sk->relock_t > 0.0f) continue;
    vec3_t d = v3_sub(g->b, g->a);
    float len = v3_length(d);
    vec3_t u = v3_scale(d, 1.0f / len);
    float t = v3_dot(v3_sub(p, g->a), u);
    if (t < GRIND_END_MARGIN || t > len - GRIND_END_MARGIN) continue;
    vec3_t c = v3_add(g->a, v3_scale(u, t));
    float h = p.y - c.y;
    if (h < -GRIND_SNAP_BELOW || h > GRIND_SNAP_ABOVE) continue;
    float dx = p.x - c.x, dz = p.z - c.z;
    float dist = m_sqrtf(dx * dx + dz * dz);
    if (dist > GRIND_SNAP_DIST) continue;
    float along = v3_dot(v, u);
    if (along < 0.0f) along = -along;
    if (along < GRIND_MIN_SPEED || along < min_cos * hs) continue;
    if (best < 0 || dist < best_d) {
      best = i;
      best_d = dist;
    }
  }
  return best;
}

/* Locks onto segment i: on its line, moving along it at the speed the
 * board had along it, the board squared up to it (along or across). */
static void lock_grind(skater_t *sk, int i, vec3_t p, vec3_t v) {
  const vec3_t up = {0.0f, 1.0f, 0.0f};
  park_seg_t seg = park_seg(i);
  const park_seg_t *g = &seg;
  vec3_t u = v3_normalize(v3_sub(g->b, g->a));
  vec3_t c = v3_add(g->a, v3_scale(u, v3_dot(v3_sub(p, g->a), u)));
  vec3_t across = v3_normalize(v3_cross(up, u));
  float side = v3_dot(v3_sub(p, c), across);
  vec3_t f = flat_dir(sk->fwd, u);
  float fu = v3_dot(f, u);
  sk->grind_perp = fu * fu < 0.5f; /* more than 45 degrees off */
  if (sk->grind_perp)
    f = v3_scale(across, v3_dot(f, across) < 0.0f ? -1.0f : 1.0f);
  else
    f = v3_scale(u, fu < 0.0f ? -1.0f : 1.0f);
  float s = v3_dot(v, u);
  sk->grind = i;
  sk->lip_id = 0;
  sk->grind_side = side < 0.0f ? -1.0f : 1.0f;
  sk->pos = c;
  sk->vel = v3_scale(u, s);
  sk->up = up;
  sk->fwd = f;
  if (!sk->grind_perp) sk->fakie = v3_dot(f, sk->vel) < 0.0f;
  sk->grounded = false;
  sk->air_time = 0.0f;
  sk->grinds++;
  bal_start(sk);
}

/* Off the segment, into the air: popping (pop > 0), rolling off an end,
 * or dropping off to the side (side > 0). */
static void leave_grind(skater_t *sk, float pop, bool to_side) {
  const vec3_t up = {0.0f, 1.0f, 0.0f};
  park_seg_t seg = park_seg(sk->grind);
  const park_seg_t *g = &seg;
  vec3_t u = v3_normalize(v3_sub(g->b, g->a));
  vec3_t across = v3_normalize(v3_cross(up, u));
  if (pop > 0.0f) {
    sk->vel = v3_add(sk->vel, v3_scale(up, pop));
    sk->pops++;
  }
  if (to_side)
    sk->vel = v3_add(sk->vel,
                     v3_scale(across, sk->grind_side * GRIND_EXIT_SIDE));
  sk->relock_seg = sk->grind;
  sk->relock_t = GRIND_RELOCK_TIME;
  sk->flow = false;
  sk->grind = -1;
  sk->grounded = false;
  sk->air_time = 0.0f;
  sk->takeoff_speed = v3_length(sk->vel);
  air_begin(sk);
  sk->air_pop = pop;
}

static void grind_step(skater_t *sk, skater_input_t in, float steer) {
  const float dt = TICK_DT;
  park_seg_t seg = park_seg(sk->grind);
  const park_seg_t *g = &seg;
  vec3_t d = v3_sub(g->b, g->a);
  float len = v3_length(d);
  vec3_t u = v3_scale(d, 1.0f / len);
  /* Speed along it: gravity along a slope, then grinding friction and
   * drag. */
  float s = v3_dot(sk->vel, u) + v3_dot(k_gravity, u) * dt;
  float f = (GRIND_FRICTION + AIR_DRAG * s * s) * dt;
  s = s > 0.0f ? (s > f ? s - f : 0.0f) : (s < -f ? s + f : 0.0f);
  float t = v3_dot(v3_sub(sk->pos, g->a), u) + s * dt;
  sk->pos = v3_add(g->a, v3_scale(u, t));
  sk->vel = v3_scale(u, s);
  if (bal_step(sk, steer)) {
    start_bail(sk, BAIL_BALANCE);
    return;
  }
  if (in.pop > 0.0f)
    leave_grind(sk, in.pop, true);
  else if (t < 0.0f || t > len)
    leave_grind(sk, 0.0f, false);
  else if (s < GRIND_STALL_SPEED && s > -GRIND_STALL_SPEED)
    leave_grind(sk, 0.0f, true);
}

static void ground_step(skater_t *sk, skater_input_t in, float steer) {
  const float dt = TICK_DT;
  vec3_t n = sk->up, v = sk->vel;
  const float y_was = sk->pos.y, vy_was = sk->vel.y;
  float speed = v3_length(v);

  /* Manual: start or end it as asked. On it, LEFT/RIGHT balance (no
   * carving) and there's no pushing or braking. */
  /* The pump key (on a wall, or still held from a pump) starts no
   * manual. */
  if (in.manual && !sk->manual && in.pop <= 0.0f &&
      !(in.pump && (is_wall(sk->surface) || sk->pump_run))) {
    sk->manual = in.manual;
    bal_start(sk);
  }
  if (!in.manual) sk->manual = 0;
  if (sk->manual) {
    if (bal_step(sk, steer)) {
      start_bail(sk, BAIL_BALANCE);
      return;
    }
    steer = 0.0f;
    in.push = false;
    in.brake = false;
  }

  /* Turn the board. The velocity is left alone: the wheels deal with it
   * below. */
  if (steer != 0.0f) sk->slide_dir = steer;
  /* Powerslide pivot rate: needs speed, and slows as the board gets across
   * the motion (the wheels scrubbing sideways resist). */
  float pivot = CARVE_RATE + (SLIDE_PIVOT_RATE - CARVE_RATE) *
                                 clampf(speed / SLIDE_PIVOT_FULL_SPEED,
                                        0.0f, 1.0f);
  if (speed > FAKIE_MIN_SPEED) {
    float across = v3_length(v3_cross(sk->fwd, v)) / speed; /* |sin| */
    pivot *= 1.0f - SLIDE_PIVOT_RESIST * across;
  }
  if (in.brake && steer != 0.0f) {
    vec3_t f = v3_rotate(sk->fwd, n, steer * pivot * dt);
    if (speed > FAKIE_MIN_SPEED) {
      /* Never past square across the motion: the leading end (the nose,
       * or the tail if fakie) may not turn to point backwards. */
      vec3_t dir = v3_scale(v, 1.0f / speed);
      vec3_t lead = sk->fakie ? v3_scale(f, -1.0f) : f;
      if (v3_dot(lead, dir) < 0.0f) {
        vec3_t side = v3_cross(n, dir);
        f = v3_scale(side, v3_dot(f, side) < 0.0f ? -1.0f : 1.0f);
      }
    }
    sk->fwd = f;
  } else if (in.brake && speed > FAKIE_MIN_SPEED) {
    /* Pivot toward 90 degrees across the motion, on whichever side the
     * board is already turned (slide_dir if it's still in line). */
    vec3_t dir = v3_scale(v, 1.0f / speed);
    vec3_t side = v3_cross(n, dir); /* left of the motion */
    float s = v3_dot(sk->fwd, side);
    float end = v3_dot(sk->fwd, dir) < 0.0f ? -1.0f : 1.0f; /* tail first */
    float want = (s > 0.17f || s < -0.17f) ? (s > 0.0f ? 1.0f : -1.0f)
                                           : sk->slide_dir * end;
    vec3_t target = v3_scale(side, want);
    float a = angle_about(sk->fwd, target, n);
    float step = pivot * dt;
    sk->fwd = v3_rotate(sk->fwd, n, clampf(a, -step, step));
  } else if (steer != 0.0f) {
    float t = clampf(speed / CARVE_FAST_SPEED, 0.0f, 1.0f);
    float rate = (CARVE_RATE + (CARVE_RATE_FAST - CARVE_RATE) * t) *
                 sk->rider.carve;
    sk->fwd = v3_rotate(sk->fwd, n, steer * rate * dt);
  }
  sk->fwd = ortho_dir(n, sk->fwd, v, sk->fwd);

  /* Gravity along the surface (the normal force cancels the rest). */
  v = v3_add(v, v3_scale(tangent(k_gravity, n), dt));

  /* Push: a cycle starts when the last one is over; the speed comes during
   * its kick, along the board the way it's rolling (nose first, or tail
   * first if fakie). */
  if (in.push && !in.brake && sk->push_t < 0.0f && n.y >= PUSH_MIN_UP) {
    sk->push_t = 0.0f;
    sk->pushes++;
  }
  if (in.brake) sk->push_t = -1.0f; /* sliding cancels a push */
  vec3_t roll_dir = sk->fakie ? v3_scale(sk->fwd, -1.0f) : sk->fwd;
  bool kicking = sk->push_t >= PUSH_STEP_TIME &&
                 sk->push_t < PUSH_STEP_TIME + PUSH_TIME - 1e-4f;
  /* The first kick since the (re)spawn: a rider who can't push may fall
   * off; one that stands counts towards proving him. */
  bool push_fall = false;
  if (kicking && sk->push_t < PUSH_STEP_TIME + dt && !sk->push_proven &&
      sk->rider.push_bail > 0.0f) {
    push_fall = happens(sk, sk->rider.push_bail);
    if (!push_fall) proved(sk, true);
  }
  if (sk->push_t >= 0.0f) {
    sk->push_t += dt;
    if (sk->push_t >= PUSH_CYCLE - 1e-4f) sk->push_t = -1.0f;
  }
  if (kicking) {
    const float top = PUSH_MAX_SPEED * sk->rider.push_speed;
    float along = v3_dot(v, roll_dir);
    if (along < top) {
      float dv = PUSH_ACCEL * dt;
      if (dv > top - along) dv = top - along;
      v = v3_add(v, v3_scale(roll_dir, dv));
    }
  }

  /* Wheels: split the velocity into rolling (along the board) and slipping
   * (across it). Rolling keeps going either way, less rolling resistance
   * and drag. Rolling normally, grip scrubs the slip off at a limited rate
   * (so the motion swings toward the board: carving). Powersliding, the
   * wheels skid: SLIDE_GRIP, scaled by how far across the board is, slows
   * the whole velocity along its own direction, so the slide holds its
   * line instead of curling round after the board. */
  /* On a pipe or a loop, how hard the surface presses on the wheels:
   * the grip (up to its usual, from TUBE_GRIP_FULL g) and the rolling
   * resistance (TUBE_ROLL_PER_G per g) go with it: at the top of a
   * slow carve there's little holding the line, at the bottom of a loop
   * the wheels drag. */
  const float load = tube_load(sk->surface, sk->pos, n, v);
  float along = v3_dot(v, sk->fwd);
  vec3_t slip = v3_sub(v, v3_scale(sk->fwd, along));
  float slip_speed = v3_length(slip);
  speed = v3_length(v);
  if (in.brake) {
    float across = speed > 1e-6f ? slip_speed / speed : 0.0f;
    float dv = SLIDE_GRIP * across * dt;
    float k = speed > dv ? (speed - dv) / speed : 0.0f;
    along *= k;
    slip = v3_scale(slip, k);
  } else {
    float grip = GRIP * dt;
    if (load != 1.0f) grip *= clampf(load / TUBE_GRIP_FULL, 0.0f, 1.0f);
    slip = slip_speed > grip
               ? v3_scale(slip, (slip_speed - grip) / slip_speed)
               : v3(0.0f, 0.0f, 0.0f);
  }
  float roll = ROLL_DECEL * dt;
  if (load != 1.0f) roll = ROLL_DECEL * TUBE_ROLL_PER_G * load * dt;
  float abs_along = along < 0.0f ? -along : along;
  abs_along = abs_along > roll ? abs_along - roll : 0.0f;
  along = along < 0.0f ? -abs_along : abs_along;
  v = v3_add(v3_scale(sk->fwd, along), slip);
  float drag = 1.0f - AIR_DRAG * speed * dt;
  v = v3_scale(v, drag > 0.0f ? drag : 0.0f);
  if (v3_length(v) < STOP_SPEED && !kicking && n.y > 0.99f)
    v = v3(0.0f, 0.0f, 0.0f);
  sk->slip = v3_length(slip);
  if (along > FAKIE_MIN_SPEED) sk->fakie = false;
  if (along < -FAKIE_MIN_SPEED) sk->fakie = true;

  /* Pop: straight up off the surface, and into the air. Near the top of
   * a vertical wall, going up, it pops along the motion instead: an ollie
   * at the lip goes higher. */
  bool pop = in.pop > 0.0f;
  if (v.y < 0.0f || n.y > 0.9f) sk->lip_popped = false;
  const surf_kind_t kind_was = park_surface_kind(sk->surface);
  bool lip_pop = pop && !sk->lip_popped && n.y < LIP_POP_MAX_UP &&
                 n.y > -LIP_POP_MAX_UP && v.y > 0.5f &&
                 kind_was != SURFK_PIPE && kind_was != SURFK_LOOP;
  if (lip_pop) sk->lip_popped = true;
  if (pop) {
    if (lip_pop)
      v = v3_add(v, v3_scale(v, in.pop * LIP_POP_SCALE / v3_length(v)));
    else
      v = v3_add(v, v3_scale(n, in.pop));
    sk->pops++;
  }

  /* Move, then walls, then back onto the surface. */
  vec3_t p = v3_add(sk->pos, v3_scale(v, dt));
  bool crash = hit_walls(sk, &p, &v);
  bool shaky = false; /* a transition roll failed (rider_t.trans_bail) */
  park_hit_t h;
  bool on = !pop && find_ground(p, n, sk->surface, &h);
  if (on && !surface_holds(&h, v)) on = false;
  if (on) {
    /* Follow the surface: velocity turned into its plane, speed kept. */
    float sp = v3_length(v);
    v = with_speed(tangent(v, h.normal), sp);
    /* A loop: its band twists sideways as it goes round (the way out
     * beside the way in), like a helix. The rider's sideways speed
     * against that twist is kept as it was (no force acts along the
     * loop's axis): rolling in straight, the rider follows the band
     * round and rolls out straight; in at an angle (or steered on it),
     * they drift across it by as much, and off its edge if far enough.
     * Coming in, that speed is the sideways speed on the lane; going out
     * onto the exit lane, it's what's left of it. The board turns with
     * the twist. */
    vec3_t lax, lar, lax0, lar0;
    float pitch, off, pitch0, off0;
    const bool on_loop = park_loop_lane(h.id, h.point, &lax, &lar, &pitch, &off);
    const bool was_loop =
        park_loop_lane(sk->surface, sk->pos, &lax0, &lar0, &pitch0, &off0);
    if (on_loop || was_loop) {
      const vec3_t ax = on_loop ? lax : lax0;
      const float u = was_loop ? v3_dot(sk->vel, lax0) -
                                     pitch0 * v3_dot(sk->vel, lar0)
                               : v3_dot(sk->vel, lax);
      const float want = on_loop ? pitch * v3_dot(v, lar) + u : u;
      const vec3_t vb = v;
      v = v3_add(v, v3_scale(ax, want - v3_dot(v, ax)));
      v = with_speed(tangent(v, h.normal), sp);
      if (sp > FAKIE_MIN_SPEED)
        sk->fwd = v3_rotate(sk->fwd, h.normal, angle_about(vb, v, h.normal));
    }
    /* A bent tube: the board turns with the bend as it goes along it
     * (the rider carves round; going straight on, they'd climb the
     * outside wall and over the top). */
    float tk;
    vec3_t tt;
    if (park_tube_turn(h.id, h.point, &tk, &tt)) {
      const vec3_t yax = v3(0.0f, 1.0f, 0.0f);
      if (tk != 0.0f) {
        const float a = tk * v3_dot(v, tt) * TICK_DT * TUBE_FOLLOW;
        v = with_speed(tangent(v3_rotate(v, yax, a), h.normal), sp);
        sk->fwd = v3_rotate(sk->fwd, yax, a);
      }
      /* Not steering: the swing across the tube dies away (the rider
       * holds the line down the middle). */
      /* Not steering in a bend: the rider makes for the bottom of the
       * tube (as one holds the line down the middle): the motion across
       * it eases toward the way back down, the board turned with it.
       * (Not on the straights: a carve up the wall stays free.) */
      vec3_t ap, ad;
      if (tk != 0.0f && steer == 0.0f && sp > FAKIE_MIN_SPEED &&
          park_pipe_axis(h.id, h.point, &ap, &ad)) {
        const vec3_t dn = v3_normalize(v3_add(v3(0.0f, -1.0f, 0.0f), v3_scale(ad, ad.y)));
        const float r = v3_length(v3_sub(h.point, ap));
        const vec3_t to_bot = tangent(v3_sub(v3_add(ap, v3_scale(dn, r)), h.point), h.normal);
        const vec3_t across = v3_sub(v, v3_scale(ad, v3_dot(v, ad)));
        const vec3_t want = v3_sub(v3_scale(to_bot, 1.0f / TUBE_SETTLE), across);
        const vec3_t vb = v;
        v = with_speed(tangent(v3_add(v, v3_scale(want, TICK_DT / TUBE_SETTLE)), h.normal), sp);
        sk->fwd = v3_rotate(sk->fwd, h.normal, angle_about(vb, v, h.normal));
      }
    }
    sk->pos = h.point;
    sk->vel = v;
    sk->up = h.normal;
    sk->fwd = ortho_dir(h.normal, sk->fwd, v, n);
    sk->surface = h.id;
    /* Riding up a wall: once a climb, roll the rider's trans_bail. */
    if (sk->rider.trans_bail > 0.0f) {
      surf_kind_t k = park_surface_kind(h.id);
      if ((k != SURFK_TRANS && k != SURFK_VERT) || sk->vel.y < 0.0f) {
        sk->climbing = false;
      } else if (!sk->climbing && sk->vel.y > QUIRK_CLIMB_VY) {
        sk->climbing = true;
        shaky = happens(sk, sk->rider.trans_bail);
      }
    }
    /* Auto-pump: through a pass the energy is held (no friction
     * losses); braking ends that, and so does a pipe or a loop (their
     * friction is real). */
    if (in.brake || park_surface_kind(h.id) == SURFK_PIPE ||
        park_surface_kind(h.id) == SURFK_LOOP)
      sk->pump_ref_t = -1.0f;
    if (sk->pump_ref_t >= 0.0f) {
      float ke = sk->pump_ref_e - GRAVITY * h.point.y;
      if (ke > 0.0f && 0.5f * sp * sp < ke && sp > 0.1f)
        sk->vel = with_speed(v, m_sqrtf(2.0f * ke));
    }
    pump_ground(sk, &in, vy_was, h.point.y - y_was);
  } else if (!pop && v3_length(v) < DROP_IN_MAX_SPEED &&
             park_drop_in(sk->surface, p, &h)) {
    /* Dropping in: onto the wall just below the coping, the speed turned
     * down the face (what's along the coping stays along it). */
    const vec3_t up = {0.0f, 1.0f, 0.0f};
    vec3_t along = v3_cross(h.normal, up);
    float al = v3_length(along);
    along = al > 1e-4f ? v3_scale(along, 1.0f / al) : v3(1.0f, 0.0f, 0.0f);
    vec3_t down = tangent(v3(0.0f, -1.0f, 0.0f), h.normal);
    down = v3_normalize(down);
    float sp = v3_length(v), va = v3_dot(v, along);
    float vd = m_sqrtf(sp * sp - va * va > 0.0f ? sp * sp - va * va : 0.0f);
    v = v3_add(v3_scale(along, va), v3_scale(down, vd));
    sk->pos = h.point;
    sk->vel = v;
    sk->up = h.normal;
    sk->fwd = ortho_dir(h.normal, sk->fakie ? v3_scale(v, -1.0f) : v,
                        sk->fwd, down);
    sk->surface = h.id;
    /* the auto-pump's reference: a pass is measured from here */
    sk->pump_ref_e = energy(v3_length(v), h.point.y);
    sk->pump_ref_t = 0.0f;
    pass_begin(sk, in.pump ? pump_timing(sk->pump_hold_t, PUMP_SWEET) : -1.0f);
    shaky = happens(sk, sk->rider.trans_bail);
  } else {
    /* Popped, or nothing in reach: airborne, as we are. */
    sk->lip_id = 0;
    if (sk->pass == 1) sk->pass = 0;
    air_begin(sk);
    if ((!pop || lip_pop) && park_lip_assist(sk->surface, &p, &v)) {
      sk->lip_id = sk->surface;
      sk->reentry = true;
    }
    sk->flow = n.y > FLOW_MIN_UP && n.y < FLOW_MAX_UP;
    sk->pos = p;
    sk->vel = v;
    sk->grounded = false;
    sk->air_time = 0.0f;
    sk->push_t = -1.0f;
    sk->manual = 0;
    sk->takeoff_speed = v3_length(v);
    if (pop) sk->air_pop = in.pop;
  }
  if (crash) start_bail(sk, BAIL_WALL);
  else if (shaky) start_bail(sk, BAIL_SHAKY);
  else if (push_fall && sk->grounded) start_bail(sk, BAIL_PUSH);
}

/* The surface below p (the highest one under it), if any within reach. */
static bool surface_below(vec3_t p, park_hit_t *out) {
  park_hit_t hits[PARK_MAX_HITS];
  int n = park_surfaces(p, hits, PARK_MAX_HITS);
  bool found = false;
  for (int i = 0; i < n; i++) {
    if (hits[i].dist < -0.2f || hits[i].normal.y < 0.3f) continue;
    if (!found || hits[i].dist < out->dist) {
      *out = hits[i];
      found = true;
    }
  }
  return found;
}

/* Turns the board (up and nose together) a step toward having up along
 * the unit target, easing over lag. */
static void ease_up(skater_t *sk, vec3_t target, float lag) {
  vec3_t axis = v3_cross(sk->up, target);
  float s = v3_length(axis), c = v3_dot(sk->up, target);
  if (s < 1e-5f) return;
  float angle = m_atan2f(s, c) * (TICK_DT / (lag + TICK_DT));
  axis = v3_scale(axis, 1.0f / s);
  sk->up = v3_normalize(v3_rotate(sk->up, axis, angle));
  sk->fwd = ortho_dir(sk->up, v3_rotate(sk->fwd, axis, angle), sk->fwd,
                      sk->vel);
}

/* A flowing air (tuning.h, FLOW_*): turns the board a step toward lining
 * up with the trajectory, or with the surface it's about to land on. */
static void flow_step(skater_t *sk) {
  const vec3_t up = {0.0f, 1.0f, 0.0f};
  float speed = v3_length(sk->vel);
  if (speed < 1.0f) return;
  vec3_t dir = v3_scale(sk->vel, 1.0f / speed);
  vec3_t target = v3_sub(up, v3_scale(dir, dir.y)); /* up, square to v */
  float tl = v3_length(target);
  if (tl < 0.2f) return; /* going (nearly) straight up or down */
  target = v3_scale(target, 1.0f / tl);
  vec3_t ahead = v3_add(sk->pos, v3(sk->vel.x * FLOW_PROBE_TIME, 0.0f,
                                    sk->vel.z * FLOW_PROBE_TIME));
  park_hit_t h = {0};
  if (surface_below(ahead, &h) && h.dist < FLOW_ALIGN_HEIGHT)
    target = h.normal;
  ease_up(sk, target, FLOW_LAG);
}

/* Airing out (tuning.h, AIR_OUT_*): the re-entry helper off, a push
 * toward the deck (away from the wall the board left). */
static void air_out(skater_t *sk) {
  vec3_t d = v3(-sk->up.x, 0.0f, -sk->up.z);
  float l = v3_length(d);
  if (l < 0.2f) return; /* not off a wall */
  /* time until back down at the lip's height: the push puts the board
   * AIR_OUT_DIST past the coping by then */
  float vy = sk->vel.y, rise = sk->pos.y - sk->takeoff_y;
  float disc = vy * vy + 2.0f * GRAVITY * (rise > 0.0f ? rise : 0.0f);
  float t = (vy + m_sqrtf(disc)) / GRAVITY;
  float push = t > 1e-3f ? AIR_OUT_DIST / t : AIR_OUT_PUSH_MAX;
  push = clampf(push, AIR_OUT_PUSH_MIN, AIR_OUT_PUSH_MAX);
  sk->vel = v3_add(sk->vel, v3_scale(d, push / l));
  sk->lip_id = 0;
  sk->aired_out = true;
  sk->reentry = false;
  sk->airs_out++;
}

/* Body flip: up turned about the board's axle axis (its right) by the
 * flip so far, i.e. back by the part still to go (none when it's done). */
static vec3_t flipped_up(const skater_t *sk) {
  float rem = sk->body_flip_to - sk->body_flip;
  if (rem == 0.0f) return sk->up;
  vec3_t right = v3_cross(sk->up, v3_scale(sk->fwd, -1.0f));
  return v3_rotate(sk->up, right, -rem);
}

static void air_step(skater_t *sk, skater_input_t in, float steer) {
  const float dt = TICK_DT;
  if (steer != 0.0f) {
    const float rate = AIR_SPIN_RATE * sk->rider.spin;
    sk->fwd = v3_rotate(sk->fwd, sk->up, steer * rate * dt);
    sk->air_spin += steer * rate * dt;
  }
  if (sk->lip_id && in.air_out && sk->air_time < AIR_OUT_WINDOW)
    air_out(sk);
  if (sk->aired_out)
    ease_up(sk, v3(0.0f, 1.0f, 0.0f), AIR_OUT_LAG);
  else if (sk->flow)
    flow_step(sk);
  /* Body flip: start one (if none is turning); held, add a turn as each
   * one ends, so it keeps going round (no limit); turn toward the end. */
  {
    float rem = sk->body_flip_to - sk->body_flip;
    float step = BODY_FLIP_RATE * dt;
    int dir = in.flip > 0 ? 1 : in.flip < 0 ? -1 : 0;
    bool idle = rem == 0.0f;
    if (dir && (idle || (dir == sk->flip_dir && rem * dir <= step))) {
      if (idle && dir != sk->flip_dir) {
        /* a new flip (not one more turn of the same) */
        sk->flip_seq++;
        sk->flip_turns = 0;
        sk->flip_dir = dir;
      }
      sk->body_flip_to += (float)dir * 2.0f * M_PI_F;
      sk->flip_turns++;
      rem = sk->body_flip_to - sk->body_flip;
    }
    sk->body_flip = rem > step ? sk->body_flip + step
                    : rem < -step ? sk->body_flip - step
                                  : sk->body_flip_to;
  }
  vec3_t v = v3_add(sk->vel, v3_scale(k_gravity, dt));
  vec3_t p = v3_add(sk->pos, v3_scale(v, dt));
  if (sk->lip_id) {
    /* Off a vertical lip: stay over the transition (on a round bowl,
     * turning with it, board and all). */
    float yaw;
    park_lip_guide(sk->lip_id, &p, &v, sk->pos, &yaw);
    if (yaw != 0.0f) {
      const vec3_t up = {0.0f, 1.0f, 0.0f};
      sk->up = v3_rotate(sk->up, up, yaw);
      sk->fwd = v3_rotate(sk->fwd, up, yaw);
    }
    /* Turn the board to come down lined up with the path. */
    vec3_t path = tangent(v, sk->up);
    float pl = v3_length(path);
    if (steer == 0.0f && pl > 0.5f) {
      path = v3_scale(path, 1.0f / pl);
      if (v3_dot(path, sk->fwd) < 0.0f) path = v3_scale(path, -1.0f);
      float a = angle_about(sk->fwd, path, sk->up);
      if (a > LIP_AIR_TURN_MIN || a < -LIP_AIR_TURN_MIN) {
        sk->fwd = v3_rotate(sk->fwd, sk->up, a * lag_k(LIP_AIR_TURN_LAG));
        sk->air_spin += a * lag_k(LIP_AIR_TURN_LAG);
      }
    }
  }
  sk->air_time += dt;
  if (sk->relock_t > 0.0f) sk->relock_t -= dt;

  /* A grind segment in reach: lock on. Like a landing, it's a bail if the
   * board isn't caught or is tilted too far. */
  const float max_tilt = LAND_MAX_TILT * sk->rider.land_limit;
  int seg = find_grind(sk, p, v);
  if (seg >= 0) {
    float cos_tilt = flipped_up(sk).y;
    float rem = sk->body_flip_to - sk->body_flip;
    lock_grind(sk, seg, p, v);
    sk->body_flip = sk->body_flip_to = 0.0f;
    if (in.board_free)
      start_bail(sk, BAIL_LOOSE);
    else if (rem > LAND_FLIP_SLACK || rem < -LAND_FLIP_SLACK)
      start_bail(sk, BAIL_FLIP);
    else if (cos_tilt < m_cosf(max_tilt))
      start_bail(sk, BAIL_TILT);
    else if (happens(sk, 1.0f - sk->rider.grind_chance))
      start_bail(sk, BAIL_LUCK);
    else
      proved(sk, false);
    return;
  }

  park_hit_t h;
  if (find_landing(sk->pos, p, v, &h)) {
    surf_kind_t kind = park_surface_kind(h.id);
    bool reentry = sk->lip_id != 0 && (kind == SURFK_TRANS || kind == SURFK_VERT);
    sk->lip_id = 0;
    sk->land_speed_in = v3_length(v);
    vec3_t vt = tangent(v, h.normal);
    vec3_t up_now = flipped_up(sk);
    float flip_rem = sk->body_flip_to - sk->body_flip;
    if (flip_rem < 0.0f) flip_rem = -flip_rem;
    sk->body_flip = sk->body_flip_to = 0.0f;
    float cos_tilt = v3_dot(up_now, h.normal);
    sk->land_tilt = m_atan2f(v3_length(v3_cross(up_now, h.normal)), cos_tilt);
    sk->land_catch_age = in.board_free ? 0.0f : sk->catch_age;
    /* How far the board's line is off the direction of travel (either end
     * may lead). */
    float vts = v3_length(vt);
    bool yaw_off = false, yaw_sketchy = false;
    if (vts > LAND_YAW_MIN_SPEED) {
      vec3_t f = tangent(sk->fwd, h.normal);
      float fl = v3_length(f);
      float c = fl > 1e-6f ? v3_dot(f, vt) / (fl * vts) : 0.0f;
      c = c < 0.0f ? -c : c;
      yaw_off = c < m_cosf(LAND_MAX_YAW * sk->rider.land_limit);
      yaw_sketchy = c < m_cosf(LAND_CLEAN_YAW);
    }
    bail_reason_t bail = BAIL_NONE;
    if (flip_rem > LAND_FLIP_SLACK)
      bail = BAIL_FLIP;
    else if (cos_tilt < m_cosf(max_tilt))
      bail = BAIL_TILT;
    else if (in.board_free)
      bail = BAIL_LOOSE;
    else if (yaw_off)
      bail = BAIL_YAW;
    else if ((bail = landing_luck(sk, &in)) != BAIL_NONE)
      ;
    else if (reentry && happens(sk, sk->rider.trans_bail))
      bail = BAIL_SHAKY;
    sk->landings++;
    sk->air_time = 0.0f;
    if (bail != BAIL_NONE) {
      sk->land_quality = LAND_BAD;
      sk->land_speed_out = 0.0f;
      sk->pos = h.point;
      sk->vel = vt;
      sk->surface = h.id;
      start_bail(sk, bail);
      return;
    }
    if (in.air_trick || sk->air_pop > 0.0f) proved(sk, false);
    bool sketchy = sk->catch_age < LAND_LATE_CATCH ||
                   cos_tilt < m_cosf(LAND_CLEAN_TILT) || yaw_sketchy ||
                   flip_rem > 0.0f;
    sk->land_quality = sketchy ? LAND_SKETCHY : LAND_CLEAN;
    if (!reentry) sk->pump_ref_t = -1.0f;
    if (reentry) {
      /* Auto-pump (tuning.h): any losses since the last pump back, then
       * a gain for the trick (a loss without one), capped at the top
       * speed. */
      float s_in = vts, sp = vts;
      if (sk->pump_ref_t >= 0.0f) {
        float e = sk->pump_ref_e - GRAVITY * h.point.y;
        if (e > 0.5f * sp * sp) sp = m_sqrtf(2.0f * e);
      }
      float b = -PUMP_PLAIN_LOSS;
      const float q_land = sketchy ? PUMP_SKETCHY_Q : 1.0f;
      if (in.air_score > 0.0f) {
        float sc = in.air_score / PUMP_SCORE_FULL;
        b = q_land * (PUMP_GAIN + PUMP_SCORE_GAIN * (sc < 1.0f ? sc : 1.0f));
      }
      /* Air pump: the pump key pressed just before touchdown, held. */
      float aq = 0.0f;
      if (in.pump && sk->pump_hold_t <= AIR_PUMP_WINDOW)
        aq = 1.0f - (sk->pump_hold_t - AIR_PUMP_SWEET) /
                        (AIR_PUMP_WINDOW - AIR_PUMP_SWEET);
      aq = clampf(aq, 0.0f, 1.0f);
      if (aq > 0.0f) {
        b += q_land * AIR_PUMP_BONUS * aq;
        sk->air_pumps++;
        if (aq >= PUMP_GOOD_Q) {
          sk->pump_q = aq;
          sk->pump_popup_t = PUMP_POPUP_TIME;
        }
      }
      sp *= 1.0f + b;
      const float top = PUMP_TOP_SPEED * sk->rider.pump_speed *
                        (1.0f + AIR_PUMP_CAP_EXTRA * aq);
      float cap = s_in > top ? s_in : top;
      if (sp > cap) sp = cap;
      if (sketchy) sp *= LAND_SKETCHY_KEEP;
      vt = with_speed(vt, sp);
      sk->pump_gain = sp - s_in;
      sk->pump_ref_e = energy(sp, h.point.y);
      sk->pump_ref_t = 0.0f;
      sk->pumps++;
      sk->pump_vis_t = 0.3f;
      /* held on, the air pump carries on down the wall */
      if (vt.y < 0.0f) pass_begin(sk, in.pump ? aq : -1.0f);
    } else if (sketchy) {
      vt = v3_scale(vt, LAND_SKETCHY_KEEP);
    }
    sk->land_speed_out = v3_length(vt);
    sk->fwd = ortho_dir(h.normal, sk->fwd, vt, sk->up);
    sk->up = h.normal;
    sk->pos = h.point;
    sk->vel = vt;
    sk->grounded = true;
    sk->surface = h.id;
    /* Landing holding a manual key: straight into it (not the pump key
     * onto a wall, or pressed as an air pump: that pumps). */
    if (in.manual && !(in.pump && (is_wall(h.id) || sk->pump_late))) {
      sk->manual = in.manual;
      bal_start(sk);
    }
    return;
  }
  bool crash = hit_walls(sk, &p, &v);
  sk->pos = p;
  sk->vel = v;
  if (crash) start_bail(sk, BAIL_WALL);
}

/* The rider's random event (rider_t.event; tuning.h "Quirks"), and
 * asleep: no input. True if it started a bail (the tick is done). */
static bool quirk_step(skater_t *sk, skater_input_t *in) {
  const rider_t *r = &sk->rider;
  const float dt = TICK_DT;
  const skater_input_t none = {0};
  const bool press = in->push && !sk->push_was;
  sk->push_was = in->push;
  sk->spawn_t += dt;
  if (sk->sleep_t > 0.0f) {
    sk->sleep_t -= dt + (press ? SLEEP_MASH : 0.0f);
    if (sk->sleep_t < 0.0f) sk->sleep_t = 0.0f;
    *in = none;
  }
  if (sk->aura_t > 0.0f) { /* the AURA message, fading out */
    sk->aura_t -= dt;
    if (sk->aura_t < 0.0f) sk->aura_t = 0.0f;
  }
  const float speed = v3_length(sk->vel);
  const bool on_ground = sk->grounded && sk->grind < 0 && !sk->manual;
  if (r->event == QUIRK_EV_CRASHOUT || r->event == QUIRK_EV_SLEEP) {
    if (sk->sleep_t <= 0.0f && (speed >= QUIRK_RIDE_SPEED || !sk->grounded)) {
      sk->ride_t += dt;
      if (sk->ride_t >= r->event_every && r->event_every > 0.0f) {
        sk->ride_t -= r->event_every;
        if (happens(sk, r->event_chance)) sk->event_due = true;
      }
    }
    if (sk->event_due && on_ground) {
      if (r->event == QUIRK_EV_CRASHOUT) {
        sk->event_due = false;
        start_crashout(sk);
        return true;
      }
      if (speed >= QUIRK_RIDE_SPEED) {
        sk->event_due = false;
        sk->sleep_t = SLEEP_TIME;
        sk->push_t = -1.0f;
        *in = none;
      }
    }
  } else if (r->event == QUIRK_EV_FALL) {
    if (on_ground && speed >= QUIRK_RIDE_SPEED &&
        sk->spawn_t >= QUIRK_FALL_GRACE) {
      /* A constant chance a tick: on average mean s after the grace. */
      float mean = r->event_every - QUIRK_FALL_GRACE;
      if (mean < dt) mean = dt;
      if (happens(sk, dt / mean)) {
        start_bail(sk, BAIL_FALL);
        return true;
      }
    }
  }
  return false;
}

void skater_step(skater_t *sk, skater_input_t in) {
  if (sk->bail_t >= 0.0f) {
    bail_step(sk);
    return;
  }
  if (quirk_step(sk, &in)) return;
  pump_key(sk, &in);
  if (in.pop > 0.0f && sk->rider.pop_height != 1.0f)
    in.pop *= m_sqrtf(sk->rider.pop_height);
  const uint32_t hits0 = sk->wall_hits;
  float steer = (in.left ? 1.0f : 0.0f) - (in.right ? 1.0f : 0.0f);
  if (sk->pump_ref_t >= 0.0f) {
    sk->pump_ref_t += TICK_DT;
    if (sk->pump_ref_t > PUMP_REF_TIME) sk->pump_ref_t = -1.0f;
  }
  if (sk->pump_vis_t > 0.0f) sk->pump_vis_t -= TICK_DT;
  sk->pumping = sk->pump_vis_t > 0.0f && sk->grounded;
  if (in.board_free)
    sk->catch_age = 0.0f;
  else if (sk->catch_age < CATCH_AGE_MAX)
    sk->catch_age += TICK_DT;
  /* Lean into carves; balancing, lean with the meter (RIGHT pushes it
   * right, and leans the way a right carve does). */
  float lean_target = sk->grounded ? steer : 0.0f;
  if (sk->grind >= 0 || sk->manual) lean_target = clampf(-1.5f * sk->bal.x, -1.0f, 1.0f);
  sk->lean += (lean_target - sk->lean) * lag_k(LEAN_LAG);
  if (sk->grind >= 0) {
    grind_step(sk, in, steer);
  } else if (sk->grounded) {
    ground_step(sk, in, steer);
  } else {
    air_step(sk, in, steer);
  }
  /* Asleep: rolling into anything, or to a stop, bails. */
  if (sk->sleep_t > 0.0f && sk->bail_t < 0.0f &&
      (sk->wall_hits != hits0 ||
       (sk->grounded && v3_length(sk->vel) < SLEEP_STOP_SPEED)))
    start_bail(sk, BAIL_ASLEEP);

  /* Safe spots: rolling normally on flat ground. */
  if (sk->grounded && sk->bail_t < 0.0f && !sk->manual && sk->up.y > 0.99f) {
    sk->safe_t += TICK_DT;
    if (sk->safe_t >= SAFE_SPOT_EVERY) {
      sk->safe_t = 0.0f;
      sk->safe_pos[1] = sk->safe_pos[0];
      sk->safe_dir[1] = sk->safe_dir[0];
      sk->safe_surface[1] = sk->safe_surface[0];
      sk->safe_pos[0] = sk->pos;
      sk->safe_dir[0] = sk->fakie ? v3_scale(sk->fwd, -1.0f) : sk->fwd;
      sk->safe_surface[0] = sk->surface;
    }
  }
}
