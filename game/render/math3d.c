#include "math3d.h"

#include <math.h>

/* sin on [-pi/2, pi/2]: odd Taylor polynomial to x^11, error < 6e-8. */
static float sin_core(float x) {
  float x2 = x * x;
  return x * (1.0f +
              x2 * (-1.0f / 6.0f +
                    x2 * (1.0f / 120.0f +
                          x2 * (-1.0f / 5040.0f +
                                x2 * (1.0f / 362880.0f +
                                      x2 * (-1.0f / 39916800.0f))))));
}

float m_sinf(float a) {
  const float two_pi = 6.28318531f;
  /* Reduce to [-pi, pi]. Angles in this game are small, so a float
   * round-to-integer is precise enough. */
  float k = a / two_pi;
  k = (float)(int)(k + (k >= 0.0f ? 0.5f : -0.5f));
  a -= k * two_pi;
  /* Fold to [-pi/2, pi/2] using sin(pi - a) = sin(a). */
  if (a > M_PI_F * 0.5f) a = M_PI_F - a;
  if (a < -M_PI_F * 0.5f) a = -M_PI_F - a;
  return sin_core(a);
}

float m_cosf(float a) { return m_sinf(a + M_PI_F * 0.5f); }

float m_sqrtf(float a) { return sqrtf(a); }

/* atan on [0, 1]: minimax-style odd polynomial, error < 1e-5 rad. */
static float atan_core(float t) {
  float t2 = t * t;
  return t * (0.99997726f +
              t2 * (-0.33262347f +
                    t2 * (0.19354346f +
                          t2 * (-0.11643287f +
                                t2 * (0.05265332f + t2 * -0.01172120f)))));
}

float m_atan2f(float y, float x) {
  float ax = x < 0.0f ? -x : x, ay = y < 0.0f ? -y : y;
  if (ax == 0.0f && ay == 0.0f) return 0.0f;
  float a = ay <= ax ? atan_core(ay / ax) : M_PI_F * 0.5f - atan_core(ax / ay);
  if (x < 0.0f) a = M_PI_F - a;
  return y < 0.0f ? -a : a;
}

float m_wrap_pi(float a) {
  const float two_pi = 2.0f * M_PI_F;
  if (a >= M_PI_F) a -= two_pi;
  if (a < -M_PI_F) a += two_pi;
  return a;
}

vec3_t v3_rotate(vec3_t a, vec3_t k, float rad) {
  float c = m_cosf(rad), s = m_sinf(rad);
  vec3_t r = v3_add(v3_scale(a, c), v3_scale(v3_cross(k, a), s));
  return v3_add(r, v3_scale(k, v3_dot(k, a) * (1.0f - c)));
}

vec3_t v3_normalize(vec3_t a) {
  float len2 = v3_dot(a, a);
  if (len2 <= 0.0f) return a;
  return v3_scale(a, 1.0f / m_sqrtf(len2));
}

mat4_t m4_identity(void) {
  mat4_t r = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
  return r;
}

mat4_t m4_mul(const mat4_t *a, const mat4_t *b) {
  mat4_t r;
  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 4; j++) {
      r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] +
                  a->m[i][2] * b->m[2][j] + a->m[i][3] * b->m[3][j];
    }
  }
  return r;
}

mat4_t m4_translate(vec3_t t) {
  mat4_t r = m4_identity();
  r.m[0][3] = t.x;
  r.m[1][3] = t.y;
  r.m[2][3] = t.z;
  return r;
}

mat4_t m4_rotate_x(float rad) {
  float c = m_cosf(rad), s = m_sinf(rad);
  mat4_t r = m4_identity();
  r.m[1][1] = c;
  r.m[1][2] = -s;
  r.m[2][1] = s;
  r.m[2][2] = c;
  return r;
}

mat4_t m4_rotate_y(float rad) {
  float c = m_cosf(rad), s = m_sinf(rad);
  mat4_t r = m4_identity();
  r.m[0][0] = c;
  r.m[0][2] = s;
  r.m[2][0] = -s;
  r.m[2][2] = c;
  return r;
}

mat4_t m4_rotate_z(float rad) {
  float c = m_cosf(rad), s = m_sinf(rad);
  mat4_t r = m4_identity();
  r.m[0][0] = c;
  r.m[0][1] = -s;
  r.m[1][0] = s;
  r.m[1][1] = c;
  return r;
}

mat4_t m4_from_basis(vec3_t x, vec3_t y, vec3_t z, vec3_t t) {
  mat4_t r = {{{x.x, y.x, z.x, t.x},
               {x.y, y.y, z.y, t.y},
               {x.z, y.z, z.z, t.z},
               {0.0f, 0.0f, 0.0f, 1.0f}}};
  return r;
}

mat4_t m4_perspective(float fovy_rad, float aspect, float near, float far) {
  float f = m_cosf(fovy_rad * 0.5f) / m_sinf(fovy_rad * 0.5f);
  mat4_t r = {{{0}}};
  r.m[0][0] = f / aspect;
  r.m[1][1] = f;
  r.m[2][2] = (far + near) / (near - far);
  r.m[2][3] = 2.0f * far * near / (near - far);
  r.m[3][2] = -1.0f;
  return r;
}

mat4_t m4_look_at(vec3_t eye, vec3_t target, vec3_t up) {
  vec3_t f = v3_normalize(v3_sub(target, eye)); /* forward */
  vec3_t s = v3_normalize(v3_cross(f, up));     /* right */
  vec3_t u = v3_cross(s, f);                    /* true up */
  mat4_t r = m4_identity();
  r.m[0][0] = s.x;
  r.m[0][1] = s.y;
  r.m[0][2] = s.z;
  r.m[1][0] = u.x;
  r.m[1][1] = u.y;
  r.m[1][2] = u.z;
  r.m[2][0] = -f.x;
  r.m[2][1] = -f.y;
  r.m[2][2] = -f.z;
  r.m[0][3] = -v3_dot(s, eye);
  r.m[1][3] = -v3_dot(u, eye);
  r.m[2][3] = v3_dot(f, eye);
  return r;
}

vec4_t m4_mul_point(const mat4_t *m, vec3_t p) {
  vec4_t r;
  r.x = m->m[0][0] * p.x + m->m[0][1] * p.y + m->m[0][2] * p.z + m->m[0][3];
  r.y = m->m[1][0] * p.x + m->m[1][1] * p.y + m->m[1][2] * p.z + m->m[1][3];
  r.z = m->m[2][0] * p.x + m->m[2][1] * p.y + m->m[2][2] * p.z + m->m[2][3];
  r.w = m->m[3][0] * p.x + m->m[3][1] * p.y + m->m[3][2] * p.z + m->m[3][3];
  return r;
}

vec3_t m4_mul_dir(const mat4_t *m, vec3_t d) {
  return v3(m->m[0][0] * d.x + m->m[0][1] * d.y + m->m[0][2] * d.z,
            m->m[1][0] * d.x + m->m[1][1] * d.y + m->m[1][2] * d.z,
            m->m[2][0] * d.x + m->m[2][1] * d.y + m->m[2][2] * d.z);
}

vec3_t m4_mul_dir_transposed(const mat4_t *m, vec3_t d) {
  return v3(m->m[0][0] * d.x + m->m[1][0] * d.y + m->m[2][0] * d.z,
            m->m[0][1] * d.x + m->m[1][1] * d.y + m->m[2][1] * d.z,
            m->m[0][2] * d.x + m->m[1][2] * d.y + m->m[2][2] * d.z);
}

vec3_t m4_rigid_inverse_point(const mat4_t *m, vec3_t p) {
  vec3_t t = v3(m->m[0][3], m->m[1][3], m->m[2][3]);
  return m4_mul_dir_transposed(m, v3_sub(p, t));
}
