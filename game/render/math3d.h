/* Small 3D math library: vec3, vec4, mat4. Single-precision float only (the
 * N0120's FPU is single precision; double is emulated in software).
 *
 * Conventions: right-handed, +y up, the camera looks down -z in view space.
 * mat4 is row-major, m[row][col], and multiplies column vectors: v' = M * v.
 *
 * Trigonometry is our own polynomial code, not libm, so results are bit for
 * bit the same on every desktop libm (golden screenshots depend on it).
 * sqrtf is IEEE correctly rounded everywhere, so libm's is fine. */
#ifndef RENDER_MATH3D_H
#define RENDER_MATH3D_H

typedef struct {
  float x, y, z;
} vec3_t;

typedef struct {
  float x, y, z, w;
} vec4_t;

typedef struct {
  float m[4][4];
} mat4_t;

#define M_PI_F 3.14159265f
#define DEG2RAD(d) ((d) * (M_PI_F / 180.0f))

float m_sinf(float a);
float m_cosf(float a);
float m_sqrtf(float a);

static inline vec3_t v3(float x, float y, float z) {
  vec3_t r = {x, y, z};
  return r;
}
static inline vec3_t v3_add(vec3_t a, vec3_t b) {
  return v3(a.x + b.x, a.y + b.y, a.z + b.z);
}
static inline vec3_t v3_sub(vec3_t a, vec3_t b) {
  return v3(a.x - b.x, a.y - b.y, a.z - b.z);
}
static inline vec3_t v3_scale(vec3_t a, float s) {
  return v3(a.x * s, a.y * s, a.z * s);
}
static inline float v3_dot(vec3_t a, vec3_t b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
static inline vec3_t v3_cross(vec3_t a, vec3_t b) {
  return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x);
}
vec3_t v3_normalize(vec3_t a); /* returns a unchanged if it has length 0 */

mat4_t m4_identity(void);
mat4_t m4_mul(const mat4_t *a, const mat4_t *b); /* a * b */
mat4_t m4_translate(vec3_t t);
mat4_t m4_rotate_x(float rad);
mat4_t m4_rotate_y(float rad);
mat4_t m4_rotate_z(float rad);

/* OpenGL-style projection: clip = P * view. Visible when -w <= x,y,z <= w;
 * clip.w = -z_view (distance in front of the camera). */
mat4_t m4_perspective(float fovy_rad, float aspect, float near, float far);

/* View matrix for a camera at eye looking at target. */
mat4_t m4_look_at(vec3_t eye, vec3_t target, vec3_t up);

/* M * (p, 1) */
vec4_t m4_mul_point(const mat4_t *m, vec3_t p);
/* Upper 3x3 of M times d (direction, ignores translation). */
vec3_t m4_mul_dir(const mat4_t *m, vec3_t d);
/* Transpose of the upper 3x3 times d: the inverse rotation, for rigid M. */
vec3_t m4_mul_dir_transposed(const mat4_t *m, vec3_t d);
/* Inverse of a rigid transform (rotation + translation) applied to a point. */
vec3_t m4_rigid_inverse_point(const mat4_t *m, vec3_t p);

#endif
