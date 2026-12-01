#include "skater.h"

#include "park.h"
#include "tuning.h"

/* catch_age stops counting here: long enough ago is all that matters. */
#define CATCH_AGE_MAX 10.0f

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
  sk->fakie = false;
  sk->catch_age = CATCH_AGE_MAX;
  sk->push_t = -1.0f;
}

float skater_speed(const skater_t *sk) { return v3_length(sk->vel); }

/* v with its magnitude scaled to `speed`. */
static vec3_t with_speed(vec3_t v, float speed) {
  float len = v3_length(v);
  return len > 1e-6f ? v3_scale(v, speed / len) : v;
}

/* Signed angle (rad) from unit a to unit b about the unit axis n. */
static float angle_about(vec3_t a, vec3_t b, vec3_t n) {
  return m_atan2f(v3_dot(v3_cross(a, b), n), v3_dot(a, b));
}

static void ground_step(skater_t *sk, skater_input_t in, float steer) {
  const float dt = TICK_DT;
  vec3_t n = sk->up, v = sk->vel;
  float speed = v3_length(v);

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
    float rate = CARVE_RATE + (CARVE_RATE_FAST - CARVE_RATE) * t;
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
  if (sk->push_t >= 0.0f) {
    sk->push_t += dt;
    if (sk->push_t >= PUSH_CYCLE - 1e-4f) sk->push_t = -1.0f;
  }
  if (kicking) {
    float along = v3_dot(v, roll_dir);
    if (along < PUSH_MAX_SPEED) {
      float dv = PUSH_ACCEL * dt;
      if (dv > PUSH_MAX_SPEED - along) dv = PUSH_MAX_SPEED - along;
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
    slip = slip_speed > grip
               ? v3_scale(slip, (slip_speed - grip) / slip_speed)
               : v3(0.0f, 0.0f, 0.0f);
  }
  float roll = ROLL_DECEL * dt;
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

  /* Pop: straight up off the surface, and into the air. */
  bool pop = in.pop > 0.0f;
  if (pop) {
    v = v3_add(v, v3_scale(n, in.pop));
    sk->pops++;
  }

  /* Move, then walls, then back onto the surface. */
  vec3_t p = v3_add(sk->pos, v3_scale(v, dt));
  if (park_walls(&p, &v, BOARD_RADIUS, WALL_BOUNCE)) sk->wall_hits++;
  park_hit_t h;
  if (!pop && find_ground(p, n, &h)) {
    /* Follow the surface: velocity turned into its plane, speed kept. */
    float sp = v3_length(v);
    v = with_speed(tangent(v, h.normal), sp);
    sk->pos = h.point;
    sk->vel = v;
    sk->up = h.normal;
    sk->fwd = ortho_dir(h.normal, sk->fwd, v, n);
    sk->surface = h.id;
  } else {
    /* Popped, or nothing in reach: airborne, as we are. */
    if (!pop) park_lip_assist(sk->surface, &p, &v);
    sk->pos = p;
    sk->vel = v;
    sk->grounded = false;
    sk->air_time = 0.0f;
    sk->push_t = -1.0f;
    sk->takeoff_speed = v3_length(v);
  }
}

static void air_step(skater_t *sk, skater_input_t in, float steer) {
  const float dt = TICK_DT;
  if (steer != 0.0f)
    sk->fwd = v3_rotate(sk->fwd, sk->up, steer * AIR_SPIN_RATE * dt);
  vec3_t v = v3_add(sk->vel, v3_scale(k_gravity, dt));
  vec3_t p = v3_add(sk->pos, v3_scale(v, dt));
  sk->air_time += dt;

  park_hit_t h;
  if (find_landing(p, v, &h)) {
    sk->land_speed_in = v3_length(v);
    vec3_t vt = tangent(v, h.normal);
    float cos_tilt = v3_dot(sk->up, h.normal);
    sk->land_tilt = m_atan2f(v3_length(v3_cross(sk->up, h.normal)), cos_tilt);
    sk->land_catch_age = in.board_free ? 0.0f : sk->catch_age;
    if (cos_tilt < m_cosf(LAND_MAX_TILT)) {
      vt = v3_scale(vt, BAIL_KEEP);
      sk->bails++;
      sk->land_quality = LAND_BAD;
    } else if (in.board_free) {
      vt = v3_scale(vt, LAND_UNCAUGHT_KEEP);
      sk->land_quality = LAND_BAD;
    } else if (sk->catch_age < LAND_LATE_CATCH ||
               cos_tilt < m_cosf(LAND_CLEAN_TILT)) {
      vt = v3_scale(vt, LAND_SKETCHY_KEEP);
      sk->land_quality = LAND_SKETCHY;
    } else {
      sk->land_quality = LAND_CLEAN;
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
  if (in.board_free)
    sk->catch_age = 0.0f;
  else if (sk->catch_age < CATCH_AGE_MAX)
    sk->catch_age += TICK_DT;
  float lean_target = sk->grounded ? steer : 0.0f;
  sk->lean += (lean_target - sk->lean) * lag_k(LEAN_LAG);
  if (sk->grounded) {
    ground_step(sk, in, steer);
  } else {
    air_step(sk, in, steer);
  }
}
