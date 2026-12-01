#include "park.h"

#include "tuning.h"

/* Quarter pipe, in world coordinates. The arc's axis runs along x at
 * (y = QP_R, z = QP_Z); the coping is at z = QP_COPING_Z. */
#define QP_COPING_Z (PARK_QP_Z - PARK_QP_R)
#define QP_BACK_Z (QP_COPING_Z - PARK_QP_DECK)

typedef struct {
  float x0, x1, z0, z1, top;
} box_t;

/* Matches mesh_ledge and mesh_rail placed at their PARK_* positions. */
static const box_t k_ledge = {PARK_LEDGE_X - 0.6f, PARK_LEDGE_X + 0.6f,
                              PARK_LEDGE_Z - 2.5f, PARK_LEDGE_Z + 2.5f, 0.5f};
static const box_t k_rail = {PARK_RAIL_X - 0.1f, PARK_RAIL_X + 0.1f,
                             PARK_RAIL_Z - 3.0f, PARK_RAIL_Z + 3.0f, 0.7f};

#define LEDGE_TOP 0.5f
#define LEDGE_X0 (PARK_LEDGE_X - 0.6f)
#define LEDGE_X1 (PARK_LEDGE_X + 0.6f)
#define LEDGE_Z0 (PARK_LEDGE_Z - 2.5f)
#define LEDGE_Z1 (PARK_LEDGE_Z + 2.5f)
const park_seg_t k_park_segs[PARK_SEGS] = {
    /* the rail's top, along its middle */
    {{PARK_RAIL_X, 0.7f, PARK_RAIL_Z - 3.0f},
     {PARK_RAIL_X, 0.7f, PARK_RAIL_Z + 3.0f}, 0},
    /* the ledge: both long edges, then both ends */
    {{LEDGE_X0, LEDGE_TOP, LEDGE_Z0}, {LEDGE_X0, LEDGE_TOP, LEDGE_Z1}, 0},
    {{LEDGE_X1, LEDGE_TOP, LEDGE_Z0}, {LEDGE_X1, LEDGE_TOP, LEDGE_Z1}, 0},
    {{LEDGE_X0, LEDGE_TOP, LEDGE_Z0}, {LEDGE_X1, LEDGE_TOP, LEDGE_Z0}, 0},
    {{LEDGE_X0, LEDGE_TOP, LEDGE_Z1}, {LEDGE_X1, LEDGE_TOP, LEDGE_Z1}, 0},
    /* the coping */
    {{-PARK_QP_HALF_W, PARK_QP_R, QP_COPING_Z},
     {PARK_QP_HALF_W, PARK_QP_R, QP_COPING_Z}, PARK_SEG_LIP},
};

static float absf(float v) { return v < 0.0f ? -v : v; }

/* Distance from the ramp's axis in the y-z plane. */
static float qp_axis_dist(vec3_t p, float *dy, float *dz) {
  *dy = p.y - PARK_QP_R;
  *dz = p.z - PARK_QP_Z;
  return m_sqrtf(*dy * *dy + *dz * *dz);
}

static bool box_top(const box_t *b, int id, vec3_t p, park_hit_t *hit) {
  if (p.x < b->x0 || p.x > b->x1 || p.z < b->z0 || p.z > b->z1) return false;
  hit->id = id;
  hit->point = v3(p.x, b->top, p.z);
  hit->normal = v3(0.0f, 1.0f, 0.0f);
  hit->dist = p.y - b->top;
  return true;
}

bool park_surface(int id, vec3_t p, park_hit_t *hit) {
  switch (id) {
    case SURF_GROUND:
      hit->id = id;
      hit->point = v3(p.x, 0.0f, p.z);
      hit->normal = v3(0.0f, 1.0f, 0.0f);
      hit->dist = p.y;
      return true;
    case SURF_RAMP: {
      if (absf(p.x) > PARK_QP_HALF_W) return false;
      float dy, dz, d = qp_axis_dist(p, &dy, &dz);
      /* Only the quadrant below the axis and behind the foot; not near the
       * axis itself, where the direction is meaningless. */
      if (dy > 0.0f || dz > 0.0f || d < 0.3f) return false;
      hit->id = id;
      hit->normal = v3(0.0f, -dy / d, -dz / d);
      hit->point = v3(p.x, PARK_QP_R + dy / d * PARK_QP_R,
                      PARK_QP_Z + dz / d * PARK_QP_R);
      hit->dist = PARK_QP_R - d;
      return true;
    }
    case SURF_DECK:
      if (absf(p.x) > PARK_QP_HALF_W || p.z > QP_COPING_Z || p.z < QP_BACK_Z)
        return false;
      hit->id = id;
      hit->point = v3(p.x, PARK_QP_R, p.z);
      hit->normal = v3(0.0f, 1.0f, 0.0f);
      hit->dist = p.y - PARK_QP_R;
      return true;
    case SURF_LEDGE:
      return box_top(&k_ledge, id, p, hit);
    case SURF_RAIL:
      return box_top(&k_rail, id, p, hit);
    default:
      return false;
  }
}

/* Pushes p out through the nearest of the given sides of the rectangle
 * [x0, x1] x [z0, z1] (already grown by the radius). sides: bit 0 -x, 1 +x,
 * 2 -z, 3 +z. */
static void push_out(vec3_t *p, vec3_t *v, float x0, float x1, float z0,
                     float z1, unsigned sides, float bounce) {
  float pen[4] = {p->x - x0, x1 - p->x, p->z - z0, z1 - p->z};
  int best = -1;
  for (int i = 0; i < 4; i++)
    if ((sides >> i & 1u) && (best < 0 || pen[i] < pen[best])) best = i;
  switch (best) {
    case 0:
      p->x = x0;
      if (v->x > 0.0f) v->x = -v->x * bounce;
      break;
    case 1:
      p->x = x1;
      if (v->x < 0.0f) v->x = -v->x * bounce;
      break;
    case 2:
      p->z = z0;
      if (v->z > 0.0f) v->z = -v->z * bounce;
      break;
    case 3:
      p->z = z1;
      if (v->z < 0.0f) v->z = -v->z * bounce;
      break;
  }
}

static bool box_wall(const box_t *b, vec3_t *p, vec3_t *v, float r,
                     float bounce) {
  if (p->y >= b->top - STEP_HEIGHT) return false;
  if (p->x <= b->x0 - r || p->x >= b->x1 + r || p->z <= b->z0 - r ||
      p->z >= b->z1 + r)
    return false;
  push_out(p, v, b->x0 - r, b->x1 + r, b->z0 - r, b->z1 + r, 0xFu, bounce);
  return true;
}

bool park_walls(vec3_t *p, vec3_t *v, float r, float bounce) {
  bool hit = false;
  /* Park bounds. */
  const float lim = PARK_HALF - r;
  if (p->x > lim || p->x < -lim) {
    p->x = p->x > 0.0f ? lim : -lim;
    v->x = -v->x * bounce;
    hit = true;
  }
  if (p->z > lim || p->z < -lim) {
    p->z = p->z > 0.0f ? lim : -lim;
    v->z = -v->z * bounce;
    hit = true;
  }
  hit |= box_wall(&k_ledge, p, v, r, bounce);
  hit |= box_wall(&k_rail, p, v, r, bounce);
  /* Ramp block: its cross-section is the rectangle under the deck height
   * minus the disc of the transition. A point deeper than STEP_HEIGHT into
   * it is pushed out through a side or the back (never the front: that's
   * the riding surface). */
  float dy, dz, d = qp_axis_dist(*p, &dy, &dz);
  if (p->z < PARK_QP_Z && p->z > QP_BACK_Z - r &&
      absf(p->x) < PARK_QP_HALF_W + r && p->y < PARK_QP_R - STEP_HEIGHT &&
      d > PARK_QP_R + STEP_HEIGHT) {
    push_out(p, v, -PARK_QP_HALF_W - r, PARK_QP_HALF_W + r, QP_BACK_Z - r,
             PARK_QP_Z, 0x7u, bounce);
    hit = true;
  }
  return hit;
}

void park_lip_assist(int id, vec3_t *p, vec3_t *v) {
  if (id != SURF_RAMP || p->y < PARK_QP_R - 0.05f) return;
  if (p->z < QP_COPING_Z + LIP_ASSIST) p->z = QP_COPING_Z + LIP_ASSIST;
  if (v->z < 0.0f) v->z = 0.0f;
}

static bool box_solid(const box_t *b, vec3_t p, float m) {
  return p.x > b->x0 - m && p.x < b->x1 + m && p.z > b->z0 - m &&
         p.z < b->z1 + m && p.y < b->top + m;
}

bool park_solid(vec3_t p, float m) {
  if (p.y < m) return true;
  if (box_solid(&k_ledge, p, m) || box_solid(&k_rail, p, m)) return true;
  float dy, dz, d = qp_axis_dist(p, &dy, &dz);
  return absf(p.x) < PARK_QP_HALF_W + m && p.z < PARK_QP_Z + m &&
         p.z > QP_BACK_Z - m && p.y < PARK_QP_R + m && d > PARK_QP_R - m;
}
