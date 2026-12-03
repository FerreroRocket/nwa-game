#include "park.h"

#include "tuning.h"

/* The arithmetic here deliberately matches the hand-written colliders of
 * the original test park operation for operation, so the lab level gives
 * bit-identical physics (its replays and goldens are unchanged). */

static const level_t *s_lv = &k_level_lab;
uint32_t park_stat_tests;

void park_set_level(const level_t *lv) { s_lv = lv; }
const level_t *park_level(void) { return s_lv; }

static float absf(float v) { return v < 0.0f ? -v : v; }

/* ------------------------------------------------------------- the grid */

static int cell_of(vec3_t p) {
  const level_t *lv = s_lv;
  int ix = (int)((p.x - lv->x0) / lv->cell);
  int iz = (int)((p.z - lv->z0) / lv->cell);
  /* (int) truncates toward zero: anything left of the grid is cell 0. */
  if (p.x < lv->x0) ix = 0;
  if (p.z < lv->z0) iz = 0;
  if (ix >= lv->gw) ix = lv->gw - 1;
  if (iz >= lv->gh) iz = lv->gh - 1;
  return iz * lv->gw + ix;
}

static int cols_near(vec3_t p, const uint16_t **idx) {
  int c = cell_of(p);
  uint16_t a = s_lv->col_start[c], b = s_lv->col_start[c + 1];
  *idx = s_lv->items + a;
  return b - a;
}

int park_segs_near(vec3_t p, const uint16_t **idx) {
  int c = cell_of(p);
  uint16_t a = s_lv->seg_start[c], b = s_lv->seg_start[c + 1];
  *idx = s_lv->items + a;
  return b - a;
}

int park_seg_count(void) { return s_lv->n_segs; }

park_seg_t park_seg(int i) {
  const lvl_seg_t *s = &s_lv->segs[i];
  park_seg_t g = {{s->ax, s->ay, s->az}, {s->bx, s->by, s->bz}, s->flags};
  return g;
}

/* ------------------------------------------------- quarter pipe geometry */

/* A quarter pipe (or corner) in its own frame: `lz` runs from the foot
 * (0) toward the front (+; the ramp's body is at lz < 0), dy is the height
 * above the transition's axis. */
typedef struct {
  float lz, dy, d; /* d: distance from the axis */
} qp_local_t;

/* Coordinate along the facing axis, and +1/-1 for which way the front is
 * in world coordinates. */
static float qp_axis(const lvl_col_t *c, vec3_t p, float *sign) {
  switch (c->dir) {
    case DIR_S: *sign = 1.0f; return p.z;
    case DIR_N: *sign = -1.0f; return p.z;
    case DIR_E: *sign = 1.0f; return p.x;
    default: *sign = -1.0f; return p.x;
  }
}

static bool qp_along_in(const lvl_col_t *c, vec3_t p, float m) {
  if (c->dir == DIR_S || c->dir == DIR_N)
    return p.x >= c->x0 - m && p.x <= c->x1 + m;
  return p.z >= c->z0 - m && p.z <= c->z1 + m;
}

/* A quarter pipe on a slope (k != 0) as the level one it is at p: its
 * base and top raised for p's place along it. Anything else as is. */
static const lvl_col_t *qp_at(const lvl_col_t *c, vec3_t p, lvl_col_t *tmp) {
  if (c->kind != COL_QP || c->k == 0.0f) return c;
  *tmp = *c;
  float u = c->dir == DIR_S || c->dir == DIR_N ? p.x - c->x0 : p.z - c->z0;
  tmp->y0 += c->k * u;
  tmp->y1 += c->k * u;
  return tmp;
}

/* A sloped quarter pipe's surface normal from the level one's: tilted
 * back along the slope (rise k per metre along the ramp). */
static vec3_t qp_tilt_normal(const lvl_col_t *c, vec3_t n) {
  if (c->kind != COL_QP || c->k == 0.0f) return n;
  vec3_t along = c->dir == DIR_S || c->dir == DIR_N ? v3(1.0f, 0.0f, 0.0f)
                                                    : v3(0.0f, 0.0f, 1.0f);
  return v3_normalize(v3_sub(n, v3_scale(along, c->k * n.y)));
}

static qp_local_t qp_local(const lvl_col_t *c, vec3_t p) {
  qp_local_t q;
  float sign, w = qp_axis(c, p, &sign);
  q.dy = p.y - (c->y0 + c->r);
  q.lz = sign > 0.0f ? w - c->a : c->a - w;
  q.d = m_sqrtf(q.dy * q.dy + q.lz * q.lz);
  return q;
}

/* World vector from local (along the front, up). */
static vec3_t qp_world_dir(const lvl_col_t *c, float front, float up) {
  switch (c->dir) {
    case DIR_S: return v3(0.0f, up, front);
    case DIR_N: return v3(0.0f, up, -front);
    case DIR_E: return v3(front, up, 0.0f);
    default: return v3(-front, up, 0.0f);
  }
}

/* World point on the line of the transition at local depth lz, height y,
 * keeping p's coordinate along the ramp. */
static vec3_t qp_world_point(const lvl_col_t *c, vec3_t p, float lz, float y) {
  switch (c->dir) {
    case DIR_S: return v3(p.x, y, c->a + lz);
    case DIR_N: return v3(p.x, y, c->a - lz);
    case DIR_E: return v3(c->a + lz, y, p.z);
    default: return v3(c->a - lz, y, p.z);
  }
}

/* Corner: radial frame round the axis (a, b). lz = foot radius - rho. */
static bool corner_local(const lvl_col_t *c, vec3_t p, qp_local_t *q,
                         float *ux, float *uz, float *rho) {
  float dx = p.x - c->a, dz = p.z - c->b;
  unsigned quad = dx >= 0.0f ? (dz <= 0.0f ? 1u : 2u) : (dz >= 0.0f ? 4u : 8u);
  if (!(c->dir & quad)) return false;
  float rr = m_sqrtf(dx * dx + dz * dz);
  if (rr < 1e-4f) return false;
  *rho = rr;
  *ux = dx / rr;
  *uz = dz / rr;
  q->dy = p.y - (c->y0 + c->r);
  q->lz = c->c - rr;
  q->d = m_sqrtf(q->dy * q->dy + q->lz * q->lz);
  return true;
}

bool park_in_hole(vec3_t p) {
  for (int i = 0; i < s_lv->n_holes; i++) {
    const lvl_hole_t *h = &s_lv->holes[i];
    if (p.x > h->x0 && p.x < h->x1 && p.z > h->z0 && p.z < h->z1) return true;
  }
  return false;
}

/* -------------------------------------------------------------- surfaces */

static bool box_top(const lvl_col_t *b, int id, vec3_t p, park_hit_t *hit) {
  if (p.x < b->x0 || p.x > b->x1 || p.z < b->z0 || p.z > b->z1) return false;
  hit->id = id;
  hit->point = v3(p.x, b->y1, p.z);
  hit->normal = v3(0.0f, 1.0f, 0.0f);
  hit->dist = p.y - b->y1;
  return true;
}

/* Slope: unit rise direction (ux, uz), the height at p, and the run. */
static float slope_height(const lvl_col_t *s, float x, float z, float *ux,
                          float *uz, float *run) {
  float t;
  switch (s->dir) {
    case DIR_N: *ux = 0.0f; *uz = -1.0f; *run = s->z1 - s->z0;
      t = (s->z1 - z) / *run; break;
    case DIR_S: *ux = 0.0f; *uz = 1.0f; *run = s->z1 - s->z0;
      t = (z - s->z0) / *run; break;
    case DIR_E: *ux = 1.0f; *uz = 0.0f; *run = s->x1 - s->x0;
      t = (x - s->x0) / *run; break;
    default: *ux = -1.0f; *uz = 0.0f; *run = s->x1 - s->x0;
      t = (s->x1 - x) / *run; break;
  }
  return s->y0 + (s->y1 - s->y0) * t;
}

static bool slope_top(const lvl_col_t *s, int id, vec3_t p, park_hit_t *hit) {
  if (p.x < s->x0 || p.x > s->x1 || p.z < s->z0 || p.z > s->z1) return false;
  float ux, uz, run, h = slope_height(s, p.x, p.z, &ux, &uz, &run);
  float rise = s->y1 - s->y0, len = m_sqrtf(rise * rise + run * run);
  vec3_t n = v3(-ux * rise / len, run / len, -uz * rise / len);
  float dist = (p.y - h) * n.y; /* the vertical offset, along the normal */
  hit->id = id;
  hit->normal = n;
  hit->point = v3_sub(p, v3_scale(n, dist));
  hit->dist = dist;
  return true;
}

/* The transition (part 0) and vert (part 2) of a quarter pipe or corner,
 * given its local frame; `world` maps local directions/points out. */
static bool trans_hit(const lvl_col_t *c, qp_local_t q, int part,
                      park_hit_t *hit, float *nf, float *nu, float *lz_pt,
                      float *y_pt) {
  if (part == PART_TOP) {
    /* Only the quadrant below the axis and behind the foot; not near the
     * axis itself, where the direction is meaningless; and only up to the
     * coping. */
    if (q.dy > 0.0f || q.lz > 0.0f || q.d < 0.3f) return false;
    if (c->h < c->r && c->r + q.dy / q.d * c->r > c->h) return false;
    *nf = -q.lz / q.d;
    *nu = -q.dy / q.d;
    *y_pt = c->r + q.dy / q.d * c->r; /* above y0 */
    *lz_pt = q.lz / q.d * c->r;
    hit->dist = c->r - q.d;
    return true;
  }
  /* Vert: the wall at lz = -r from the top of the arc to the coping. */
  if (c->h <= c->r || q.dy < 0.0f || q.dy > c->h - c->r) return false;
  *nf = 1.0f;
  *nu = 0.0f;
  *y_pt = c->r + q.dy;
  *lz_pt = -c->r;
  hit->dist = q.lz + c->r;
  return true;
}

static bool col_surface(int ci, int part, vec3_t p, park_hit_t *hit) {
  lvl_col_t tmp;
  const lvl_col_t *c = qp_at(&s_lv->cols[ci], p, &tmp);
  int id = park_surface_id(ci, part);
  park_stat_tests++;
  switch (c->kind) {
    case COL_BOX:
      return part == PART_TOP && box_top(c, id, p, hit);
    case COL_SLOPE:
      return part == PART_TOP && slope_top(c, id, p, hit);
    case COL_QP: {
      if (!qp_along_in(c, p, 0.0f)) return false;
      if (part == PART_DECK) {
        float sign, w = qp_axis(c, p, &sign);
        float lo = c->b < c->c ? c->b : c->c, hi = c->b < c->c ? c->c : c->b;
        if (w > hi || w < lo) return false;
        hit->id = id;
        hit->point = v3(p.x, c->y0 + c->h, p.z);
        hit->normal = qp_tilt_normal(c, v3(0.0f, 1.0f, 0.0f));
        hit->dist = p.y - (c->y0 + c->h);
        return true;
      }
      qp_local_t q = qp_local(c, p);
      float nf, nu, lz, y;
      if (!trans_hit(c, q, part, hit, &nf, &nu, &lz, &y)) return false;
      hit->id = id;
      hit->normal = qp_tilt_normal(c, qp_world_dir(c, nf, nu));
      hit->point = qp_world_point(c, p, lz, c->y0 + y);
      return true;
    }
    case COL_CORNER: {
      qp_local_t q;
      float ux, uz, rho;
      if (p.x < c->x0 || p.x > c->x1 || p.z < c->z0 || p.z > c->z1)
        return false;
      if (!corner_local(c, p, &q, &ux, &uz, &rho)) return false;
      if (part == PART_DECK) {
        /* The square round the coping, flat at the coping's height. */
        float ext = c->h >= c->r ? c->r
                                 : m_sqrtf(c->r * c->r -
                                           (c->r - c->h) * (c->r - c->h));
        if (rho < c->c + ext) return false;
        hit->id = id;
        hit->point = v3(p.x, c->y0 + c->h, p.z);
        hit->normal = v3(0.0f, 1.0f, 0.0f);
        hit->dist = p.y - (c->y0 + c->h);
        return true;
      }
      float nf, nu, lz, y;
      if (!trans_hit(c, q, part, hit, &nf, &nu, &lz, &y)) return false;
      /* "Front" is toward the axis. */
      float rp = c->c - lz;
      hit->id = id;
      hit->normal = v3(-ux * nf, nu, -uz * nf);
      hit->point = v3(c->a + ux * rp, c->y0 + y, c->b + uz * rp);
      return true;
    }
    default:
      return false;
  }
}

bool park_surface(int id, vec3_t p, park_hit_t *hit) {
  if (id == SURF_GROUND) {
    if (park_in_hole(p)) return false;
    hit->id = id;
    hit->point = v3(p.x, 0.0f, p.z);
    hit->normal = v3(0.0f, 1.0f, 0.0f);
    hit->dist = p.y;
    return true;
  }
  if (id < 1) return false;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols) return false;
  return col_surface(ci, part, p, hit);
}

int park_surfaces(vec3_t p, park_hit_t *hits, int max) {
  int n = 0;
  if (max < 1) return 0;
  if (park_surface(SURF_GROUND, p, &hits[n])) n++;
  const uint16_t *idx;
  int k = cols_near(p, &idx);
  for (int i = 0; i < k; i++) {
    const lvl_col_t *c = &s_lv->cols[idx[i]];
    int parts = c->kind == COL_QP ? 3 : c->kind == COL_CORNER ? 3 : 1;
    for (int part = 0; part < parts && n < max; part++)
      if (col_surface(idx[i], part, p, &hits[n])) n++;
  }
  return n;
}

surf_kind_t park_surface_kind(int id) {
  if (id == SURF_GROUND) return SURFK_GROUND;
  if (id < 1) return SURFK_NONE;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols) return SURFK_NONE;
  switch (s_lv->cols[ci].kind) {
    case COL_BOX: return SURFK_FLAT;
    case COL_SLOPE: return SURFK_SLOPE;
    default:
      return part == PART_TOP ? SURFK_TRANS
             : part == PART_DECK ? SURFK_FLAT
                                 : SURFK_VERT;
  }
}

/* ----------------------------------------------------------------- walls */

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

static bool in_rect(vec3_t p, float x0, float x1, float z0, float z1) {
  return !(p.x <= x0 || p.x >= x1 || p.z <= z0 || p.z >= z1);
}

static bool col_wall(const lvl_col_t *c, vec3_t *p, vec3_t *v, float r,
                     float bounce) {
  if (!c->walls) return false;
  lvl_col_t tmp;
  c = qp_at(c, *p, &tmp);
  park_stat_tests++;
  /* The footprint grown by r, but only on the sides that are walls: a
   * point beyond an open side (a slope's low end) is never pushed. */
  const float gx0 = c->x0 - ((c->walls & 1u) ? r : 0.0f);
  const float gx1 = c->x1 + ((c->walls & 2u) ? r : 0.0f);
  const float gz0 = c->z0 - ((c->walls & 4u) ? r : 0.0f);
  const float gz1 = c->z1 + ((c->walls & 8u) ? r : 0.0f);
  switch (c->kind) {
    case COL_BOX:
      if (p->y >= c->y1 - STEP_HEIGHT) return false;
      if (c->y0 > 0.0f && p->y < c->y0 - 1.5f) return false;
      if (!in_rect(*p, gx0, gx1, gz0, gz1)) return false;
      push_out(p, v, gx0, gx1, gz0, gz1, c->walls, bounce);
      return true;
    case COL_SLOPE: {
      if (!in_rect(*p, gx0, gx1, gz0, gz1)) return false;
      float x = p->x < c->x0 ? c->x0 : p->x > c->x1 ? c->x1 : p->x;
      float z = p->z < c->z0 ? c->z0 : p->z > c->z1 ? c->z1 : p->z;
      float ux, uz, run;
      if (p->y >= slope_height(c, x, z, &ux, &uz, &run) - STEP_HEIGHT)
        return false;
      push_out(p, v, gx0, gx1, gz0, gz1, c->walls, bounce);
      return true;
    }
    case COL_QP: {
      /* The block: its cross-section is the rectangle under the coping
       * height minus the disc of the transition (plus, with vert, the
       * space in front of the vert wall). A point deeper than STEP_HEIGHT
       * into it is pushed out through a side or the back (never the
       * front: that's the riding surface). */
      qp_local_t q = qp_local(c, *p);
      bool inside = q.d > c->r + STEP_HEIGHT;
      if (c->h > c->r && q.dy > 0.0f) inside = q.lz < -c->r - STEP_HEIGHT;
      float sign, w = qp_axis(c, *p, &sign);
      bool depth_in = sign > 0.0f ? (w < c->a && w > c->c - r)
                                  : (w > c->a && w < c->c + r);
      bool along_in = c->dir == DIR_S || c->dir == DIR_N
                          ? absf(p->x - (c->x0 + c->x1) * 0.5f) <
                                (c->x1 - c->x0) * 0.5f + r
                          : absf(p->z - (c->z0 + c->z1) * 0.5f) <
                                (c->z1 - c->z0) * 0.5f + r;
      if (depth_in && along_in && p->y < c->y0 + c->h - STEP_HEIGHT &&
          inside) {
        float x0 = c->x0 - r, x1 = c->x1 + r, z0 = c->z0 - r, z1 = c->z1 + r;
        /* The front edge is the foot itself (not grown). */
        switch (c->dir) {
          case DIR_S: z1 = c->a; break;
          case DIR_N: z0 = c->a; break;
          case DIR_E: x1 = c->a; break;
          default: x0 = c->a; break;
        }
        push_out(p, v, x0, x1, z0, z1, c->walls, bounce);
        return true;
      }
      return false;
    }
    case COL_CORNER: {
      /* Only the solid deck beyond the coping blocks, through the sides
       * of the square in `walls` (the bowl's outside). */
      if (p->y >= c->y0 + c->h - STEP_HEIGHT) return false;
      if (!in_rect(*p, c->x0 - r, c->x1 + r, c->z0 - r, c->z1 + r))
        return false;
      float dx = p->x - c->a, dz = p->z - c->b;
      float ext = c->h >= c->r ? c->r
                               : m_sqrtf(c->r * c->r - (c->r - c->h) * (c->r - c->h));
      float rc = c->c + ext + STEP_HEIGHT;
      if (dx * dx + dz * dz < rc * rc) return false;
      push_out(p, v, c->x0 - r, c->x1 + r, c->z0 - r, c->z1 + r, c->walls,
               bounce);
      return true;
    }
    default:
      return false;
  }
}

bool park_walls(vec3_t *p, vec3_t *v, float r, float bounce) {
  const level_t *lv = s_lv;
  bool hit = false;
  /* Level bounds: a soft wall behind the scenery at the edge. It stops
   * the motion into it (no bounce) and never counts as a hit, so it is
   * never a bail: you slide along it. */
  const float xhi = lv->x1 - r, xlo = lv->x0 + r;
  const float zhi = lv->z1 - r, zlo = lv->z0 + r;
  if (p->x > xhi || p->x < xlo) {
    p->x = p->x > xhi ? xhi : xlo;
    if ((p->x == xhi) == (v->x > 0.0f)) v->x = 0.0f;
  }
  if (p->z > zhi || p->z < zlo) {
    p->z = p->z > zhi ? zhi : zlo;
    if ((p->z == zhi) == (v->z > 0.0f)) v->z = 0.0f;
  }
  const uint16_t *idx;
  int k = cols_near(*p, &idx);
  for (int i = 0; i < k; i++)
    hit |= col_wall(&lv->cols[idx[i]], p, v, r, bounce);
  return hit;
}

float park_surface_radius(int id) {
  if (id < 1) return 0.0f;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols || part == PART_DECK) return 0.0f;
  const lvl_col_t *c = &s_lv->cols[ci];
  return c->kind == COL_QP || c->kind == COL_CORNER ? c->r : 0.0f;
}

bool park_pump_wall(int id) {
  if (id < 1) return false;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols || part == PART_DECK) return false;
  const lvl_col_t *c = &s_lv->cols[ci];
  return (c->kind == COL_QP || c->kind == COL_CORNER) &&
         c->h >= PARK_WALL_MIN_H * c->r;
}

bool park_surface_coping(int id, vec3_t p, float *y, float *h) {
  if (id < 1) return false;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols || part == PART_DECK) return false;
  const lvl_col_t *c0 = &s_lv->cols[ci];
  if (c0->kind != COL_QP && c0->kind != COL_CORNER) return false;
  lvl_col_t tmp;
  const lvl_col_t *c = qp_at(c0, p, &tmp);
  *y = c->y0 + c->h;
  *h = c->h;
  return true;
}

bool park_lip_assist(int id, vec3_t *p, vec3_t *v) {
  if (id < 1) return false;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols || part == PART_DECK) return false;
  lvl_col_t tmp;
  const lvl_col_t *c = qp_at(&s_lv->cols[ci], *p, &tmp);
  if (c->h < c->r || p->y < c->y0 + c->h - 0.05f) return false;
  if (c->kind == COL_QP) {
    switch (c->dir) {
      case DIR_S:
        if (p->z < c->b + LIP_ASSIST) p->z = c->b + LIP_ASSIST;
        if (v->z < 0.0f) v->z = 0.0f;
        break;
      case DIR_N:
        if (p->z > c->b - LIP_ASSIST) p->z = c->b - LIP_ASSIST;
        if (v->z > 0.0f) v->z = 0.0f;
        break;
      case DIR_E:
        if (p->x < c->b + LIP_ASSIST) p->x = c->b + LIP_ASSIST;
        if (v->x < 0.0f) v->x = 0.0f;
        break;
      default:
        if (p->x > c->b - LIP_ASSIST) p->x = c->b - LIP_ASSIST;
        if (v->x > 0.0f) v->x = 0.0f;
        break;
    }
  } else if (c->kind == COL_CORNER) {
    float dx = p->x - c->a, dz = p->z - c->b;
    float rho = m_sqrtf(dx * dx + dz * dz);
    if (rho < 1e-4f) return false;
    float ux = dx / rho, uz = dz / rho, top = c->c + c->r - LIP_ASSIST;
    if (rho > top) {
      p->x = c->a + ux * top;
      p->z = c->b + uz * top;
    }
    float out = v->x * ux + v->z * uz;
    if (out > 0.0f) {
      v->x -= ux * out;
      v->z -= uz * out;
    }
  } else {
    return false;
  }
  return true;
}

void park_lip_guide(int lip_id, vec3_t *p, vec3_t *v, vec3_t prev,
                    float *yaw) {
  *yaw = 0.0f;
  if (lip_id < 1) return;
  int li = (lip_id - 1) / PARTS;
  if (li >= s_lv->n_cols) return;
  lvl_col_t ltmp, tmp;
  const lvl_col_t *lip = qp_at(&s_lv->cols[li], *p, &ltmp);
  const float top = lip->y0 + lip->h;
  if (p->y < top - 0.05f) return;
  const uint16_t *idx;
  int k = cols_near(*p, &idx);
  for (int i = 0; i < k; i++) {
    const lvl_col_t *c = qp_at(&s_lv->cols[idx[i]], *p, &tmp);
    if (c->h < c->r) continue;
    float d = c->y0 + c->h - top;
    if (d > 0.05f || d < -0.05f) continue;
    if (c->kind == COL_QP) {
      if (!qp_along_in(c, *p, 0.0f)) continue;
      float sign, w = qp_axis(c, *p, &sign);
      /* over the transition or the deck (not out in front of the foot) */
      if (sign > 0.0f ? (w > c->a || w < c->c) : (w < c->a || w > c->c))
        continue;
      switch (c->dir) {
        case DIR_S:
          if (p->z < c->b + LIP_ASSIST) p->z = c->b + LIP_ASSIST;
          if (v->z < 0.0f) v->z = 0.0f;
          break;
        case DIR_N:
          if (p->z > c->b - LIP_ASSIST) p->z = c->b - LIP_ASSIST;
          if (v->z > 0.0f) v->z = 0.0f;
          break;
        case DIR_E:
          if (p->x < c->b + LIP_ASSIST) p->x = c->b + LIP_ASSIST;
          if (v->x < 0.0f) v->x = 0.0f;
          break;
        default:
          if (p->x > c->b - LIP_ASSIST) p->x = c->b - LIP_ASSIST;
          if (v->x > 0.0f) v->x = 0.0f;
          break;
      }
      return;
    }
    if (c->kind == COL_CORNER) {
      if (p->x < c->x0 || p->x > c->x1 || p->z < c->z0 || p->z > c->z1)
        continue;
      qp_local_t q;
      float ux, uz, rho;
      if (!corner_local(c, *p, &q, &ux, &uz, &rho)) continue;
      if (rho < c->c) continue; /* over the flat */
      /* Turn with the curve: the change in direction from the axis. */
      float px = prev.x - c->a, pz = prev.z - c->b;
      float pr = m_sqrtf(px * px + pz * pz);
      if (pr > 1e-3f) {
        px /= pr;
        pz /= pr;
        float a = m_atan2f(pz * ux - px * uz, px * ux + pz * uz);
        float cs = m_cosf(a), sn = m_sinf(a);
        /* about +y: x' = x cos + z sin, z' = -x sin + z cos (left turn
         * for a > 0, as v3_rotate about +y) */
        float vx = v->x * cs + v->z * sn, vz = -v->x * sn + v->z * cs;
        v->x = vx;
        v->z = vz;
        *yaw = a;
      }
      float rc = c->c + c->r - LIP_ASSIST;
      if (rho > rc) {
        p->x = c->a + ux * rc;
        p->z = c->b + uz * rc;
      }
      float out = v->x * ux + v->z * uz;
      if (out > 0.0f) {
        v->x -= ux * out;
        v->z -= uz * out;
      }
      return;
    }
  }
}

bool park_drop_in(int from_id, vec3_t p, park_hit_t *hit) {
  if (from_id < 1) return false;
  int ci = (from_id - 1) / PARTS, part = (from_id - 1) % PARTS;
  if (ci >= s_lv->n_cols || part != PART_DECK) return false;
  lvl_col_t tmp;
  const lvl_col_t *c = qp_at(&s_lv->cols[ci], p, &tmp);
  if (c->h < c->r) return false;
  vec3_t q = v3(p.x, c->y0 + c->h - 0.05f, p.z);
  if (c->kind == COL_QP) {
    float sign, w = qp_axis(c, p, &sign);
    if (sign > 0.0f ? w <= c->b : w >= c->b) return false; /* on the deck */
  } else if (c->kind == COL_CORNER) {
    float dx = p.x - c->a, dz = p.z - c->b;
    float rc = c->c + c->r;
    if (dx * dx + dz * dz >= rc * rc) return false;
  } else {
    return false;
  }
  int top = c->h > c->r ? PART_VERT : PART_TOP;
  return col_surface(ci, top, q, hit);
}

/* ------------------------------------------------------------- solidity */

static bool col_solid(const lvl_col_t *c, vec3_t p, float m) {
  park_stat_tests++;
  lvl_col_t tmp;
  c = qp_at(c, p, &tmp);
  switch (c->kind) {
    case COL_BOX:
      return p.x > c->x0 - m && p.x < c->x1 + m && p.z > c->z0 - m &&
             p.z < c->z1 + m && p.y < c->y1 + m &&
             (c->y0 <= 0.0f || p.y > c->y0 - m);
    case COL_SLOPE: {
      if (!(p.x > c->x0 - m && p.x < c->x1 + m && p.z > c->z0 - m &&
            p.z < c->z1 + m))
        return false;
      float x = p.x < c->x0 ? c->x0 : p.x > c->x1 ? c->x1 : p.x;
      float z = p.z < c->z0 ? c->z0 : p.z > c->z1 ? c->z1 : p.z;
      float ux, uz, run;
      return p.y < slope_height(c, x, z, &ux, &uz, &run) + m;
    }
    case COL_QP: {
      qp_local_t q = qp_local(c, p);
      float sign, w = qp_axis(c, p, &sign);
      bool depth_in = sign > 0.0f ? (w < c->a + m && w > c->c - m)
                                  : (w > c->a - m && w < c->c + m);
      bool along_in = c->dir == DIR_S || c->dir == DIR_N
                          ? absf(p.x - (c->x0 + c->x1) * 0.5f) <
                                (c->x1 - c->x0) * 0.5f + m
                          : absf(p.z - (c->z0 + c->z1) * 0.5f) <
                                (c->z1 - c->z0) * 0.5f + m;
      if (!(along_in && depth_in && p.y < c->y0 + c->h + m)) return false;
      if (c->h > c->r && q.dy > 0.0f) return q.lz < -c->r + m;
      return q.d > c->r - m;
    }
    case COL_CORNER: {
      qp_local_t q;
      float ux, uz, rho;
      if (p.x <= c->x0 - m || p.x >= c->x1 + m || p.z <= c->z0 - m ||
          p.z >= c->z1 + m)
        return false;
      if (p.y >= c->y0 + c->h + m || !corner_local(c, p, &q, &ux, &uz, &rho))
        return false;
      if (q.lz > m) return false; /* in front of the foot */
      if (c->h > c->r && q.dy > 0.0f) return q.lz < -c->r + m;
      return q.d > c->r - m;
    }
    default:
      return false;
  }
}

bool park_solid(vec3_t p, float m) {
  if (p.y < m && !park_in_hole(p)) return true;
  const uint16_t *idx;
  int k = cols_near(p, &idx);
  for (int i = 0; i < k; i++)
    if (col_solid(&s_lv->cols[idx[i]], p, m)) return true;
  return false;
}
