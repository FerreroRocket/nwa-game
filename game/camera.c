#include "camera.h"

#include "park.h"
#include "tuning.h"

static float lag_k(float lag) { return TICK_DT / (lag + TICK_DT); }

static float clampf(float v, float lo, float hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

/* Camera heading (yaw) that looks along horizontal direction (x, z). */
static float yaw_of(float x, float z) { return m_atan2f(-x, -z); }

/* How far along from -> to (0..1) the camera can go: the line of sight
 * back to `from` must stay CAM_RAY_MARGIN clear of geometry, and the camera
 * itself CAM_MARGIN clear. If `from` itself is too close (the rider is
 * against a wall), the line may first leave the geometry; it stops where it
 * enters again. -1 if no sample will do. */
static float clear_fraction(vec3_t from, vec3_t to) {
  enum { STEPS = 32 };
  bool seen_clear = false;
  float last_ok = -1.0f;
  for (int i = 0; i <= STEPS; i++) {
    float t = (float)i / STEPS;
    vec3_t q = v3_lerp(from, to, t);
    if (park_solid(q, CAM_RAY_MARGIN)) {
      if (seen_clear) break;
      continue;
    }
    seen_clear = true;
    if (!park_solid(q, CAM_MARGIN)) last_ok = t;
  }
  return last_ok;
}

/* The camera position nearest `ideal` with a clear view of `focus`: ideal
 * itself if the line is clear, else the furthest-back clear point on the
 * line to it or to a point above it. If that leaves the camera closer than
 * CAM_MIN_DIST (say, the rider is right behind a wall), it swings around
 * the rider instead, in 45 degree steps, to the first clear spot. */
static vec3_t clear_view(vec3_t focus, vec3_t ideal) {
  static const float k_raise[] = {0.0f, 1.5f, 3.0f};
  float best_d = -1.0f;
  vec3_t best = ideal;
  vec3_t off = v3_sub(ideal, focus);
  for (int swing = 0; swing < 8; swing++) {
    /* 0, +45, -45, +90, -90, +135, -135, 180 degrees */
    float a = (float)((swing + 1) / 2) * DEG2RAD(45.0f);
    if (swing % 2 == 0) a = -a;
    float c = m_cosf(a), sn = m_sinf(a);
    vec3_t o = v3(off.x * c + off.z * sn, off.y, -off.x * sn + off.z * c);
    for (unsigned i = 0; i < sizeof k_raise / sizeof k_raise[0]; i++) {
      vec3_t cand = v3_add(focus, v3_add(o, v3(0.0f, k_raise[i], 0.0f)));
      float f = clear_fraction(focus, cand);
      if (f < 0.0f) continue;
      if (f >= 1.0f && i == 0) return cand;
      float d = f * v3_length(v3_sub(cand, focus));
      if (d > best_d + 0.05f) {
        best_d = d;
        best = v3_lerp(focus, cand, f);
      }
    }
    if (best_d >= CAM_MIN_DIST) break;
  }
  return best;
}

vec3_t cam_clear_view(vec3_t focus, vec3_t ideal) {
  return clear_view(focus, ideal);
}

static vec3_t focus_target(const chase_cam_t *c, const skater_t *sk) {
  return v3_add(sk->pos,
                v3(0.0f, CAM_LOOK_HEIGHT + c->air * CAM_AIR_LOOK_UP, 0.0f));
}

static vec3_t ideal_target(const chase_cam_t *c) {
  /* a flip's swing takes over from a vert air's (they don't add up) */
  float yaw = c->yaw +
              (1.0f - c->flip) * c->vert * c->vert_side * CAM_VERT_SWING +
              c->flip * c->flip_side * CAM_FLIP_SWING +
              c->manual * c->manual_side * CAM_MANUAL_SWING;
  float dx = -m_sinf(yaw), dz = -m_cosf(yaw);
  return v3(c->focus.x - dx * CAM_DIST,
            c->ride_y + CAM_HEIGHT + c->air * CAM_AIR_RAISE,
            c->focus.z - dz * CAM_DIST);
}

void cam_reset(chase_cam_t *c, const skater_t *sk) {
  c->yaw = yaw_of(sk->fwd.x, sk->fwd.z);
  c->ride_y = sk->pos.y;
  c->air = skater_on_surface(sk) ? 0.0f : 1.0f;
  c->vert = 0.0f;
  c->vert_side = 1.0f;
  c->manual = 0.0f;
  c->manual_side = 1.0f;
  c->flip = 0.0f;
  c->flip_side = 1.0f;
  c->focus = focus_target(c, sk);
  c->ideal = ideal_target(c);
  c->eye = clear_view(c->focus, c->ideal);
}

void cam_update(chase_cam_t *c, const skater_t *sk) {
  /* Heading: the direction of travel, once moving; the board's line (the
   * end leading) when nearly still; held in the air, where the velocity is
   * mostly vertical. */
  float hx = sk->vel.x, hz = sk->vel.z;
  float hs = m_sqrtf(hx * hx + hz * hz);
  float weight = 0.0f;
  /* Grinding and tumbling count as on the ground here. */
  bool grounded = sk->grounded || sk->grind >= 0 || skater_bailing(sk);
  if (grounded) {
    if (hs >= 0.5f) {
      weight = clampf(hs / CAM_TRACK_SPEED, 0.0f, 1.0f);
    } else {
      float sign = v3_dot(sk->vel, sk->fwd) < 0.0f ? -1.0f : 1.0f;
      hx = sk->fwd.x * sign;
      hz = sk->fwd.z * sign;
      if (hx * hx + hz * hz > 0.09f) weight = 1.0f;
    }
  }
  if (weight > 0.0f) {
    float diff = m_wrap_pi(yaw_of(hx, hz) - c->yaw);
    c->yaw = m_wrap_pi(c->yaw + diff * lag_k(CAM_YAW_LAG) * weight);
  }

  c->air += ((grounded ? 0.0f : 1.0f) - c->air) * lag_k(CAM_AIR_LAG);
  /* An air off the vertical: the board's up is near horizontal, so from
   * behind the rider points straight at the camera. Swing round to the
   * side the rider faces (chosen as the swing starts) to see them in
   * profile; back once landed. */
  bool vert_air = !grounded && sk->up.y < 0.5f && sk->up.y > -0.5f;
  if (vert_air && c->vert < 0.01f) {
    vec3_t chest = v3_cross(sk->up, v3_scale(sk->fwd, -1.0f));
    float cam_right_x = m_cosf(c->yaw), cam_right_z = -m_sinf(c->yaw);
    c->vert_side =
        chest.x * cam_right_x + chest.z * cam_right_z >= 0.0f ? 1.0f : -1.0f;
  }
  c->vert += ((vert_air ? 1.0f : 0.0f) - c->vert) * lag_k(CAM_VERT_LAG);
  /* A manual: swing a little round to the rider's front (chosen as the
   * swing starts), to see the board's pitch side on. */
  bool manual = sk->grounded && sk->manual != 0 && !skater_bailing(sk);
  if (manual && c->manual < 0.01f) {
    vec3_t chest = v3_cross(sk->up, v3_scale(sk->fwd, -1.0f));
    float cam_right_x = m_cosf(c->yaw), cam_right_z = -m_sinf(c->yaw);
    c->manual_side =
        chest.x * cam_right_x + chest.z * cam_right_z >= 0.0f ? 1.0f : -1.0f;
  }
  c->manual += ((manual ? 1.0f : 0.0f) - c->manual) * lag_k(CAM_MANUAL_LAG);
  /* A body flip (about the axle axis) seen from behind is end-on: swing
   * round to the rider's front side for the rest of the air, so the
   * flip turns across the view; back once landed. */
  bool flip = !grounded && sk->body_flip != 0.0f;
  if (flip && c->flip < 0.01f) {
    vec3_t chest = v3_cross(sk->up, v3_scale(sk->fwd, -1.0f));
    float cam_right_x = m_cosf(c->yaw), cam_right_z = -m_sinf(c->yaw);
    c->flip_side =
        chest.x * cam_right_x + chest.z * cam_right_z >= 0.0f ? 1.0f : -1.0f;
  }
  c->flip += ((flip ? 1.0f : 0.0f) - c->flip) *
             lag_k(flip ? CAM_FLIP_LAG : CAM_FLIP_BACK_LAG);
  c->ride_y += (sk->pos.y - c->ride_y) * lag_k(CAM_HEIGHT_LAG);
  c->focus = v3_lerp(c->focus, focus_target(c, sk), lag_k(CAM_FOCUS_LAG));
  c->ideal = v3_lerp(c->ideal, ideal_target(c), lag_k(CAM_POS_LAG));
  /* Ease toward the clear position, so going around an obstacle doesn't
   * pop; but jump straight there if the eased one would be blocked. */
  vec3_t target = clear_view(c->focus, c->ideal);
  vec3_t eased = v3_lerp(c->eye, target, lag_k(CAM_EYE_LAG));
  c->eye = clear_fraction(c->focus, eased) >= 1.0f ? eased : target;
}
