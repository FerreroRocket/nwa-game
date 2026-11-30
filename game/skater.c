#include "skater.h"

#include "park.h"
#include "tuning.h"

static const vec3_t k_gravity = {0.0f, -GRAVITY, 0.0f};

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
 * enough to the board's up. */
static bool find_ground(vec3_t p, vec3_t up, park_hit_t *out) {
  const float min_cos = m_cosf(SNAP_MAX_TURN);
  bool found = false;
  for (int id = 0; id < SURF_COUNT; id++) {
    park_hit_t h;
    if (!park_surface(id, p, &h)) continue;
    if (h.dist > SNAP_ABOVE || h.dist < -SNAP_BELOW) continue;
    if (v3_dot(h.normal, up) < min_cos) continue;
    if (!found || h.dist < out->dist) {
      *out = h;
      found = true;
    }
  }
  return found;
}

/* Airborne: a surface the board went through this tick, moving into it.
 * Deeper than one tick of travel means it came in from the side (a wall's
 * job, not a landing). */
static bool find_landing(vec3_t p, vec3_t v, park_hit_t *out) {
  bool found = false;
  for (int id = 0; id < SURF_COUNT; id++) {
    park_hit_t h;
    if (!park_surface(id, p, &h) || h.dist >= 0.0f) continue;
    float vn = v3_dot(v, h.normal);
    if (vn >= 0.0f || h.dist < vn * TICK_DT - 0.02f) continue;
    if (!found || h.dist < out->dist) {
      *out = h;
      found = true;
    }
  }
  return found;
}

void skater_reset(skater_t *sk, float x, float z, float yaw) {
  skater_t zero = {0};
  *sk = zero;
  sk->pos = v3(x, 0.0f, z);
  sk->vel = v3(0.0f, 0.0f, 0.0f);
  sk->up = v3(0.0f, 1.0f, 0.0f);
  sk->fwd = v3(-m_sinf(yaw), 0.0f, -m_cosf(yaw));
  sk->grounded = true;
  sk->surface = SURF_GROUND;
  sk->slide_dir = 1.0f;
}

float skater_speed(const skater_t *sk) { return v3_length(sk->vel); }

/* v with its magnitude scaled to `speed`. */
static vec3_t with_speed(vec3_t v, float speed) {
  float len = v3_length(v);
  return len > 1e-6f ? v3_scale(v, speed / len) : v;
}

static void ground_step(skater_t *sk, skater_input_t in, float steer) {
  const float dt = TICK_DT;
  vec3_t n = sk->up, v = sk->vel;
  float speed = v3_length(v);

  /* Powerslide eases in while braking; it swings the way you last steered. */
  if (steer != 0.0f && sk->slide < 0.1f) sk->slide_dir = steer;
  sk->slide += ((in.brake ? 1.0f : 0.0f) - sk->slide) * lag_k(SLIDE_LAG);

  /* Carve: yaw the board about the surface normal. */
  if (steer != 0.0f) {
    float t = clampf(speed / CARVE_FAST_SPEED, 0.0f, 1.0f);
    float rate = in.brake ? SLIDE_CARVE_RATE
                          : CARVE_RATE + (CARVE_RATE_FAST - CARVE_RATE) * t;
    sk->fwd = v3_rotate(sk->fwd, n, steer * rate * dt);
  }

  /* Gravity along the surface (the normal force cancels the rest). */
  v = v3_add(v, v3_scale(tangent(k_gravity, n), dt));

  /* Kick: starts when allowed, then accelerates for PUSH_TIME along the
   * direction of travel (nose or tail first). */
  if (in.push && !in.brake && sk->push_left <= 0.0f &&
      sk->push_cooldown <= 0.0f && n.y >= PUSH_MIN_UP) {
    sk->push_left = PUSH_TIME;
    sk->push_cooldown = PUSH_TIME + PUSH_COOLDOWN;
  }
  if (sk->push_left > 0.0f) {
    sk->push_left -= dt;
    vec3_t dir = v3_dot(v, sk->fwd) < -0.1f ? v3_scale(sk->fwd, -1.0f)
                                            : sk->fwd;
    float along = v3_dot(v, dir);
    if (along < PUSH_MAX_SPEED) {
      float dv = PUSH_ACCEL * dt;
      if (dv > PUSH_MAX_SPEED - along) dv = PUSH_MAX_SPEED - along;
      v = v3_add(v, v3_scale(dir, dv));
    }
  }

  /* Wheels: turn the velocity toward the board's line, keeping its
   * magnitude. Sliding, they barely grip. */
  speed = v3_length(v);
  if (speed > 1e-4f) {
    vec3_t dir = v3_scale(v, 1.0f / speed);
    vec3_t line = v3_dot(dir, sk->fwd) >= 0.0f ? sk->fwd
                                               : v3_scale(sk->fwd, -1.0f);
    float grip = GRIP + (SLIDE_GRIP - GRIP) * sk->slide;
    float k = grip * dt / (1.0f + grip * dt);
    v = v3_scale(v3_normalize(v3_lerp(dir, line, k)), speed);
  }

  /* Friction: rolling resistance, drag and the brake. */
  float decel = ROLL_DECEL + AIR_DRAG * speed * speed;
  if (in.brake) decel += BRAKE_DECEL * sk->slide;
  float new_speed = speed - decel * dt;
  if (new_speed < 0.0f) new_speed = 0.0f;
  if (new_speed < STOP_SPEED && sk->push_left <= 0.0f && n.y > 0.99f)
    new_speed = 0.0f;
  v = speed > 0.0f ? v3_scale(v, new_speed / speed) : v;

  /* Move, then walls, then back onto the surface. */
  vec3_t p = v3_add(sk->pos, v3_scale(v, dt));
  if (park_walls(&p, &v, BOARD_RADIUS, WALL_BOUNCE)) sk->wall_hits++;
  park_hit_t h;
  if (find_ground(p, n, &h)) {
    /* Follow the surface: velocity turned into its plane, speed kept. */
    float sp = v3_length(v);
    v = with_speed(tangent(v, h.normal), sp);
    sk->pos = h.point;
    sk->vel = v;
    sk->up = h.normal;
    sk->fwd = ortho_dir(h.normal, sk->fwd, v, n);
    sk->surface = h.id;
  } else {
    /* Nothing in reach: airborne, as we are. */
    park_lip_assist(sk->surface, &p, &v);
    sk->pos = p;
    sk->vel = v;
    sk->grounded = false;
    sk->air_time = 0.0f;
    sk->push_left = 0.0f;
    sk->takeoff_speed = v3_length(v);
  }
}

static void air_step(skater_t *sk, float steer) {
  const float dt = TICK_DT;
  sk->slide += (0.0f - sk->slide) * lag_k(SLIDE_LAG);
  if (steer != 0.0f)
    sk->fwd = v3_rotate(sk->fwd, sk->up, steer * AIR_SPIN_RATE * dt);
  vec3_t v = v3_add(sk->vel, v3_scale(k_gravity, dt));
  vec3_t p = v3_add(sk->pos, v3_scale(v, dt));
  sk->air_time += dt;

  park_hit_t h;
  if (find_landing(p, v, &h)) {
    sk->land_speed_in = v3_length(v);
    vec3_t vt = tangent(v, h.normal);
    if (v3_dot(sk->up, h.normal) < m_cosf(LAND_MAX_TILT)) {
      vt = v3_scale(vt, BAIL_KEEP);
      sk->bails++;
    }
    sk->landings++;
    sk->land_speed_out = v3_length(vt);
    sk->fwd = ortho_dir(h.normal, sk->fwd, vt, sk->up);
    sk->up = h.normal;
    sk->pos = h.point;
    sk->vel = vt;
    sk->grounded = true;
    sk->surface = h.id;
    sk->air_time = 0.0f;
    return;
  }
  if (park_walls(&p, &v, BOARD_RADIUS, WALL_BOUNCE)) sk->wall_hits++;
  sk->pos = p;
  sk->vel = v;
}

void skater_step(skater_t *sk, skater_input_t in) {
  float steer = (in.left ? 1.0f : 0.0f) - (in.right ? 1.0f : 0.0f);
  if (sk->push_cooldown > 0.0f) sk->push_cooldown -= TICK_DT;
  float lean_target = sk->grounded ? steer : 0.0f;
  sk->lean += (lean_target - sk->lean) * lag_k(LEAN_LAG);
  if (sk->grounded) {
    ground_step(sk, in, steer);
  } else {
    air_step(sk, steer);
  }
}
