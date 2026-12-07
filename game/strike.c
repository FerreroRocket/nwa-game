/* ALI STRIKE (strike.h): the skydiver, its shadow, dust and outline. */
#include "strike.h"

#include <string.h>

#include "characters.h"
#include "decals.h"
#include "meshes.h"
#include "park.h"
#include "render/raster.h"
#include "tuning.h"

/* The outline decal's quad (tools/gen-decals.py OUTLINE_SIZE, OUTLINE_MID):
 * STRIKE_OUTLINE_SIZE m square, its middle STRIKE_OUTLINE_MID up the
 * body from the soles; that point is the spot. */
#define STRIKE_OUTLINE_SIZE 2.2f
#define STRIKE_OUTLINE_MID 1.02f
/* Face down, the skeleton's origin (the soles' level) is this far up:
 * the jumpsuit's front on the ground. */
#define LIE_H 0.13f
/* The shadow: half its size and its strength (0..1), at the start of the
 * fall and at impact. */
#define SHADOW_HALF0 0.3f
#define SHADOW_HALF1 1.0f
#define SHADOW_K0 0.3f
/* Dust: DUST_N puffs for DUST_TIME s, the big ones for DUST_BIG_TIME. */
#define DUST_N 10
#define DUST_TIME 0.8f
#define DUST_BIG_TIME 0.4f
/* Walking: steps a second, the turn from where it got up facing. */
#define WALK_STEP_HZ 1.8f
#define WALK_TURN_TIME 0.3f
/* Walking off: it goes once out of view for good (wider than the screen)
 * after this long. */
#define WALK_GONE_K 1.1f
#define WALK_MIN_TIME 0.6f
/* ... or once this far from the camera (a speck in the fog). */
#define WALK_FAR 30.0f
/* The spot is at least this far (m, across) from the line of sight
 * through the rider and beyond, so the rider doesn't hide the body. */
#define STRIKE_BEHIND_CLEAR 1.8f

static strike_t s;

static const vec3_t k_up = {0.0f, 1.0f, 0.0f};

#define V(x, y, z) {x, y, z}
/* Spread-eagle: upright here (the frame lays it face down), facing +x,
 * legs wide, arms up and out. tools/gen-decals.py outline() draws its
 * silhouette from the same numbers. */
static const pose_t k_star = {
    V(0.0f, 0.92f, 0.0f), 0.0f, 0.0f, 0.0f,
    {V(0.0f, 0.26f, -0.40f), V(0.0f, 0.26f, 0.40f)},
    {V(0.05f, 1.83f, -0.66f), V(0.05f, 1.83f, 0.66f)},
    V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), -1, V(0.0f, 0.0f, 0.0f)};
/* Standing, arms down: walking swings feet and hands about this. */
static const pose_t k_stand = {
    V(0.0f, 0.80f, 0.0f), 0.05f, 0.0f, 0.0f,
    {V(0.0f, 0.06f, -0.11f), V(0.0f, 0.06f, 0.11f)},
    {V(0.02f, 0.72f, -0.30f), V(0.02f, 0.72f, 0.30f)},
    V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), -1, V(0.0f, 0.0f, 0.0f)};

static float absf(float x) { return x < 0.0f ? -x : x; }

/* xorshift32, from the seed only. */
static uint32_t rnd(void) {
  uint32_t x = s.rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return s.rng = x;
}
static float rnd01(void) {
  return (float)(rnd() >> 8) * (1.0f / 16777216.0f);
}

float strike_draw_wait(void) {
  const float a = rnd01(), b = rnd01();
  return STRIKE_EVERY_MIN + (STRIKE_EVERY_MAX - STRIKE_EVERY_MIN) * (a < b ? a : b);
}

void strike_init(uint32_t seed) {
  memset(&s, 0, sizeof s);
  s.rng = 0x9E3779B9u ^ (seed * 0x85EBCA6Bu);
  if (!s.rng) s.rng = 1;
  s.wait = strike_draw_wait();
  s.outline_t = -1.0f;
}

void strike_cancel(void) {
  s.phase = STRIKE_NONE;
  s.t = 0.0f;
}

void strike_clear(void) {
  strike_cancel();
  s.outline_t = -1.0f;
  s.hud_t = s.shake_t = s.gap_popup_t = 0.0f;
  s.over = false;
}

void strike_call(void) {
  s.due = true;
  s.retry = 0.0f;
}

const strike_t *strike_state(void) { return &s; }

/* Heading for a yaw (0 = -z, + turns left). */
static vec3_t heading(float yaw) { return v3(-m_sinf(yaw), 0.0f, -m_cosf(yaw)); }

/* ------------------------------------------------------------- the spot */

/* The flat surface at (x, z), probed from 1 m over y_ref: its height, if
 * the topmost surface there faces straight up and is the ground or a
 * flat top, nothing else covers the point higher up (a rail, a ramp, a
 * roof), and it isn't a hole or in a solid. */
static bool flat_at(float x, float z, float y_ref, float *y) {
  /* inside the world (its bounds are walls: the ground goes on past them) */
  const level_t *lv = park_level();
  if (x < lv->x0 + 0.5f || x > lv->x1 - 0.5f || z < lv->z0 + 0.5f ||
      z > lv->z1 - 0.5f)
    return false;
  const vec3_t p = v3(x, y_ref + 1.0f, z);
  if (park_in_hole(p)) return false;
  vec3_t q = p, v = v3(0.0f, 0.0f, 0.0f);
  if (park_walls(&q, &v, 0.25f, 0.0f)) return false;
  park_hit_t h[PARK_MAX_HITS];
  const int n = park_surfaces(p, h, PARK_MAX_HITS);
  int top = -1;
  for (int i = 0; i < n; i++)
    if (top < 0 || h[i].point.y > h[top].point.y) top = i;
  if (top < 0 || h[top].normal.y < 0.99f) return false;
  const surf_kind_t k = park_surface_kind(h[top].id);
  if (k != SURFK_GROUND && k != SURFK_FLAT) return false;
  *y = h[top].point.y;
  return true;
}

/* Room for a body lying any way round c: flat at the rider's level all
 * over STRIKE_FLAT_R (two rings of samples, the same height everywhere)
 * and nothing standing within reach above it (poles, posts). */
static bool spot_flat(vec3_t c, float y_ref, float *y) {
  float y0;
  if (!flat_at(c.x, c.z, y_ref, &y0) || absf(y0 - y_ref) > 0.3f) return false;
  for (int ring = 1; ring <= 2; ring++) {
    const float r = STRIKE_FLAT_R * 0.5f * (float)ring;
    for (int k = 0; k < 8; k++) {
      const float a = (float)k * (M_PI_F / 4.0f) + (ring == 1 ? M_PI_F / 8.0f : 0.0f);
      const float x = c.x + r * m_cosf(a), z = c.z + r * m_sinf(a);
      float yk;
      if (!flat_at(x, z, y_ref, &yk) || absf(yk - y0) > 0.02f) return false;
      if (park_solid(v3(x, y0 + 0.6f, z), 0.45f)) return false;
    }
  }
  if (park_solid(v3(c.x, y0 + 0.6f, c.z), 0.45f)) return false;
  *y = y0;
  return true;
}

/* Inside k of the chase camera's view (k = 1: the screen's edges). */
static bool in_view(vec3_t p, vec3_t eye, vec3_t look, float k) {
  const vec3_t f = v3_normalize(v3_sub(look, eye));
  const vec3_t r = v3_normalize(v3_cross(f, k_up));
  const vec3_t u = v3_cross(r, f);
  const vec3_t d = v3_sub(p, eye);
  const float z = v3_dot(d, f);
  if (z < 1.0f) return false;
  const float half = DEG2RAD(CAM_FOVY_DEG * 0.5f);
  const float ty = m_sinf(half) / m_cosf(half);
  const float tx = ty * (float)FB_W / (float)FB_H;
  return absf(v3_dot(d, u) / z) < ty * k && absf(v3_dot(d, r) / z) < tx * k;
}

/* Nothing solid on the way from a to b (the ends excepted). */
static bool clear_line(vec3_t a, vec3_t b) {
  const vec3_t d = v3_sub(b, a);
  const int n = (int)(v3_length(d) / 0.3f);
  for (int i = 1; i < n; i++)
    if (park_solid(v3_add(a, v3_scale(d, (float)i / (float)n)), 0.05f))
      return false;
  return true;
}

/* Horizontal distance from p to the segment a..b. */
static float seg_dist(vec3_t p, vec3_t a, vec3_t b) {
  const float dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz;
  float t = l2 > 1e-6f ? ((p.x - a.x) * dx + (p.z - a.z) * dz) / l2 : 0.0f;
  t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
  const float ex = p.x - (a.x + t * dx), ez = p.z - (a.z + t * dz);
  return m_sqrtf(ex * ex + ez * ez);
}

/* How far the rider goes, rolling on as now, in s seconds (level). */
static vec3_t ahead(const skater_t *sk, float t) {
  return v3(sk->vel.x * t, 0.0f, sk->vel.z * t);
}

/* Seen from a camera: inside STRIKE_VIEW_K of the screen, low (the body
 * lying) and high, with nothing in between. */
static bool seen(vec3_t c, vec3_t eye, vec3_t look) {
  const vec3_t lo = v3_add(c, v3(0.0f, 0.2f, 0.0f)),
               hi = v3_add(c, v3(0.0f, 1.0f, 0.0f));
  return in_view(lo, eye, look, STRIKE_VIEW_K) &&
         in_view(hi, eye, look, STRIKE_VIEW_K) && clear_line(eye, lo) &&
         clear_line(eye, hi);
}

/* The rider's way on flat and clear (rolling straight on, as foreseen:
 * not up a ramp, into a rail and off somewhere else), every 0.25 m (a
 * rail is 0.2 m across), out to twice the fall's travel (pushing
 * faster). The same for every spot: pick checks it once. */
static bool way_clear(const skater_t *sk) {
  const vec3_t to = ahead(sk, 2.0f * STRIKE_FALL_TIME);
  const float len = m_sqrtf(to.x * to.x + to.z * to.z);
  int n = (int)(len / 0.25f) + 1;
  if (n > 64) n = 64;
  for (int i = 0; i <= n; i++) {
    const vec3_t q = v3_add(sk->pos, v3_scale(to, (float)i / (float)n));
    float yq;
    if (!flat_at(q.x, q.z, sk->pos.y, &yq) || absf(yq - sk->pos.y) > 0.02f ||
        park_solid(v3(q.x, yq + 0.4f, q.z), 0.3f))
      return false;
  }
  return true;
}

bool strike_spot_ok(vec3_t c, const strike_in_t *in, float *y) {
  const skater_t *sk = in->sk;
  /* Out of the way of the rider rolling on, through the fall and as
   * long again after it. */
  const vec3_t to = v3_add(sk->pos, ahead(sk, 2.0f * STRIKE_FALL_TIME));
  if (seg_dist(c, sk->pos, to) < STRIKE_PATH_CLEAR) return false;
  /* Not behind the rider, seen from the camera. */
  const vec3_t far = v3_add(sk->pos, v3_scale(v3_sub(sk->pos, in->eye), 10.0f));
  if (seg_dist(c, sk->pos, far) < STRIKE_BEHIND_CLEAR) return false;
  if (!spot_flat(c, sk->pos.y, y)) return false;
  c.y = *y;
  /* In view now (the shadow) and at impact, the camera having moved
   * with the rider: rolling on as now, or pushing on (speeding up by a
   * push's mean, PUSH_ACCEL x PUSH_TIME a PUSH_CYCLE, to the most a push
   * gives). */
  const vec3_t d = ahead(sk, STRIKE_FALL_TIME);
  const float v = m_sqrtf(sk->vel.x * sk->vel.x + sk->vel.z * sk->vel.z);
  float v1 = v + PUSH_ACCEL * PUSH_TIME / PUSH_CYCLE * STRIKE_FALL_TIME;
  if (v1 < v) v1 = v;
  if (v1 > PUSH_MAX_SPEED * sk->rider.push_speed)
    v1 = v > PUSH_MAX_SPEED * sk->rider.push_speed
             ? v
             : PUSH_MAX_SPEED * sk->rider.push_speed;
  const vec3_t dp = v > 0.1f ? v3_scale(d, 0.5f * (v + v1) / v) : d;
  if (!seen(c, in->eye, in->look) ||
      !seen(c, v3_add(in->eye, d), v3_add(in->look, d)) ||
      !seen(c, v3_add(in->eye, dp), v3_add(in->look, dp)))
    return false;
  /* Moving, the camera may still be swinging round behind the rider:
   * seen from there too (settled, CAM_DIST behind the way it goes). */
  if (v > CAM_TRACK_SPEED) {
    const vec3_t back = v3(-sk->vel.x / v * CAM_DIST, CAM_HEIGHT,
                           -sk->vel.z / v * CAM_DIST);
    const vec3_t lift = v3(0.0f, CAM_LOOK_HEIGHT, 0.0f);
    for (int k = 0; k < 2; k++) {
      const vec3_t at = v3_add(sk->pos, k ? dp : d);
      if (!seen(c, v3_add(at, back), v3_add(at, lift))) return false;
    }
  }
  return true;
}

/* Looks for a spot (STRIKE_TRIES of them) in front of the camera,
 * STRIKE_DIST_MIN .. MAX from where the rider will be at impact. */
static bool pick(const strike_in_t *in) {
  const skater_t *sk = in->sk;
  vec3_t f = v3_sub(in->look, in->eye);
  f.y = 0.0f;
  f = v3_length(f) > 1e-3f ? v3_normalize(f) : sk->fwd;
  const vec3_t at = v3_add(sk->pos, ahead(sk, STRIKE_FALL_TIME));
  if (!way_clear(sk)) return false;
  for (int k = 0; k < STRIKE_TRIES; k++) {
    const float a = (rnd01() * 2.0f - 1.0f) * STRIKE_SPREAD;
    const float d = STRIKE_DIST_MIN + (STRIKE_DIST_MAX - STRIKE_DIST_MIN) * rnd01();
    const float yaw = rnd01() * 2.0f * M_PI_F;
    vec3_t c = v3_add(at, v3_scale(v3_rotate(f, k_up, a), d));
    float y;
    if (!strike_spot_ok(c, in, &y)) continue;
    c.y = y;
    s.spot = c;
    s.yaw = yaw;
    return true;
  }
  return false;
}

/* Getting up: which way to walk off. Sideways across the view, away
 * from the rider if that's flat for a few metres, else the other way,
 * else away from the camera; else away from the rider anyway. */
static float walk_way(const strike_in_t *in, vec3_t from) {
  vec3_t f = v3_sub(in->look, in->eye);
  f.y = 0.0f;
  f = v3_length(f) > 1e-3f ? v3_normalize(f) : heading(s.yaw);
  vec3_t side = v3(-f.z, 0.0f, f.x);
  const vec3_t to_rider = v3_sub(in->sk->pos, from);
  if (v3_dot(side, to_rider) > 0.0f) side = v3_scale(side, -1.0f);
  const vec3_t ways[3] = {side, v3_scale(side, -1.0f), f};
  for (int w = 0; w < 3; w++) {
    bool ok = true;
    for (int k = 1; k <= 3 && ok; k++) {
      const vec3_t p = v3_add(from, v3_scale(ways[w], 1.5f * (float)k));
      float y;
      ok = flat_at(p.x, p.z, from.y, &y) && absf(y - from.y) < 0.02f &&
           !park_solid(v3(p.x, y + 0.9f, p.z), 0.3f);
    }
    if (ok) return m_atan2f(-ways[w].x, -ways[w].z);
  }
  return m_atan2f(-side.x, -side.z);
}

/* ---------------------------------------------------------------- step */

/* The skeleton's origin (soles) once up: where the feet were, lying. */
static vec3_t feet_spot(void) {
  return v3_sub(s.spot, v3_scale(heading(s.yaw), STRIKE_OUTLINE_MID));
}

unsigned strike_step(const strike_in_t *in) {
  const skater_t *sk = in->sk;
  unsigned ev = 0;
  if (s.hud_t > 0.0f) s.hud_t -= TICK_DT;
  if (s.shake_t > 0.0f) s.shake_t -= TICK_DT;
  if (s.gap_popup_t > 0.0f) s.gap_popup_t -= TICK_DT;
  if (s.outline_t >= 0.0f) {
    s.outline_t += TICK_DT;
    if (s.outline_t >= STRIKE_OUTLINE_TIME) s.outline_t = -1.0f;
  }
  if (in->timer && !s.due) {
    s.wait -= TICK_DT;
    if (s.wait <= 0.0f) strike_call();
  }
  if (s.due && s.phase == STRIKE_NONE && in->may) {
    s.retry -= TICK_DT;
    if (s.retry <= 0.0f) {
      s.retry = STRIKE_RETRY;
      if (pick(in)) {
        s.due = false;
        s.wait = strike_draw_wait();
        s.phase = STRIKE_FALL;
        s.t = 0.0f;
      }
    }
  }

  if (s.phase != STRIKE_NONE) s.t += TICK_DT;
  switch (s.phase) {
    case STRIKE_FALL:
      if (s.t >= STRIKE_FALL_TIME) {
        s.phase = STRIKE_DOWN;
        s.t -= STRIKE_FALL_TIME;
        s.outline_t = 0.0f; /* one at a time: the old one goes */
        s.outline_at = s.spot;
        s.outline_yaw = s.yaw;
        s.hud_t = STRIKE_HUD_TIME;
        s.shake_t = STRIKE_SHAKE_TIME;
        s.strikes++;
        ev |= STRIKE_EV_IMPACT;
      }
      break;
    case STRIKE_DOWN:
      if (s.t >= STRIKE_DOWN_TIME) {
        s.phase = STRIKE_RISE;
        s.t -= STRIKE_DOWN_TIME;
        s.walk_pos = feet_spot();
        s.walk_yaw = walk_way(in, s.walk_pos);
      }
      break;
    case STRIKE_RISE:
      if (s.t >= STRIKE_RISE_TIME) {
        s.phase = STRIKE_WALK;
        s.t -= STRIKE_RISE_TIME;
      }
      break;
    case STRIKE_WALK: {
      s.walk_pos = v3_add(s.walk_pos, v3_scale(heading(s.walk_yaw),
                                               STRIKE_WALK_SPEED * TICK_DT));
      const vec3_t head = v3_add(s.walk_pos, v3(0.0f, 1.7f, 0.0f));
      const bool seen = in_view(s.walk_pos, in->eye, in->look, WALK_GONE_K) ||
                        in_view(head, in->eye, in->look, WALK_GONE_K);
      const vec3_t to = v3_sub(s.walk_pos, in->eye);
      if ((s.t >= WALK_MIN_TIME && !seen) || s.t >= STRIKE_WALK_MAX ||
          v3_dot(to, to) > WALK_FAR * WALK_FAR)
        strike_cancel();
      break;
    }
    default:
      break;
  }

  /* ALI GAP: an air that popped, over the outline, landed. */
  if (s.outline_t >= 0.0f && in->gaps) {
    const bool on = sk->grounded || sk->grind >= 0;
    if (skater_bailing(sk)) {
      s.over = false;
    } else if (!on) {
      const float dx = sk->pos.x - s.outline_at.x,
                  dz = sk->pos.z - s.outline_at.z;
      if (sk->air_pop > 0.0f && dx * dx + dz * dz < STRIKE_GAP_R * STRIKE_GAP_R &&
          sk->pos.y > s.outline_at.y + 0.1f)
        s.over = true;
    } else {
      if (s.over && sk->landings != s.landings_seen) {
        ev |= STRIKE_EV_GAP;
        s.gaps++;
        s.gap_popup_t = STRIKE_GAP_POPUP_TIME;
      }
      s.over = false;
    }
  } else {
    s.over = false;
  }
  s.landings_seen = sk->landings;
  return ev;
}

vec3_t strike_shake(uint32_t ticks) {
  if (s.shake_t <= 0.0f) return v3(0.0f, 0.0f, 0.0f);
  const float a = STRIKE_SHAKE * s.shake_t / STRIKE_SHAKE_TIME,
              t = (float)ticks;
  return v3(a * m_sinf(t * 2.1f), a * 0.8f * m_sinf(t * 2.9f + 1.0f),
            a * 0.5f * m_sinf(t * 3.7f + 2.0f));
}

float strike_glitch(void) {
  const float k = (s.hud_t - (STRIKE_HUD_TIME - STRIKE_GLITCH_TIME)) /
                  STRIKE_GLITCH_TIME;
  return k > 0.0f ? k : 0.0f;
}

/* ---------------------------------------------------------------- draw */

static float ease(float t) {
  t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
  return t * t * (3.0f - 2.0f * t);
}

/* The figure's frame: facing x, head y (z = x cross y), origin o. */
static mat4_t frame_of(vec3_t x, vec3_t y, vec3_t o) {
  return m4_from_basis(x, y, v3_cross(x, y), o);
}

/* Where the figure is (its frame) and how it stands (pose), now. */
static bool figure(mat4_t *frame, rig_pose_t *pose) {
  const vec3_t h = heading(s.yaw), down = v3(0.0f, -1.0f, 0.0f);
  const vec3_t feet = feet_spot();
  switch (s.phase) {
    case STRIKE_FALL:
    case STRIKE_DOWN: {
      const float fall = s.phase == STRIKE_FALL
                             ? STRIKE_FALL_SPEED * (STRIKE_FALL_TIME - s.t)
                             : 0.0f;
      *frame = frame_of(down, h, v3_add(feet, v3(0.0f, LIE_H + fall, 0.0f)));
      *pose = rig_pose_mix(&k_star, &k_star, 0.0f);
      return true;
    }
    case STRIKE_RISE: {
      /* Up about the feet: face down to standing, facing the way the
       * head was. */
      const float u = ease(s.t / STRIKE_RISE_TIME), a = u * (0.5f * M_PI_F);
      const float c = m_cosf(a), sn = m_sinf(a);
      const vec3_t x = v3_add(v3_scale(down, c), v3_scale(h, sn));
      const vec3_t y = v3_add(v3_scale(h, c), v3_scale(k_up, sn));
      *frame = frame_of(x, y, v3_add(feet, v3(0.0f, LIE_H * (1.0f - u), 0.0f)));
      *pose = rig_pose_mix(&k_star, &k_stand, u);
      return true;
    }
    case STRIKE_WALK: {
      /* Turning from where it faced getting up to the way it walks. */
      float d = m_wrap_pi(s.walk_yaw - s.yaw);
      const float yaw = s.yaw + d * ease(s.t / WALK_TURN_TIME);
      *frame = frame_of(heading(yaw), k_up, s.walk_pos);
      pose_t p = k_stand;
      const float ph = 2.0f * M_PI_F * WALK_STEP_HZ * s.t;
      const float sw = m_sinf(ph), cw = m_cosf(ph);
      p.foot[0].x = 0.2f * sw;
      p.foot[1].x = -0.2f * sw;
      p.foot[0].y += 0.07f * (cw > 0.0f ? cw : 0.0f);
      p.foot[1].y += 0.07f * (cw < 0.0f ? -cw : 0.0f);
      p.hand[0].x = -0.18f * sw;
      p.hand[1].x = 0.18f * sw;
      p.hip.y -= 0.02f * absf(sw);
      *pose = rig_pose_mix(&p, &p, 0.0f);
      return true;
    }
    default:
      return false;
  }
}

bool strike_figure_at(vec3_t *p) {
  mat4_t m;
  rig_pose_t pose;
  if (!figure(&m, &pose)) return false;
  vec4_t q = m4_mul_point(&m, v3(0.0f, 1.6f, 0.0f));
  *p = v3(q.x, q.y, q.z);
  return true;
}

/* A darken decal flat on the ground at c, the texture's top towards fwd,
 * half a side `half`, its palette's factors faded to `k` (0..1) of
 * their strength. */
static void ground_decal(vec3_t c, vec3_t fwd, float half, int tex, int pal,
                         float k) {
  color_t p[16];
  for (int i = 0; i < 16; i++)
    p[i] = (color_t)(32 - (int)((float)(32 - (int)k_decal_pal[pal][i]) * k + 0.5f));
  const vec3_t v = v3_scale(fwd, -half), u = v3_cross(k_up, v);
  const vec3_t q[4] = {v3_sub(v3_sub(c, u), v), v3_sub(v3_add(c, u), v),
                       v3_add(v3_add(c, u), v), v3_add(v3_sub(c, u), v)};
  if (!r_sphere_visible(c, half * 1.42f)) return;
  r_draw_decal(q, k_up, &k_decal_tex[tex], p, 1.0f);
}

static uint32_t hash_u(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  x ^= x >> 16;
  return x;
}

static void draw_dust(float t) {
  const vec3_t h = heading(s.yaw);
  for (int i = 0; i < DUST_N; i++) {
    const uint32_t r = hash_u((uint32_t)i * 0x9E3779B9u + 77u);
    const float ang = (float)i * (2.0f * M_PI_F / DUST_N) +
                      (float)(r & 255) * (0.5f / 255.0f);
    const float sp = 1.2f + 1.6f * (float)(r >> 8 & 255) * (1.0f / 255.0f);
    const float up = 0.8f + 1.2f * (float)(r >> 16 & 255) * (1.0f / 255.0f);
    const float along = ((float)(i % 5) - 2.0f) * 0.35f;
    const float out = sp * t * (1.0f - 0.5f * t / DUST_TIME);
    float y = 0.12f + up * t - 1.5f * t * t;
    if (y < 0.1f) y = 0.1f;
    const vec3_t p = v3_add(v3_add(s.spot, v3_scale(h, along)),
                            v3(out * m_cosf(ang), y, out * m_sinf(ang)));
    mat4_t m = m4_translate(p);
    const mat4_t rot = m4_rotate_y(ang + t * 3.0f);
    m = m4_mul(&m, &rot);
    r_draw((i & 1) == 0 && t < DUST_BIG_TIME ? &mesh_dust_big : &mesh_dust_small,
           &m);
  }
}

void strike_draw(rig_out_t *out) {
  if (s.outline_t >= 0.0f) {
    const float left = STRIKE_OUTLINE_TIME - s.outline_t;
    const float k = left < STRIKE_OUTLINE_FADE ? left / STRIKE_OUTLINE_FADE : 1.0f;
    ground_decal(s.outline_at, heading(s.outline_yaw), 0.5f * STRIKE_OUTLINE_SIZE,
                 DTEX_OUTLINE, DPAL_OUTLINE, k);
  }
  if (s.phase == STRIKE_FALL) {
    const float p = s.t / STRIKE_FALL_TIME;
    ground_decal(s.spot, heading(s.yaw),
                 SHADOW_HALF0 + (SHADOW_HALF1 - SHADOW_HALF0) * p, DTEX_BLOB,
                 DPAL_BLOB, SHADOW_K0 + (1.0f - SHADOW_K0) * p);
  }
  if (s.phase == STRIKE_DOWN && s.t < DUST_TIME) draw_dust(s.t);
  mat4_t frame;
  rig_pose_t pose;
  if (!figure(&frame, &pose)) return;
  rig_build_pose(&pose, &k_skydiver.body, out);
  for (int i = 0; i < RIG_PARTS; i++) {
    const mat4_t m = m4_mul(&frame, &out->part[i]);
    r_draw(k_skydiver.part[i], &m);
  }
}
