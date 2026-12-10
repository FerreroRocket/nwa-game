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

/* A tube's shell: solid this far out of its riding surface; a point that
 * got deeper than the slack through it is put back (park_walls). */
#define PARK_SHELL_SLACK 0.1f
#define PARK_SHELL 1.0f

static bool sweep_tube_inside(const lvl_col_t *c, vec3_t p, float m);
static bool sweep_hole(const lvl_col_t *c, vec3_t p);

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
  if (c->kind != COL_QP || (c->k == 0.0f && !c->shape)) return c;
  *tmp = *c;
  const bool along_x = c->dir == DIR_S || c->dir == DIR_N;
  float u = along_x ? p.x - c->x0 : p.z - c->z0;
  tmp->y0 += c->k * u;
  tmp->y1 += c->k * u;
  if (c->shape) {
    /* Lofted: the radius and height at u (held at the ends), and the
     * coping where that puts it. */
    const float len = along_x ? c->x1 - c->x0 : c->z1 - c->z0;
    const float uc = u < 0.0f ? 0.0f : u > len ? len : u;
    tmp->r = c->r + c->shape->dr * uc;
    tmp->h = c->h + c->shape->dh * uc;
    tmp->y1 = tmp->y0 + tmp->h;
    const float d = tmp->r - tmp->h;
    const float ext = tmp->h >= tmp->r ? tmp->r : m_sqrtf(tmp->r * tmp->r - d * d);
    tmp->b = c->dir == DIR_S || c->dir == DIR_E ? c->a - ext : c->a + ext;
  }
  return tmp;
}

/* A sloped quarter pipe's surface normal from the level one's: tilted
 * back along the slope (rise k per metre along the ramp); a lofted one's
 * (radius changing dr per metre) tilted along it by dr times how far up
 * the transition it is (1 - the normal's up, local). */
static vec3_t qp_tilt_normal(const lvl_col_t *c, vec3_t n) {
  if (c->kind != COL_QP || (c->k == 0.0f && !c->shape)) return n;
  vec3_t along = c->dir == DIR_S || c->dir == DIR_N ? v3(1.0f, 0.0f, 0.0f)
                                                    : v3(0.0f, 0.0f, 1.0f);
  if (c->shape && c->shape->dr != 0.0f && n.y < 1.0f)
    n = v3_add(n, v3_scale(along, c->shape->dr * (1.0f - n.y)));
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

/* ------------------------------------------------------- pipes, loops */

/* A point in a pipe's or loop's frame: t along the axis from its start,
 * q the rest (square to the axis), d = |q|. */
typedef struct {
  float t, d;
  vec3_t q;
} tube_local_t;

static tube_local_t tube_local(const lvl_shape_t *e, vec3_t p) {
  tube_local_t l;
  const vec3_t o = v3(e->ox, e->oy, e->oz), ax = v3(e->dx, e->dy, e->dz);
  const vec3_t rel = v3_sub(p, o);
  l.t = v3_dot(rel, ax);
  l.q = v3_sub(rel, v3_scale(ax, l.t));
  l.d = v3_length(l.q);
  return l;
}

/* A pipe's radius at t, and its slope (radius change per metre). */
static float pipe_radius(const lvl_shape_t *e, float t, float *slope) {
  *slope = (e->r1 - e->r0) / e->len;
  return e->r0 + *slope * t;
}

/* A loop: the angle round from the bottom (0 .. 2 pi, forward first),
 * and the band's middle (along the axis) there. */
static vec3_t loop_fwd(const lvl_shape_t *e) {
  /* forward = up x axis (or axis x up): horizontal, square to the axis */
  vec3_t f = v3(e->dz, 0.0f, -e->dx);
  return e->flags & SHAPE_FWD_NEG ? v3_scale(f, -1.0f) : f;
}
static float loop_angle(const lvl_shape_t *e, vec3_t q) {
  const vec3_t f = loop_fwd(e);
  float a = m_atan2f(v3_dot(q, f), -q.y);
  if (a < 0.0f) a += 2.0f * M_PI_F;
  return a;
}
static float loop_mid(const lvl_shape_t *e, float a) {
  return e->offset * a * (1.0f / (2.0f * M_PI_F));
}

/* True if p is inside a pipe (in its length, inside its wall, above its
 * floor) by more than m: open space below the ground. */
static bool pipe_inside(const lvl_col_t *c, vec3_t p, float m) {
  const lvl_shape_t *e = c->shape;
  tube_local_t l = tube_local(e, p);
  if (l.t < 0.0f || l.t > e->len) return false;
  float slope, r = pipe_radius(e, l.t, &slope);
  if (l.d > r - m) return false;
  if (e->floor > 0.0f &&
      v3_dot(l.q, v3(e->wx, e->wy, e->wz)) > e->floor - m)
    return false;
  return true;
}

/* A pit's wall with a tunnel's mouth through it (a box carrying the
 * pipe's shape): open within the pipe's radius (at its nearest point along
 * it) plus slack of its axis. */
static bool box_hole(const lvl_col_t *c, vec3_t p, float slack) {
  const lvl_shape_t *e = c->shape;
  tube_local_t l = tube_local(e, p);
  const float t = l.t < 0.0f ? 0.0f : l.t > e->len ? e->len : l.t;
  float slope;
  return l.d < pipe_radius(e, t, &slope) + slack;
}

/* A loop's open space: inside its circle (it stands in a room). */
static bool loop_inside(const lvl_col_t *c, vec3_t p, float m) {
  const lvl_shape_t *e = c->shape;
  tube_local_t l = tube_local(e, p);
  return l.d < e->r0 - m && l.t > -e->width && l.t < e->offset + e->width;
}

/* p is in open space below the ground: inside a pipe or a loop listed
 * near it. */
static bool in_tube_space(vec3_t p, float m) {
  const uint16_t *idx;
  int k = cols_near(p, &idx);
  for (int i = 0; i < k; i++) {
    const lvl_col_t *c = &s_lv->cols[idx[i]];
    if (c->kind == COL_PIPE    ? pipe_inside(c, p, m)
        : c->kind == COL_LOOP  ? loop_inside(c, p, m)
        : c->kind == COL_SWEEP && sweep_tube_inside(c, p, m))
      return true;
  }
  return false;
}

bool park_underground(vec3_t p) {
  return p.y < PARK_UNDER_Y && !park_in_hole(p);
}

bool park_in_hole(vec3_t p) {
  for (int i = 0; i < s_lv->n_holes; i++) {
    const lvl_hole_t *h = &s_lv->holes[i];
    if (p.x > h->x0 && p.x < h->x1 && p.z > h->z0 && p.z < h->z1) return true;
  }
  /* within a channel's rim */
  const uint16_t *idx;
  int k = cols_near(p, &idx);
  for (int i = 0; i < k; i++) {
    const lvl_col_t *c = &s_lv->cols[idx[i]];
    if (c->kind == COL_SWEEP && sweep_hole(c, p)) return true;
  }
  return false;
}

/* --------------------------------------------------------------- sweeps */

/* A point in a sweep's frame: s along its path, w to the left of it, and
 * the path's unit tangent and left (in plan) there. */
typedef struct {
  float s, w;
  vec3_t t, l;
} sw_frame_t;

/* The cross-section at s (level.h lvl_station_t): y and its slope g,
 * the rest per side. */
typedef struct {
  float y, g, dr; /* dr: the change of r[0] per metre (a tube's cone) */
  float w[2], r[2], h[2], berm[2], run[2];
} sw_prof_t;

/* p in collider c's piece of its sweep's path (straight or an arc), or
 * within `ext` beyond the path's very start or end. */
static bool sweep_frame(const lvl_col_t *c, vec3_t p, float ext, sw_frame_t *f) {
  const lvl_sweep_t *sw = c->sweep;
  for (int i = c->i0; i < c->i1; i++) {
    const lvl_piece_t *pc = &sw->pieces[i];
    const float dx = p.x - pc->x, dz = p.z - pc->z;
    float u, w, tx, tz;
    if (pc->k == 0.0f) {
      u = dx * pc->hx + dz * pc->hz;
      w = dx * pc->hz - dz * pc->hx;
      tx = pc->hx;
      tz = pc->hz;
    } else {
      /* the centre is to the left (right for k < 0); the angle round it
       * from the start, + to the left, as the heading turns */
      const float sg = pc->k > 0.0f ? 1.0f : -1.0f, R = sg / pc->k;
      const float cx = pc->x + pc->hz * R * sg, cz = pc->z - pc->hx * R * sg;
      const float ax = pc->x - cx, az = pc->z - cz, bx = p.x - cx, bz = p.z - cz;
      const float rho = m_sqrtf(bx * bx + bz * bz);
      if (rho < 1e-3f) continue;
      const float a = m_atan2f(az * bx - ax * bz, ax * bx + az * bz);
      u = sg * a * R;
      w = sg * (R - rho);
      const float ca = m_cosf(a), sa = m_sinf(a);
      tx = pc->hx * ca + pc->hz * sa;
      tz = -pc->hx * sa + pc->hz * ca;
    }
    const float lo = i == 0 ? -ext : 0.0f;
    const float hi = i == sw->n_pieces - 1 ? pc->len + ext : pc->len;
    if (u < lo || u > hi) continue;
    f->s = pc->s0 + u;
    f->w = w;
    f->t = v3(tx, 0.0f, tz);
    f->l = v3(tz, 0.0f, -tx);
    return true;
  }
  return false;
}

/* The station before s: st[i].s <= s < st[i + 1].s (held at the ends;
 * at a step, the one after it). */
static int sweep_station(const lvl_sweep_t *sw, float s) {
  int lo = 0, hi = sw->n_stations - 1;
  while (hi - lo > 1) {
    const int mid = (lo + hi) / 2;
    if (sw->st[mid].s <= s) lo = mid;
    else hi = mid;
  }
  return lo;
}

static void sweep_prof(const lvl_sweep_t *sw, float s, sw_prof_t *o) {
  const int i = sweep_station(sw, s);
  const lvl_station_t *a = &sw->st[i], *b = &sw->st[i + 1];
  const float L = b->s - a->s;
  float t = L > 1e-6f ? (s - a->s) / L : 1.0f;
  if (t < 0.0f) t = 0.0f;
  if (t > 1.0f) t = 1.0f;
  const float t2 = t * t, t3 = t2 * t;
  o->y = (2.0f * t3 - 3.0f * t2 + 1.0f) * a->y + (t3 - 2.0f * t2 + t) * L * a->g +
         (3.0f * t2 - 2.0f * t3) * b->y + (t3 - t2) * L * b->g;
  o->g = L > 1e-6f ? (6.0f * t2 - 6.0f * t) / L * (a->y - b->y) +
                         (3.0f * t2 - 4.0f * t + 1.0f) * a->g +
                         (3.0f * t2 - 2.0f * t) * b->g
                   : b->g;
  o->dr = L > 1e-6f ? (b->r[0] - a->r[0]) / L : 0.0f;
  for (int k = 0; k < 2; k++) {
    o->w[k] = a->w[k] + (b->w[k] - a->w[k]) * t;
    o->r[k] = a->r[k] + (b->r[k] - a->r[k]) * t;
    o->h[k] = a->h[k] + (b->h[k] - a->h[k]) * t;
    o->berm[k] = a->berm[k] + (b->berm[k] - a->berm[k]) * t;
    o->run[k] = a->run[k] + (b->run[k] - a->run[k]) * t;
  }
}

/* A channel's side: how far out its arc reaches (ext), where its berm
 * ends (wb) and its whole width to the rim. */
static float chan_ext(float r, float h) {
  return h >= r ? r : m_sqrtf(r * r - (r - h) * (r - h));
}
static float chan_width(const sw_prof_t *pr, int k) {
  return pr->w[k] + chan_ext(pr->r[k], pr->h[k]) + pr->berm[k] + pr->run[k];
}

/* A sweep's local normal (lat: out to the side, along the cross-section;
 * up), tilted for its grade g along the path. */
static vec3_t sweep_normal(const sw_frame_t *f, vec3_t lat, float nw, float ny, float g) {
  vec3_t n = v3_add(v3_scale(lat, nw), v3(0.0f, ny, 0.0f));
  return v3_normalize(v3_sub(n, v3_scale(f->t, g * ny)));
}

/* A tube's axis point level with p (in the frame) and its direction. */
static void tube_axis(const sw_frame_t *f, const sw_prof_t *pr, vec3_t p,
                      vec3_t *a, vec3_t *d) {
  *a = v3(p.x - f->l.x * f->w, pr->y, p.z - f->l.z * f->w);
  *d = v3_normalize(v3_add(f->t, v3(0.0f, pr->g, 0.0f)));
}

/* p's offset from a tube's axis, square to it (q), its length, the
 * axis' direction (d) and down square to it (dn). A tube's floor (h[0]
 * below the axis, less than r[0]): a flat chord across it. */
static float tube_off(const sw_frame_t *f, const sw_prof_t *pr, vec3_t p, vec3_t *q,
                      vec3_t *d, vec3_t *dn) {
  vec3_t a;
  tube_axis(f, pr, p, &a, d);
  const vec3_t rel = v3_sub(p, a);
  *q = v3_sub(rel, v3_scale(*d, v3_dot(rel, *d)));
  *dn = v3_normalize(v3_add(v3(0.0f, -1.0f, 0.0f), v3_scale(*d, d->y)));
  return v3_length(*q);
}
static bool tube_floored(const sw_prof_t *pr) { return pr->h[0] < pr->r[0] - 0.01f; }

static bool sweep_surface(const lvl_col_t *c, int id, int part, vec3_t p,
                          park_hit_t *hit) {
  const lvl_sweep_t *sw = c->sweep;
  sw_frame_t f;
  if (!sweep_frame(c, p, 0.0f, &f)) return false;
  sw_prof_t pr;
  sweep_prof(sw, f.s, &pr);
  hit->id = id;
  if (sw->kind == SWEEP_TUBE) {
    vec3_t q, ax, dn;
    const float d = tube_off(&f, &pr, p, &q, &ax, &dn), r = pr.r[0], fl = pr.h[0];
    if (part == PART_DECK) {
      /* the flat floor */
      if (!tube_floored(&pr)) return false;
      const vec3_t side = v3_cross(ax, dn);
      const float sd = v3_dot(q, side);
      if (sd * sd > r * r - fl * fl) return false;
      hit->dist = fl - v3_dot(q, dn);
      hit->normal = v3_scale(dn, -1.0f);
      hit->point = v3_add(p, v3_scale(dn, hit->dist));
      return true;
    }
    if (part != PART_TOP || d < 0.3f) return false;
    /* outside it, on the ground over it (a shallow drain's top is 0.5 m
     * down): not in its wall (nor its shell, sweep_wall) */
    if (d > r && p.y > PARK_UNDER_Y && !park_in_hole(p)) return false;
    const vec3_t out = v3_scale(q, 1.0f / d);
    if (tube_floored(&pr) && v3_dot(out, dn) * r > fl) return false;
    /* the wall in the plane through the axis (a cone: tilted along it) */
    const float k = 1.0f / m_sqrtf(1.0f + pr.dr * pr.dr);
    hit->normal = v3_scale(v3_sub(v3_scale(ax, pr.dr), out), k);
    hit->dist = (r - d) * k;
    hit->point = v3_sub(p, v3_scale(hit->normal, hit->dist));
    return true;
  }
  if (sw->kind == SWEEP_STRIP) {
    if (part != PART_TOP || absf(f.w) > pr.w[0]) return false;
    hit->normal = sweep_normal(&f, f.l, 0.0f, 1.0f, pr.g);
    hit->dist = (p.y - pr.y) * hit->normal.y;
    hit->point = v3_sub(p, v3_scale(hit->normal, hit->dist));
    return true;
  }
  /* a channel: the side p is on */
  const int k = f.w >= 0.0f ? 0 : 1;
  const vec3_t lat = k == 0 ? f.l : v3_scale(f.l, -1.0f);
  const float uw = absf(f.w), fw = pr.w[k], r = pr.r[k], h = pr.h[k];
  const float ext = chan_ext(r, h), wb = fw + ext + pr.berm[k];
  float nw, ny, ys, uw_pt, g = pr.g;
  if (part == PART_DECK) {
    if (uw <= fw) {
      nw = 0.0f, ny = 1.0f, ys = pr.y;
    } else if (uw >= fw + ext && uw <= wb) {
      nw = 0.0f, ny = 1.0f, ys = pr.y + h;
    } else if (pr.run[k] > 0.0f && uw > wb && uw <= wb + pr.run[k]) {
      const float m = -(pr.y + h) / pr.run[k], q = 1.0f / m_sqrtf(1.0f + m * m);
      nw = -m * q, ny = q, ys = pr.y + h + (uw - wb) * m;
      g *= 1.0f - (uw - wb) / pr.run[k];
    } else {
      return false;
    }
    hit->normal = sweep_normal(&f, lat, nw, ny, g);
    hit->dist = (p.y - ys) * hit->normal.y;
    hit->point = v3_sub(p, v3_scale(hit->normal, hit->dist));
    return true;
  }
  const float dw = uw - fw, dy = p.y - (pr.y + r);
  float y_pt;
  if (part == PART_TOP) {
    const float d = m_sqrtf(dw * dw + dy * dy);
    if (dw < 0.0f || dy > 0.0f || d < 0.3f) return false;
    y_pt = r + dy / d * r;
    if (h < r && y_pt > h) return false;
    nw = -dw / d, ny = -dy / d;
    hit->dist = r - d;
    uw_pt = fw + dw / d * r;
  } else {
    if (h <= r || dy < 0.0f || dy > h - r) return false;
    nw = -1.0f, ny = 0.0f;
    y_pt = p.y - pr.y;
    hit->dist = fw + r - uw;
    uw_pt = fw + r;
  }
  hit->normal = sweep_normal(&f, lat, nw, ny, g);
  hit->point = v3(p.x + lat.x * (uw_pt - uw), pr.y + y_pt, p.z + lat.z * (uw_pt - uw));
  return true;
}

/* Inside a tunnel tube (by more than m): open space under the ground. */
static bool sweep_tube_inside(const lvl_col_t *c, vec3_t p, float m) {
  const lvl_sweep_t *sw = c->sweep;
  if (sw->kind != SWEEP_TUBE || !(sw->flags & SWEEP_UNDER)) return false;
  sw_frame_t f;
  if (!sweep_frame(c, p, 0.0f, &f)) return false;
  sw_prof_t pr;
  sweep_prof(sw, f.s, &pr);
  vec3_t q, ax, dn;
  if (tube_off(&f, &pr, p, &q, &ax, &dn) >= pr.r[0] - m) return false;
  return !tube_floored(&pr) || v3_dot(q, dn) < pr.h[0] - m;
}

/* Within a channel's rim (no ground there). */
static bool sweep_hole(const lvl_col_t *c, vec3_t p) {
  const lvl_sweep_t *sw = c->sweep;
  if (sw->kind != SWEEP_CHANNEL) return false;
  sw_frame_t f;
  if (!sweep_frame(c, p, 0.0f, &f)) return false;
  sw_prof_t pr;
  sweep_prof(sw, f.s, &pr);
  const int k = f.w >= 0.0f ? 0 : 1;
  return absf(f.w) < chan_width(&pr, k);
}

/* The height of a channel's surface at its cross-section point uw (on
 * side k); vert counts as the coping's height. */
static float chan_height(const sw_prof_t *pr, int k, float uw) {
  const float fw = pr->w[k], r = pr->r[k], h = pr->h[k];
  const float ext = chan_ext(r, h), wb = fw + ext + pr->berm[k];
  if (uw <= fw) return pr->y;
  if (uw < fw + ext) {
    const float dw = uw - fw;
    return pr->y + r - m_sqrtf(r * r - dw * dw > 0.0f ? r * r - dw * dw : 0.0f);
  }
  if (uw <= wb || pr->run[k] <= 0.0f) return pr->y + h;
  const float f = (uw - wb) / pr->run[k];
  return pr->y + h - (pr->y + h) * (f < 1.0f ? f : 1.0f);
}

static bool sweep_solid(const lvl_col_t *c, vec3_t p, float m) {
  const lvl_sweep_t *sw = c->sweep;
  sw_frame_t f;
  if (!sweep_frame(c, p, sw->kind == SWEEP_STRIP ? m : 0.0f, &f)) return false;
  sw_prof_t pr;
  sweep_prof(sw, f.s, &pr);
  if (sw->kind == SWEEP_TUBE) {
    vec3_t q, ax, dn;
    const float d = tube_off(&f, &pr, p, &q, &ax, &dn);
    if (d >= pr.r[0] + PARK_SHELL) return false;
    return d > pr.r[0] - m || (tube_floored(&pr) && v3_dot(q, dn) > pr.h[0] - m);
  }
  if (sw->kind == SWEEP_STRIP)
    return absf(f.w) < pr.w[0] + m && p.y < pr.y + m && p.y > pr.h[0] - m;
  const int k = f.w >= 0.0f ? 0 : 1;
  const float uw = absf(f.w);
  if (uw > chan_width(&pr, k)) return false;
  if (pr.h[k] > pr.r[k] && uw > pr.w[k] + pr.r[k] - m && p.y < pr.y + pr.h[k] + m)
    return true;
  return p.y < chan_height(&pr, k, uw) + m;
}

/* Walls: a channel's retaining walls and the ledges across it; a tube's
 * shell; a strip's sides (and ends, if walls). */
static bool sweep_wall(const lvl_col_t *c, vec3_t *p, vec3_t *v, float rad,
                       float bounce) {
  const lvl_sweep_t *sw = c->sweep;
  sw_frame_t f;
  if (!sweep_frame(c, *p, rad, &f)) return false;
  sw_prof_t pr;
  sweep_prof(sw, f.s, &pr);
  vec3_t out;
  float pen;
  if (sw->kind == SWEEP_TUBE) {
    vec3_t q, ax, dn;
    const float d = tube_off(&f, &pr, *p, &q, &ax, &dn);
    if (d > pr.r[0] + PARK_SHELL || d < 1e-3f) return false;
    /* on the ground over it: not in its shell (sweep_surface) */
    if (d > pr.r[0] && p->y > PARK_UNDER_Y && !park_in_hole(*p)) return false;
    out = v3_scale(q, 1.0f / d);
    if (tube_floored(&pr) && v3_dot(out, dn) * pr.r[0] > pr.h[0]) {
      /* under the floor */
      const float below = v3_dot(q, dn) - pr.h[0];
      if (below < PARK_SHELL_SLACK || below > PARK_SHELL) return false;
      *p = v3_sub(*p, v3_scale(dn, below));
      const float vo = v3_dot(*v, dn);
      if (vo > 0.0f) *v = v3_sub(*v, v3_scale(dn, vo));
      return false;
    }
    if (d < pr.r[0] + PARK_SHELL_SLACK) return false;
    *p = v3_sub(*p, v3_scale(out, d - pr.r[0]));
    const float vo = v3_dot(*v, out);
    if (vo > 0.0f) *v = v3_sub(*v, v3_scale(out, vo));
    return false;
  }
  if (sw->kind == SWEEP_STRIP) {
    const float s_end = sw->pieces[sw->n_pieces - 1].s0 + sw->pieces[sw->n_pieces - 1].len;
    if (absf(f.w) > pr.w[0] + rad || p->y > pr.y - STEP_HEIGHT || p->y < pr.h[0] - 1.5f)
      return false;
    if ((f.s < 0.0f && !(sw->flags & SWEEP_WALL0)) ||
        (f.s > s_end && !(sw->flags & SWEEP_WALL1)))
      return false;
    /* out through the nearest side (or end) */
    pen = pr.w[0] + rad - absf(f.w);
    out = f.w >= 0.0f ? f.l : v3_scale(f.l, -1.0f);
    if ((sw->flags & SWEEP_WALL0) && f.s + rad < pen) {
      pen = f.s + rad;
      out = v3_scale(f.t, -1.0f);
    }
    if ((sw->flags & SWEEP_WALL1) && s_end + rad - f.s < pen) {
      pen = s_end + rad - f.s;
      out = f.t;
    }
  } else {
    /* a ledge across the floor: below the higher side, near the step */
    bool hit = false;
    pen = 0.0f;
    out = f.t;
    for (int i = sweep_station(sw, f.s - rad - 0.05f);
         i + 1 < sw->n_stations && sw->st[i].s <= f.s + 1.0f; i++) {
      const lvl_station_t *a = &sw->st[i], *b = &sw->st[i + 1];
      if (b->s != a->s) continue;
      /* the surface's height either side of it, across the whole section
       * (floor, sides, berm and hill all step) */
      const int k = f.w >= 0.0f ? 0 : 1;
      sw_prof_t pa, pb;
      sweep_prof(sw, a->s - 1e-3f, &pa);
      sweep_prof(sw, a->s, &pb);
      if (absf(f.w) > chan_width(&pb, k) && absf(f.w) > chan_width(&pa, k)) continue;
      const float ha = chan_height(&pa, k, absf(f.w)), hb = chan_height(&pb, k, absf(f.w));
      const bool down = hb < ha; /* the surface drops going along */
      const float top = down ? ha : hb, bot = down ? hb : ha;
      if (top - bot < 0.05f) continue;
      const float into = down ? a->s + rad - f.s : f.s - (a->s - rad);
      if (into <= 0.0f || into > rad + 1.0f || p->y > top - STEP_HEIGHT ||
          p->y < bot - 0.5f)
        continue;
      hit = true;
      pen = into;
      out = down ? f.t : v3_scale(f.t, -1.0f);
      break;
    }
    if (!hit) {
      /* a retaining wall: from the berm up to the ground */
      const int k = f.w >= 0.0f ? 0 : 1;
      if (pr.run[k] > 0.0f || p->y > -STEP_HEIGHT) return false;
      const float wb = chan_width(&pr, k);
      pen = absf(f.w) - (wb - rad);
      if (pen <= 0.0f || pen > rad + 1.0f) return false;
      out = k == 0 ? v3_scale(f.l, -1.0f) : f.l;
    }
  }
  *p = v3_add(*p, v3_scale(out, pen));
  const float vo = v3_dot(*v, out);
  if (vo < 0.0f) *v = v3_sub(*v, v3_scale(out, vo * (1.0f + bounce)));
  return true;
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
    case COL_PIPE: {
      const lvl_shape_t *e = c->shape;
      tube_local_t l = tube_local(e, p);
      if (l.t < 0.0f || l.t > e->len || l.d < 0.3f) return false;
      const vec3_t w = v3(e->wx, e->wy, e->wz);
      float slope, r = pipe_radius(e, l.t, &slope);
      if (part == PART_DECK) {
        /* the flat floor: a chord plane below the axis */
        if (e->floor <= 0.0f) return false;
        const vec3_t ax = v3(e->dx, e->dy, e->dz);
        const vec3_t side = v3_cross(ax, w);
        float hw2 = r * r - e->floor * e->floor;
        float s = v3_dot(l.q, side);
        if (hw2 <= 0.0f || s * s > hw2) return false;
        hit->id = id;
        hit->dist = e->floor - v3_dot(l.q, w);
        hit->normal = v3_scale(w, -1.0f);
        hit->point = v3_add(p, v3_scale(w, hit->dist));
        return true;
      }
      if (part != PART_TOP) return false;
      const vec3_t out = v3_scale(l.q, 1.0f / l.d);
      if (e->floor > 0.0f && v3_dot(out, w) * r > e->floor) return false;
      /* the wall in the plane through the axis: d = r0 + slope t */
      const float k = 1.0f / m_sqrtf(1.0f + slope * slope);
      hit->id = id;
      hit->dist = (r - l.d) * k;
      hit->normal = v3_scale(
          v3_sub(v3_scale(v3(e->dx, e->dy, e->dz), slope), out), k);
      hit->point = v3_sub(p, v3_scale(hit->normal, hit->dist));
      return true;
    }
    case COL_SWEEP:
      return sweep_surface(c, id, part, p, hit);
    case COL_LOOP: {
      if (part != PART_TOP) return false;
      const lvl_shape_t *e = c->shape;
      tube_local_t l = tube_local(e, p);
      if (l.d < 0.3f) return false;
      const float mid = loop_mid(e, loop_angle(e, l.q));
      if (l.t < mid - 0.5f * e->width || l.t > mid + 0.5f * e->width)
        return false;
      const vec3_t out = v3_scale(l.q, 1.0f / l.d);
      hit->id = id;
      hit->dist = e->r0 - l.d;
      hit->normal = v3_scale(out, -1.0f);
      hit->point = v3_sub(p, v3_scale(hit->normal, hit->dist));
      return true;
    }
    default:
      return false;
  }
}

bool park_surface(int id, vec3_t p, park_hit_t *hit) {
  if (id == SURF_GROUND) {
    if (park_in_hole(p)) return false;
    /* in a tunnel just under it: no ground */
    if (p.y < PARK_UNDER_Y && in_tube_space(p, 0.0f)) return false;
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
    int parts = c->kind == COL_QP ? 3 : c->kind == COL_CORNER ? 3
                : c->kind == COL_PIPE ? 2
                : c->kind == COL_SWEEP ? (c->sweep->kind == SWEEP_STRIP ? 1
                                          : c->sweep->kind == SWEEP_TUBE ? 2 : 3)
                                       : 1;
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
    case COL_PIPE: return SURFK_PIPE;
    case COL_LOOP: return SURFK_LOOP;
    case COL_SWEEP:
      if (s_lv->cols[ci].sweep->kind == SWEEP_TUBE) return SURFK_PIPE;
      if (s_lv->cols[ci].sweep->kind == SWEEP_STRIP) return SURFK_SLOPE;
      return part == PART_TOP ? SURFK_TRANS : part == PART_DECK ? SURFK_SLOPE : SURFK_VERT;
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
  /* Underground, well below a solid's base (in a tunnel under it), it's
   * no wall. */
  if (p->y < -1.5f && p->y < c->y0 - 1.5f) return false;
  switch (c->kind) {
    case COL_BOX:
      if (p->y >= c->y1 - STEP_HEIGHT) return false;
      if (c->y0 > 0.0f && p->y < c->y0 - 1.5f) return false;
      if (!in_rect(*p, gx0, gx1, gz0, gz1)) return false;
      /* through a tunnel's mouth (riding on its surface: a little out) */
      if (c->shape && box_hole(c, *p, 0.1f + r)) return false;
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

/* A pipe's or loop's shell: a point that got through the riding surface
 * (deeper than PARK_SHELL_SLACK; riding, the board is put back on it
 * every tick) is put back inside and stops moving outward. Not a wall
 * hit. A pipe's closed end is a wall: true when it's hit. */
static bool tube_wall(const lvl_col_t *c, vec3_t *p, vec3_t *v, float bounce) {
  const lvl_shape_t *e = c->shape;
  tube_local_t l = tube_local(e, *p);
  if (l.d < 1e-3f) return false;
  const vec3_t out = v3_scale(l.q, 1.0f / l.d);
  float vo;
  if (c->kind == COL_LOOP) {
    const float mid = loop_mid(e, loop_angle(e, l.q));
    if (l.t < mid - 0.5f * e->width || l.t > mid + 0.5f * e->width ||
        l.d < e->r0 + PARK_SHELL_SLACK || l.d > e->r0 + PARK_SHELL)
      return false;
    *p = v3_sub(*p, v3_scale(out, l.d - e->r0));
    if ((vo = v3_dot(*v, out)) > 0.0f) *v = v3_sub(*v, v3_scale(out, vo));
    return false;
  }
  const vec3_t ax = v3(e->dx, e->dy, e->dz);
  float slope, r = pipe_radius(e, l.t < 0.0f ? 0.0f : l.t > e->len ? e->len : l.t,
                               &slope);
  if (l.d > r + PARK_SHELL) return false;
  /* the closed ends: from inside, pushed back BOARD_RADIUS in */
  const float rad = BOARD_RADIUS;
  if (l.d < r && (((e->flags & SHAPE_CAP0) && l.t < rad && l.t > -PARK_SHELL) ||
                  ((e->flags & SHAPE_CAP1) && l.t > e->len - rad &&
                   l.t < e->len + PARK_SHELL))) {
    const bool start = l.t < e->len * 0.5f;
    const float to = start ? rad : e->len - rad;
    *p = v3_add(*p, v3_scale(ax, to - l.t));
    float va = v3_dot(*v, ax);
    if (start ? va < 0.0f : va > 0.0f)
      *v = v3_sub(*v, v3_scale(ax, va * (1.0f + bounce)));
    return true;
  }
  if (l.t < 0.0f || l.t > e->len) return false;
  const vec3_t w = v3(e->wx, e->wy, e->wz);
  if (e->floor > 0.0f && v3_dot(out, w) * r > e->floor) {
    /* under the floor */
    float below = v3_dot(l.q, w) - e->floor;
    if (below < PARK_SHELL_SLACK || below > PARK_SHELL) return false;
    *p = v3_sub(*p, v3_scale(w, below));
    if ((vo = v3_dot(*v, w)) > 0.0f) *v = v3_sub(*v, v3_scale(w, vo));
    return false;
  }
  if (l.d < r + PARK_SHELL_SLACK) return false;
  *p = v3_sub(*p, v3_scale(out, l.d - r));
  if ((vo = v3_dot(*v, out)) > 0.0f) *v = v3_sub(*v, v3_scale(out, vo));
  return false;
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
  for (int i = 0; i < k; i++) {
    const lvl_col_t *c = &lv->cols[idx[i]];
    hit |= c->kind == COL_PIPE || c->kind == COL_LOOP ? tube_wall(c, p, v, bounce)
           : c->kind == COL_SWEEP ? sweep_wall(c, p, v, r, bounce)
                                  : col_wall(c, p, v, r, bounce);
  }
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
  if (c->kind == COL_QP && c->shape) { /* lofted: either end will do */
    const float len = c->dir == DIR_S || c->dir == DIR_N ? c->x1 - c->x0
                                                         : c->z1 - c->z0;
    return c->h >= PARK_WALL_MIN_H * c->r ||
           c->h + c->shape->dh * len >=
               PARK_WALL_MIN_H * (c->r + c->shape->dr * len);
  }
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

/* A channel's vertical side at p: the frame and section of channel
 * collider ci's sweep there (from whichever of its colliders holds p),
 * the side p is on (k) and that side's coping (wall: its plan offset).
 * False if p isn't over that channel or that side doesn't reach (nearly)
 * vertical: a side h >= CHAN_LIP_MIN_H r tops out within ~10 degrees of it,
 * and an air off it comes back down onto it like one off a vert. */
#define CHAN_LIP_MIN_H 0.83f
static bool chan_vert_at(int ci, vec3_t p, sw_frame_t *f, sw_prof_t *pr, int *k,
                         float *wall) {
  const lvl_col_t *c0 = &s_lv->cols[ci];
  if (c0->kind != COL_SWEEP || c0->sweep->kind != SWEEP_CHANNEL) return false;
  const lvl_sweep_t *sw = c0->sweep;
  bool found = sweep_frame(c0, p, 0.0f, f);
  if (!found) {
    const uint16_t *idx;
    const int n = cols_near(p, &idx);
    for (int i = 0; i < n && !found; i++) {
      const lvl_col_t *c = &s_lv->cols[idx[i]];
      found = c->kind == COL_SWEEP && c->sweep == sw && sweep_frame(c, p, 0.0f, f);
    }
  }
  if (!found) return false;
  sweep_prof(sw, f->s, pr);
  *k = f->w >= 0.0f ? 0 : 1;
  if (pr->h[*k] < CHAN_LIP_MIN_H * pr->r[*k]) return false;
  *wall = pr->w[*k] + chan_ext(pr->r[*k], pr->h[*k]);
  return true;
}

/* Keeps p and v from going out over a channel's vert (side k, at frame
 * f): p just in front of it, no speed outward. */
static void chan_lip_hold(const sw_frame_t *f, int k, float wall, vec3_t *p, vec3_t *v) {
  const vec3_t lat = k == 0 ? f->l : v3_scale(f->l, -1.0f);
  const float uw = absf(f->w), top = wall - LIP_ASSIST;
  if (uw > top) {
    p->x -= lat.x * (uw - top);
    p->z -= lat.z * (uw - top);
  }
  const float out = v->x * lat.x + v->z * lat.z;
  if (out > 0.0f) {
    v->x -= lat.x * out;
    v->z -= lat.z * out;
  }
}

bool park_lip_assist(int id, vec3_t *p, vec3_t *v) {
  if (id < 1) return false;
  int ci = (id - 1) / PARTS, part = (id - 1) % PARTS;
  if (ci >= s_lv->n_cols || part == PART_DECK) return false;
  if (s_lv->cols[ci].kind == COL_SWEEP) {
    /* a channel's vert side (the valley's quarter pipe) */
    sw_frame_t f;
    sw_prof_t pr;
    int k;
    float wall;
    if (!chan_vert_at(ci, *p, &f, &pr, &k, &wall) ||
        p->y < pr.y + pr.h[k] - 0.05f)
      return false;
    chan_lip_hold(&f, k, wall, p, v);
    return true;
  }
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
  if (s_lv->cols[li].kind == COL_SWEEP) {
    /* Off a channel's vert: over it while above its coping, turning with
     * its bends (board and all) so the air comes back down onto it. */
    sw_frame_t f, f0;
    sw_prof_t pr, pr0;
    int k, k0;
    float wall, wall0;
    if (!chan_vert_at(li, *p, &f, &pr, &k, &wall) || p->y < pr.y + pr.h[k] - 0.05f)
      return;
    if (chan_vert_at(li, prev, &f0, &pr0, &k0, &wall0) && k0 == k) {
      const float a = m_atan2f(f0.t.x * f.t.z - f0.t.z * f.t.x,
                               f0.t.x * f.t.x + f0.t.z * f.t.z);
      /* about +y, as v3_rotate (see the corner below) */
      const float cs = m_cosf(-a), sn = m_sinf(-a);
      const float vx = v->x * cs + v->z * sn, vz = -v->x * sn + v->z * cs;
      v->x = vx;
      v->z = vz;
      *yaw = -a;
    }
    chan_lip_hold(&f, k, wall, p, v);
    return;
  }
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

/* Off a strip's piece onto a steep piece of the same strip just ahead
 * (a roll-in): its top under p. */
static bool strip_drop_in(int ci, vec3_t p, park_hit_t *hit) {
  const lvl_sweep_t *sw = s_lv->cols[ci].sweep;
  for (int cj = ci; cj < s_lv->n_cols && cj <= ci + 2; cj++) {
    const lvl_col_t *c = &s_lv->cols[cj];
    if (c->kind != COL_SWEEP || c->sweep != sw) break;
    sw_frame_t f;
    if (!sweep_frame(c, p, 0.0f, &f)) continue;
    sw_prof_t pr;
    sweep_prof(sw, f.s, &pr);
    if (absf(f.w) > pr.w[0] || pr.g > -STRIP_DROP_IN_G || pr.y > p.y) continue;
    return col_surface(cj, PART_TOP, v3(p.x, pr.y, p.z), hit);
  }
  return false;
}

bool park_drop_in(int from_id, vec3_t p, park_hit_t *hit) {
  if (from_id < 1) return false;
  int ci = (from_id - 1) / PARTS, part = (from_id - 1) % PARTS;
  if (ci >= s_lv->n_cols) return false;
  if (s_lv->cols[ci].kind == COL_SWEEP && s_lv->cols[ci].sweep->kind == SWEEP_STRIP)
    return part == PART_TOP && strip_drop_in(ci, p, hit);
  if (part != PART_DECK) return false;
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
      if (c->shape && box_hole(c, p, -m)) return false; /* a mouth */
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
    case COL_PIPE: {
      /* its shell (round the wall, under the floor, the closed ends) */
      const lvl_shape_t *e = c->shape;
      tube_local_t l = tube_local(e, p);
      if (l.t < -m || l.t > e->len + m) return false;
      float slope, r = pipe_radius(e, l.t < 0.0f ? 0.0f : l.t > e->len ? e->len : l.t,
                                   &slope);
      if (l.d > r + PARK_SHELL) return false;
      if (((e->flags & SHAPE_CAP0) && l.t < m) ||
          ((e->flags & SHAPE_CAP1) && l.t > e->len - m))
        return true;
      if (l.t < 0.0f || l.t > e->len) return false;
      if (e->floor > 0.0f &&
          v3_dot(l.q, v3(e->wx, e->wy, e->wz)) > e->floor - m)
        return true;
      return l.d > r - m;
    }
    case COL_SWEEP:
      return sweep_solid(c, p, m);
    case COL_LOOP: {
      const lvl_shape_t *e = c->shape;
      tube_local_t l = tube_local(e, p);
      if (l.d < e->r0 - m || l.d > e->r0 + 0.3f + m) return false;
      const float mid = loop_mid(e, loop_angle(e, l.q));
      return l.t > mid - 0.5f * e->width - m && l.t < mid + 0.5f * e->width + m;
    }
    default:
      return false;
  }
}

bool park_solid(vec3_t p, float m) {
  /* the ground: solid below it, but for holes and tunnels; in a tunnel
   * only the tunnels' shells are (not what stands on the ground above) */
  bool tunnel = false;
  if (p.y < m && !park_in_hole(p)) {
    if (!in_tube_space(p, m)) return true;
    tunnel = p.y < PARK_UNDER_Y;
  }
  const uint16_t *idx;
  int k = cols_near(p, &idx);
  for (int i = 0; i < k; i++) {
    const lvl_col_t *c = &s_lv->cols[idx[i]];
    if (tunnel && c->kind != COL_PIPE && c->kind != COL_LOOP &&
        !(c->kind == COL_SWEEP && c->sweep->kind == SWEEP_TUBE))
      continue;
    if (col_solid(c, p, m)) return true;
  }
  return false;
}

/* ------------------------------------------ surfaces ridden any way up */

static const lvl_col_t *surface_col(int id, int *part) {
  if (id < 1) return NULL;
  int ci = (id - 1) / PARTS;
  if (ci >= s_lv->n_cols) return NULL;
  *part = (id - 1) % PARTS;
  return &s_lv->cols[ci];
}

bool park_surface_free(int id) {
  int part;
  const lvl_col_t *c = surface_col(id, &part);
  if (!c) return false;
  if (c->kind == COL_PIPE || c->kind == COL_LOOP) return true;
  if (c->kind == COL_SWEEP) return c->sweep->kind == SWEEP_TUBE;
  return c->kind == COL_QP && c->shape && part != PART_DECK;
}

bool park_tube_turn(int id, vec3_t p, float *k, vec3_t *t) {
  int part;
  const lvl_col_t *c = surface_col(id, &part);
  if (!c || c->kind != COL_SWEEP || c->sweep->kind != SWEEP_TUBE) return false;
  sw_frame_t f;
  if (!sweep_frame(c, p, 0.0f, &f)) return false;
  int i = c->i0;
  while (i + 1 < c->i1 && f.s > c->sweep->pieces[i + 1].s0) i++;
  *k = c->sweep->pieces[i].k;
  *t = f.t;
  return true;
}

bool park_pipe_axis(int id, vec3_t p, vec3_t *on_axis, vec3_t *dir) {
  int part;
  const lvl_col_t *c = surface_col(id, &part);
  if (c && c->kind == COL_SWEEP && c->sweep->kind == SWEEP_TUBE) {
    sw_frame_t f;
    sw_prof_t pr;
    if (!sweep_frame(c, p, 0.0f, &f)) return false;
    sweep_prof(c->sweep, f.s, &pr);
    tube_axis(&f, &pr, p, on_axis, dir);
    return true;
  }
  if (!c || c->kind != COL_PIPE) return false;
  const lvl_shape_t *e = c->shape;
  float t = tube_local(e, p).t;
  if (t < 0.0f) t = 0.0f;
  if (t > e->len) t = e->len;
  *dir = v3(e->dx, e->dy, e->dz);
  *on_axis = v3_add(v3(e->ox, e->oy, e->oz), v3_scale(*dir, t));
  return true;
}

bool park_same_collider(int a, int b) {
  return a >= 1 && b >= 1 && (a - 1) / PARTS == (b - 1) / PARTS;
}

float park_surface_bend(int id, vec3_t p, vec3_t dir) {
  int part;
  const lvl_col_t *c = surface_col(id, &part);
  if (!c) return 0.0f;
  switch (c->kind) {
    case COL_PIPE: {
      if (part != PART_TOP) return 0.0f;
      const lvl_shape_t *e = c->shape;
      tube_local_t l = tube_local(e, p);
      float slope, r = pipe_radius(e, l.t < 0.0f ? 0.0f : l.t > e->len ? e->len : l.t,
                                   &slope);
      float a = v3_dot(dir, v3(e->dx, e->dy, e->dz));
      return r > 0.1f ? (1.0f - a * a) / r : 0.0f;
    }
    case COL_LOOP: {
      const lvl_shape_t *e = c->shape;
      float a = v3_dot(dir, v3(e->dx, e->dy, e->dz));
      return (1.0f - a * a) / e->r0;
    }
    case COL_SWEEP: {
      sw_frame_t f;
      sw_prof_t pr;
      if (!sweep_frame(c, p, 0.0f, &f)) return 0.0f;
      sweep_prof(c->sweep, f.s, &pr);
      if (c->sweep->kind == SWEEP_TUBE) {
        if (part != PART_TOP) return 0.0f;
        vec3_t a, d;
        tube_axis(&f, &pr, p, &a, &d);
        const float k = v3_dot(dir, d);
        return pr.r[0] > 0.1f ? (1.0f - k * k) / pr.r[0] : 0.0f;
      }
      if (c->sweep->kind != SWEEP_CHANNEL || part != PART_TOP) return 0.0f;
      const float r = pr.r[f.w >= 0.0f ? 0 : 1], k = v3_dot(dir, f.t);
      return r > 0.1f ? (1.0f - k * k) / r : 0.0f;
    }
    case COL_QP: {
      if (part != PART_TOP) return 0.0f;
      lvl_col_t tmp;
      c = qp_at(c, p, &tmp);
      float a = c->dir == DIR_S || c->dir == DIR_N ? dir.x : dir.z;
      return (1.0f - a * a) / c->r;
    }
    default:
      return 0.0f;
  }
}

bool park_loop_lane(int id, vec3_t p, vec3_t *axis, vec3_t *around,
                    float *pitch, float *off) {
  int part;
  const lvl_col_t *c = surface_col(id, &part);
  if (!c || c->kind != COL_LOOP) return false;
  const lvl_shape_t *e = c->shape;
  tube_local_t l = tube_local(e, p);
  if (l.d < 1e-3f) return false;
  const float a = loop_angle(e, l.q);
  const vec3_t f = loop_fwd(e);
  *axis = v3(e->dx, e->dy, e->dz);
  /* forward round the loop at angle a: f at the bottom, up at the front */
  *around = v3_add(v3_scale(f, m_cosf(a)), v3(0.0f, m_sinf(a), 0.0f));
  *pitch = e->offset / (2.0f * M_PI_F * e->r0);
  *off = l.t - loop_mid(e, a);
  return true;
}
