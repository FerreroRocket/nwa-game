#include "skyline.h"

#include "render/math3d.h"
#include "tuning.h"

/* Panoramas blended at most (the nearest; a level has a handful). */
#define SKY_MAX 10
/* A column with no near layer: the far ground, this far off. */
#define SKY_GROUND_D 2000.0f
/* The nearest a panorama's top is taken to be (parallax can bring it
 * close: the eye between the spot and what it saw). */
#define SKY_MIN_D 20.0f

static r_skyline_t s_sl;
static int s_work;

int skyline_work(void) { return s_work; }

/* Pseudo-angle of (dx, dz), 0 .. 4: tools/gen-level.py sky_angle. */
static float sky_angle(float dx, float dz) {
  if (dz >= 0.0f)
    return dx >= 0.0f ? dz / (dx + dz) : 1.0f - dx / (-dx + dz);
  return dx < 0.0f ? 2.0f - dz / (-dx - dz) : 3.0f + dx / (dx - dz);
}

static void unpack(color_t c, float *r, float *g, float *b) {
  *r = (float)(c >> 11);
  *g = (float)((c >> 5) & 63);
  *b = (float)(c & 31);
}

/* a toward b by w (0..1), per channel, rounded. */
static color_t mix(color_t a, color_t b, float w) {
  float ar, ag, ab, br, bg, bb;
  unpack(a, &ar, &ag, &ab);
  unpack(b, &br, &bg, &bb);
  const int r = (int)(ar + (br - ar) * w + 0.5f),
            g = (int)(ag + (bg - ag) * w + 0.5f),
            bl = (int)(ab + (bb - ab) * w + 0.5f);
  return (color_t)((r << 11) | (g << 5) | bl);
}

/* The first screen row at or below a direction: horizontal unit (ux,
 * uz) raised by tan t, seen through forward f and up u; tan_y the half
 * field of view's. FB_H if it's below the screen, 0 above. */
static int row_of(float ux, float uz, float t, vec3_t f, vec3_t u,
                  float tan_y) {
  const float dz = ux * f.x + t * f.y + uz * f.z;
  const float dy = ux * u.x + t * u.y + uz * u.z;
  if (dz <= 1e-4f) return dy > 0.0f ? 0 : FB_H;
  const float yn = dy / (dz * tan_y);
  const float y = (1.0f - yn) * (0.5f * (float)FB_H) - 0.5f; /* row centres */
  if (!(y > -1.0f)) return 0;
  if (!(y < (float)FB_H)) return FB_H;
  const int r = (int)(y + 1.0f); /* ceil for y > -1 */
  return r < FB_H ? r : FB_H;
}

void skyline_frame(const level_t *lv, const r_camera_t *cam, bool night) {
  s_work = 0;
  if (!lv->n_skylines || r_rolled()) return; /* rolled: none drawn */
  const vec3_t eye = cam->eye;
  /* Weights: 1 / (d^2 + W0^2)^2, normalised, less SKY_W_MIN; d counts
   * height SKY_W_DY times (from high up the view changes faster: a
   * tower top's panorama, not the ground's below it). */
  int n = lv->n_skylines < SKY_MAX ? lv->n_skylines : SKY_MAX;
  float w[SKY_MAX], sum = 0.0f;
  for (int k = 0; k < n; k++) {
    const float dx = lv->skylines[k].x - eye.x, dz = lv->skylines[k].z - eye.z,
                dy = (lv->skylines[k].y - eye.y) * SKY_W_DY;
    const float q = dx * dx + dy * dy + dz * dz + SKY_W0 * SKY_W0;
    w[k] = 1.0f / (q * q);
    sum += w[k];
  }
  float sum2 = 0.0f;
  for (int k = 0; k < n; k++) {
    w[k] = w[k] / sum - SKY_W_MIN;
    if (w[k] < 0.0f) w[k] = 0.0f;
    sum2 += w[k];
  }
  for (int k = 0; k < n; k++) w[k] /= sum2;

  /* The camera: forward, up, right (no roll); the horizontal forward and
   * the cosine of the pitch. A column's ray at the horizon runs along
   * fh + a cos(pitch) right. */
  const vec3_t f = v3_normalize(v3_sub(cam->target, eye));
  vec3_t r = v3_cross(f, v3(0.0f, 1.0f, 0.0f));
  const float rl = m_sqrtf(v3_dot(r, r));
  if (rl < 1e-4f) return; /* straight up or down: no horizon to show */
  r = v3_scale(r, 1.0f / rl);
  const vec3_t u = v3_cross(r, f);
  const float cosp = m_sqrtf(f.x * f.x + f.z * f.z);
  const float fhx = f.x / cosp, fhz = f.z / cosp;
  const float half = DEG2RAD(cam->fovy_deg) * 0.5f;
  const float tan_y = m_sinf(half) / m_cosf(half);
  const float tan_x = tan_y * (float)FB_W / (float)FB_H;
  const float t_ground = -eye.y / SKY_GROUND_D;
  const float k_near = 1.0f - SKY_FOG_GAP, k_far = 1.0f - SKY_FAR_GAP;
  const color_t back = night ? lv->back_night : lv->back_day;
  const color_t gnd = night ? lv->ground_night : lv->ground_day;

  for (int x = 0; x < FB_W; x++) {
    const float a = (2.0f * ((float)x + 0.5f) / (float)FB_W - 1.0f) * tan_x;
    float ux = fhx + a * cosp * r.x, uz = fhz + a * cosp * r.z;
    const float ul = m_sqrtf(ux * ux + uz * uz);
    ux /= ul;
    uz /= ul;
    const float ang = sky_angle(ux, uz) * (float)(SKY_COLS / 4);
    int i0 = (int)ang;
    const float fr = ang - (float)i0;
    if (i0 >= SKY_COLS) i0 -= SKY_COLS;
    const int i1 = i0 + 1 < SKY_COLS ? i0 + 1 : 0;
    float t1 = 0.0f, t2 = 0.0f, tb = 0.0f, cr = 0.0f, cg = 0.0f, cb = 0.0f;
    bool far = false;
    for (int k = 0; k < n; k++) {
      if (w[k] <= 0.0f) continue;
      const lvl_skyline_t *sk = &lv->skylines[k];
      s_work++;
      /* how much nearer the eye is than the spot, this way */
      const float along = (eye.x - sk->x) * ux + (eye.z - sk->z) * uz;
      const int is[2] = {i0, i1};
      float tn[2], tf[2], tg[2];
      for (int j = 0; j < 2; j++) {
        const int i = is[j];
        if (sk->h[i] == SKY_NONE) {
          tn[j] = t_ground;
          tg[j] = t_ground;
        } else {
          float d = (float)sk->d[i] * SKY_D - along;
          if (d < SKY_MIN_D) d = SKY_MIN_D;
          tn[j] = ((float)sk->h[i] * 0.1f - eye.y) / d;
          tg[j] = -eye.y / d; /* its foot: from high up, ground below */
        }
        if (sk->h2[i] == SKY_NONE) {
          tf[j] = -1.0f;
        } else {
          float d = (float)sk->d2[i] * SKY_D2 - along;
          if (d < SKY_MIN_D) d = SKY_MIN_D;
          tf[j] = ((float)sk->h2[i] * 0.1f - eye.y) / d;
          far = true;
        }
      }
      t1 += w[k] * (tn[0] + (tn[1] - tn[0]) * fr);
      tb += w[k] * (tg[0] + (tg[1] - tg[0]) * fr);
      t2 += w[k] * (tf[0] + (tf[1] - tf[0]) * fr);
      const color_t *col = night ? sk->night : sk->day;
      float r0, g0, b0, r1, g1, b1;
      unpack(col[i0], &r0, &g0, &b0);
      unpack(col[i1], &r1, &g1, &b1);
      cr += w[k] * (r0 + (r1 - r0) * fr);
      cg += w[k] * (g0 + (g1 - g0) * fr);
      cb += w[k] * (b0 + (b1 - b0) * fr);
    }
    const int top = row_of(ux, uz, t1, f, u, tan_y);
    const int ground = row_of(ux, uz, t_ground, f, u, tan_y);
    const int t = top < ground ? top : ground;
    const int b = row_of(ux, uz, tb, f, u, tan_y);
    s_sl.top[x] = (uint8_t)t;
    s_sl.base[x] = (uint8_t)(b > t ? b : t);
    s_sl.top2[x] = (uint8_t)(far ? row_of(ux, uz, t2, f, u, tan_y) : FB_H);
    const color_t near = (color_t)(((int)(cr + 0.5f) << 11) |
                                   ((int)(cg + 0.5f) << 5) | (int)(cb + 0.5f));
    const color_t fog = r_fog_at(x);
    s_sl.col[x] = mix(near, fog, k_near);
    s_sl.col2[x] = mix(back, fog, k_far);
    s_sl.col3[x] = mix(gnd, fog, k_near);
  }
  r_set_skyline(&s_sl);
}
