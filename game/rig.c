#include "rig.h"

#include "tuning.h"

/* The base rider (tools/gen-characters.py THIGH ... NECK_UP). */
const rig_body_t k_rig_body_base = {RIG_THIGH, RIG_SHIN,  RIG_UPPER_ARM,
                                    RIG_FOREARM, 0.02f,   0.10f,
                                    0.07f,     0.44f,     0.24f,
                                    0.48f};
#define PELVIS_TWIST 0.7f /* share of the twist taken by the pelvis */
/* Ankle height standing on the deck: hips are raised or lowered from
 * here with the legs' length. */
#define ANKLE_Y 0.16f

#define V(x, y, z) {x, y, z}
#define NO_GRAB -1, V(0.0f, 0.0f, 0.0f)
#define FEET V(0.0f, 0.16f, -0.20f), V(0.0f, 0.16f, 0.20f)
/* Grabs: torso fairly upright, knees pulled up, the board brought up to
 * waist height beside the body and tweaked; the free arm thrown up high,
 * so each grab reads from behind at 160x120. */
#define GRAB_LIFT_POS V(0.0f, 0.42f, 0.0f)
#define ARM_UP0 V(0.02f, 1.58f, -0.46f) /* free front hand, thrown up */
#define ARM_UP1 V(0.02f, 1.58f, 0.46f)  /* free back hand */
#define FREE V(0.0f, 0.0f, 0.0f)        /* (the grabbing hand: unused) */
#define ARMS_WIDE V(0.10f, 1.18f, -0.72f), V(0.06f, 1.18f, 0.72f)

/* Ankles sit 0.05 above the sole: 0.16 is standing on the deck (0.11). */
const pose_t k_poses[POSE_COUNT] = {
    /* RIDE: upright, knees soft, arms loose along the board. */
    {V(0.02f, 0.84f, 0.0f), 0.12f, 0.0f, 0.0f, {FEET},
     {V(0.08f, 1.02f, -0.62f), V(0.05f, 1.02f, 0.60f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* CROUCH: loading the pop, hands forward and low. */
    {V(0.06f, 0.60f, 0.0f), 0.45f, 0.0f, 0.0f, {FEET},
     {V(0.40f, 0.72f, -0.35f), V(0.35f, 0.70f, 0.35f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* TUCK: in the air, knees up, arms out for balance. */
    {V(0.03f, 0.64f, 0.0f), 0.25f, 0.0f, 0.0f, {FEET},
     {V(0.15f, 1.08f, -0.66f), V(0.10f, 1.02f, 0.64f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* NOSE: front hand on the nose, nose pulled up, back arm up. */
    {V(0.02f, 0.72f, 0.0f), 0.35f, 0.25f, 0.0f, {FEET}, {FREE, ARM_UP1},
     GRAB_LIFT_POS, V(0.55f, 0.0f, 0.0f), 0, V(0.0f, 0.09f, -0.40f)},
    /* TAIL: back hand on the tail, tail pulled up, front arm up. */
    {V(0.02f, 0.72f, 0.0f), 0.35f, -0.25f, 0.0f, {FEET}, {ARM_UP0, FREE},
     GRAB_LIFT_POS, V(-0.55f, 0.0f, 0.0f), 1, V(0.0f, 0.09f, 0.40f)},
    /* INDY: back hand on the toe edge between the feet, toe edge tweaked
     * up, front arm up. */
    {V(0.02f, 0.72f, 0.0f), 0.30f, 0.0f, 0.0f, {FEET}, {ARM_UP0, FREE},
     GRAB_LIFT_POS, V(0.0f, 0.0f, 0.50f), 1, V(0.13f, 0.09f, 0.04f)},
    /* MELON: front hand behind the legs on the heel edge, heel edge
     * tweaked up, back arm up. */
    {V(-0.02f, 0.72f, 0.0f), 0.30f, 0.10f, 0.0f, {FEET}, {FREE, ARM_UP1},
     GRAB_LIFT_POS, V(0.0f, 0.0f, -0.50f), 0, V(-0.13f, 0.09f, -0.02f)},
    /* MUTE: front hand on the toe edge by the nose, nose up and toe edge
     * up, back arm up. */
    {V(0.02f, 0.72f, 0.0f), 0.40f, 0.20f, 0.0f, {FEET}, {FREE, ARM_UP1},
     GRAB_LIFT_POS, V(0.30f, 0.0f, 0.40f), 0, V(0.13f, 0.09f, -0.22f)},
    /* STALEFISH: back hand behind the back leg on the heel edge by the
     * tail, tail up and heel edge up, front arm up. */
    {V(-0.02f, 0.72f, 0.0f), 0.30f, -0.20f, 0.0f, {FEET}, {ARM_UP0, FREE},
     GRAB_LIFT_POS, V(-0.30f, 0.0f, -0.40f), 1, V(-0.13f, 0.09f, 0.22f)},
    /* Grinds and slides: knees bent, arms out wide for balance (the body
     * also leans with the balance meter, game.c). The rider's contact
     * point is on the segment. 50-50: both trucks on it. */
    {V(0.03f, 0.72f, 0.0f), 0.25f, 0.0f, 0.0f, {FEET}, {ARMS_WIDE},
     V(0.0f, -0.03f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* 5-0: on the back truck, nose up, weight back. */
    {V(0.03f, 0.74f, 0.10f), 0.2f, -0.15f, 0.0f, {FEET}, {ARMS_WIDE},
     V(0.0f, 0.01f, -0.27f), V(0.22f, 0.0f, 0.0f), NO_GRAB},
    /* Nosegrind: on the front truck, tail up, weight forward. */
    {V(0.03f, 0.74f, -0.10f), 0.2f, 0.15f, 0.0f, {FEET}, {ARMS_WIDE},
     V(0.0f, 0.01f, 0.27f), V(-0.22f, 0.0f, 0.0f), NO_GRAB},
    /* Boardslide: the deck across the segment (the board's middle on it),
     * low and centred. */
    {V(0.02f, 0.70f, 0.0f), 0.3f, 0.0f, 0.0f, {FEET}, {ARMS_WIDE},
     V(0.0f, -0.07f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* Lipslide: as a boardslide, the shoulders turned the other way. */
    {V(0.02f, 0.70f, 0.0f), 0.3f, 0.0f, -0.5f, {FEET}, {ARMS_WIDE},
     V(0.0f, -0.07f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* Manual: on the back wheels, nose up, hips back, arms forward. */
    {V(0.02f, 0.80f, 0.10f), 0.15f, -0.2f, 0.0f, {FEET},
     {V(0.30f, 1.15f, -0.60f), V(0.10f, 1.10f, 0.62f)},
     V(0.0f, 0.06f, 0.0f), V(0.22f, 0.0f, 0.0f), NO_GRAB},
    /* Nose manual: on the front wheels, tail up, hips forward. */
    {V(0.02f, 0.80f, -0.10f), 0.25f, 0.2f, 0.0f, {FEET},
     {V(0.10f, 1.10f, -0.62f), V(0.30f, 1.15f, 0.60f)},
     V(0.0f, 0.06f, 0.0f), V(-0.22f, 0.0f, 0.0f), NO_GRAB},
    /* BAIL: thrown off, tumbling (game.c rolls the whole body over):
     * knees pulled up, arms flung out. The board isn't under the feet. */
    {V(0.0f, 0.70f, 0.0f), 0.5f, 0.0f, 0.0f,
     {V(0.15f, 0.30f, -0.25f), V(-0.05f, 0.38f, 0.22f)},
     {V(0.35f, 1.40f, -0.55f), V(0.20f, 1.35f, 0.60f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* SLUMP: asleep standing on the board: knees sagging, folded over
     * forward (the head hangs with the torso), arms dangling. */
    {V(-0.02f, 0.70f, 0.0f), 0.95f, 0.0f, 0.0f, {FEET},
     {V(0.34f, 0.42f, -0.20f), V(0.30f, 0.44f, 0.22f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* CRASHOUT: off the board, feet on the ground, leaning back with
     * both arms flung up from throwing it away. */
    {V(-0.03f, 0.76f, 0.0f), -0.15f, 0.0f, 0.0f,
     {V(0.0f, 0.06f, -0.17f), V(0.0f, 0.06f, 0.17f)},
     {V(0.22f, 1.62f, -0.36f), V(0.20f, 1.60f, 0.36f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* AURA_CROSS: standing tall, leaning back a touch, arms folded
     * across the chest (each hand to the other side). */
    {V(0.0f, 0.88f, 0.0f), -0.10f, 0.0f, 0.0f, {FEET},
     {V(0.20f, 1.22f, 0.10f), V(0.21f, 1.18f, -0.10f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* AURA_POINT: the front hand straight up at the sky, the back hand
     * on the hip, the body turned to the nose. */
    {V(0.0f, 0.88f, 0.0f), -0.05f, 0.08f, 0.3f, {FEET},
     {V(0.12f, 1.90f, -0.22f), V(0.10f, 0.98f, 0.24f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
    /* AURA_HEAD: hands clasped behind the head, elbows out, leaning
     * back, hips forward. */
    {V(0.04f, 0.86f, 0.0f), -0.22f, 0.0f, 0.0f, {FEET},
     {V(-0.12f, 1.58f, -0.10f), V(-0.12f, 1.58f, 0.10f)},
     V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB},
};

/* The push, regular stance (the back foot, index 1, pushes): body and feet
 * turned to face the nose, the pushing foot planted beside the front one,
 * driven back in a long stride (the skater accelerates during this:
 * PUSH_STEP_TIME .. + PUSH_TIME) with the standing knee bent deep and the
 * arms swinging against the legs, then lifted and brought back. */
#define PUSH_TWIST 1.45f
#define PUSH_FRONT V(0.0f, 0.16f, -0.18f)
#define PUSH_ON_BOARD V(0.0f, 0.16f, 0.20f)
#define PUSH_HANDS_MID V(-0.24f, 0.95f, -0.05f), V(0.24f, 0.95f, -0.05f)
#define PUSH_KEYS 5
static const struct {
  float t;
  pose_t pose;
} k_push[PUSH_KEYS] = {
    {0.0f,
     {V(0.0f, 0.82f, -0.08f), 0.2f, 0.0f, PUSH_TWIST,
      {PUSH_FRONT, PUSH_ON_BOARD}, {PUSH_HANDS_MID},
      V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB}},
    /* planted beside the front foot; the other arm forward */
    {PUSH_STEP_TIME,
     {V(0.02f, 0.70f, -0.10f), 0.35f, 0.0f, PUSH_TWIST,
      {PUSH_FRONT, V(0.28f, 0.05f, -0.12f)},
      {V(-0.24f, 1.00f, -0.42f), V(0.24f, 0.92f, 0.12f)},
      V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB}},
    /* end of the kick: foot far back, leaning into it, arms swapped */
    {PUSH_STEP_TIME + PUSH_TIME,
     {V(0.02f, 0.62f, -0.08f), 0.5f, 0.0f, PUSH_TWIST,
      {PUSH_FRONT, V(0.26f, 0.05f, 0.45f)},
      {V(-0.24f, 0.92f, 0.15f), V(0.24f, 0.95f, -0.55f)},
      V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB}},
    /* foot lifted behind, swinging back */
    {PUSH_STEP_TIME + PUSH_TIME + 0.16f,
     {V(0.01f, 0.74f, -0.08f), 0.35f, 0.0f, PUSH_TWIST,
      {PUSH_FRONT, V(0.20f, 0.30f, 0.38f)}, {PUSH_HANDS_MID},
      V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB}},
    {PUSH_CYCLE,
     {V(0.0f, 0.82f, -0.08f), 0.2f, 0.0f, PUSH_TWIST,
      {PUSH_FRONT, PUSH_ON_BOARD}, {PUSH_HANDS_MID},
      V(0.0f, 0.0f, 0.0f), V(0.0f, 0.0f, 0.0f), NO_GRAB}},
};

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

/* Board offset: pivot about its turning centre, then move. */
static mat4_t board_matrix(vec3_t pos, vec3_t rot) {
  mat4_t m = m4_translate(v3(pos.x, pos.y + RIG_BOARD_PIVOT, pos.z));
  mat4_t r = m4_rotate_y(rot.y);
  m = m4_mul(&m, &r);
  r = m4_rotate_x(rot.x);
  m = m4_mul(&m, &r);
  r = m4_rotate_z(rot.z);
  m = m4_mul(&m, &r);
  r = m4_translate(v3(0.0f, -RIG_BOARD_PIVOT, 0.0f));
  return m4_mul(&m, &r);
}

static vec3_t xform(const mat4_t *m, vec3_t p) {
  vec4_t q = m4_mul_point(m, p);
  return v3(q.x, q.y, q.z);
}

/* Mirror across the board's middle (z -> -z), swapping the sides. */
static pose_t mirror_pose(const pose_t *p) {
  pose_t m = *p;
  for (int i = 0; i < 2; i++) {
    m.foot[i] = v3(p->foot[1 - i].x, p->foot[1 - i].y, -p->foot[1 - i].z);
    m.hand[i] = v3(p->hand[1 - i].x, p->hand[1 - i].y, -p->hand[1 - i].z);
  }
  m.hip.z = -p->hip.z;
  m.side = -p->side;
  m.twist = -p->twist;
  m.board_pos.z = -p->board_pos.z;
  m.board_rot.x = -p->board_rot.x;
  m.board_rot.y = -p->board_rot.y;
  if (p->grab_hand >= 0) m.grab_hand = (int8_t)(1 - p->grab_hand);
  m.grab_pt.z = -p->grab_pt.z;
  return m;
}

static rig_pose_t resolve(const pose_t *p) {
  rig_pose_t r;
  mat4_t b = board_matrix(p->board_pos, p->board_rot);
  r.hip = p->hip;
  r.lean = p->lean;
  r.side = p->side;
  r.twist = p->twist;
  for (int i = 0; i < 2; i++) {
    r.foot[i] = xform(&b, p->foot[i]);
    r.hand[i] = p->hand[i];
  }
  r.board_pos = p->board_pos;
  r.board_rot = p->board_rot;
  r.grab_hand = p->grab_hand;
  r.grab_pt = p->grab_pt;
  r.attach = p->grab_hand >= 0 ? 1.0f : 0.0f;
  if (p->grab_hand >= 0) r.hand[p->grab_hand] = xform(&b, p->grab_pt);
  return r;
}

static rig_pose_t blend(const rig_pose_t *a, const rig_pose_t *b, float t) {
  rig_pose_t r;
  r.hip = v3_lerp(a->hip, b->hip, t);
  r.lean = lerpf(a->lean, b->lean, t);
  r.side = lerpf(a->side, b->side, t);
  r.twist = lerpf(a->twist, b->twist, t);
  for (int i = 0; i < 2; i++) {
    r.foot[i] = v3_lerp(a->foot[i], b->foot[i], t);
    r.hand[i] = v3_lerp(a->hand[i], b->hand[i], t);
  }
  r.board_pos = v3_lerp(a->board_pos, b->board_pos, t);
  r.board_rot = v3_lerp(a->board_rot, b->board_rot, t);
  r.attach = lerpf(a->attach, b->attach, t);
  const rig_pose_t *g = b->grab_hand >= 0 ? b : a;
  r.grab_hand = g->grab_hand;
  r.grab_pt = g->grab_pt;
  return r;
}

rig_pose_t rig_push_pose(float t, bool mirror) {
  int k = 0;
  while (k < PUSH_KEYS - 2 && t >= k_push[k + 1].t) k++;
  float u = (t - k_push[k].t) / (k_push[k + 1].t - k_push[k].t);
  u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
  pose_t a = k_push[k].pose, b = k_push[k + 1].pose;
  if (mirror) {
    a = mirror_pose(&a);
    b = mirror_pose(&b);
  }
  rig_pose_t ra = resolve(&a), rb = resolve(&b);
  return blend(&ra, &rb, u);
}

void rig_reset(rig_t *r) {
  r->target = POSE_RIDE;
  r->mirror = false;
  r->w = 1.0f;
  r->blend = POSE_BLEND_TIME;
  r->cur = resolve(&k_poses[POSE_RIDE]);
  r->from = r->cur;
}

void rig_update(rig_t *r, int target, bool mirror, float push_t,
                float blend_s) {
  if (target != RIG_PUSH) mirror = false;
  if (target != r->target || mirror != r->mirror) {
    r->from = r->cur;
    r->target = target;
    r->mirror = mirror;
    r->w = 0.0f;
    r->blend = blend_s;
  }
  r->w += TICK_DT / r->blend;
  if (r->w > 1.0f) r->w = 1.0f;
  rig_pose_t goal = target == RIG_PUSH ? rig_push_pose(push_t, mirror)
                                       : resolve(&k_poses[target]);
  float t = r->w * r->w * (3.0f - 2.0f * r->w); /* ease in and out */
  r->cur = blend(&r->from, &goal, t);
}

/* Two-bone IK: from root toward target with bones a then b, the middle
 * joint bending toward `pole`. Unreachable targets get as close as they
 * can. */
static void ik(vec3_t root, vec3_t target, float a, float b, vec3_t pole,
               vec3_t *mid, vec3_t *end) {
  vec3_t d = v3_sub(target, root);
  float len = v3_length(d);
  vec3_t dir = len > 1e-6f ? v3_scale(d, 1.0f / len) : v3(0.0f, -1.0f, 0.0f);
  float lo = (a > b ? a - b : b - a) + 1e-3f, hi = a + b - 1e-4f;
  float dist = len < lo ? lo : len > hi ? hi : len;
  float x = (a * a - b * b + dist * dist) / (2.0f * dist);
  float h2 = a * a - x * x;
  float h = h2 > 0.0f ? m_sqrtf(h2) : 0.0f;
  vec3_t perp = v3_sub(pole, v3_scale(dir, v3_dot(pole, dir)));
  float pl = v3_length(perp);
  perp = pl > 1e-6f ? v3_scale(perp, 1.0f / pl) : v3(1.0f, 0.0f, 0.0f);
  *mid = v3_add(root, v3_add(v3_scale(dir, x), v3_scale(perp, h)));
  *end = v3_add(root, v3_scale(dir, dist));
}

/* A bone's frame: joint at `from`, hanging (-y) toward `to`, facing +x as
 * close to `face` as it can. */
static mat4_t bone(vec3_t from, vec3_t to, vec3_t face) {
  vec3_t y = v3_sub(from, to);
  float l = v3_length(y);
  y = l > 1e-6f ? v3_scale(y, 1.0f / l) : v3(0.0f, 1.0f, 0.0f);
  vec3_t x = v3_sub(face, v3_scale(y, v3_dot(face, y)));
  l = v3_length(x);
  x = l > 1e-6f ? v3_scale(x, 1.0f / l) : v3(1.0f, 0.0f, 0.0f);
  return m4_from_basis(x, y, v3_cross(x, y), from);
}

/* Pelvis and torso frames for a hip position and the pose's turns. */
static void trunk(const rig_pose_t *p, vec3_t hip, float waist_up,
                  mat4_t *pelvis, mat4_t *torso) {
  *pelvis = m4_translate(hip);
  mat4_t t = m4_rotate_y(p->twist * PELVIS_TWIST);
  *pelvis = m4_mul(pelvis, &t);
  *torso = m4_translate(v3(0.0f, waist_up, 0.0f));
  *torso = m4_mul(pelvis, torso);
  t = m4_rotate_y(p->twist * (1.0f - PELVIS_TWIST));
  *torso = m4_mul(torso, &t);
  t = m4_rotate_z(-p->lean);
  *torso = m4_mul(torso, &t);
  t = m4_rotate_x(-p->side);
  *torso = m4_mul(torso, &t);
}

void rig_build(const rig_t *r, const rig_body_t *b, rig_out_t *out) {
  const rig_pose_t *p = &r->cur;
  const rig_body_t *b0 = &k_rig_body_base;
  mat4_t board = board_matrix(p->board_pos, p->board_rot);

  /* The pose's hips, raised or lowered with the legs' length. */
  const float leg_k = (b->thigh + b->shin) / (b0->thigh + b0->shin);
  vec3_t hip = p->hip;
  hip.y = ANKLE_Y + (p->hip.y - ANKLE_Y) * leg_k;
  mat4_t pelvis, torso, pelvis0, torso0;
  trunk(p, hip, b->waist_up, &pelvis, &torso);
  trunk(p, p->hip, b0->waist_up, &pelvis0, &torso0);
  out->part[RIG_PELVIS] = pelvis;
  out->part[RIG_TORSO] = torso;
  mat4_t t = m4_translate(v3(0.0f, b->neck_up, 0.0f));
  out->part[RIG_HEAD] = m4_mul(&torso, &t);

  /* Arms first: a grabbing hand decides where the board goes. A free
   * hand's target keeps its place relative to the shoulder, scaled with
   * the arm; a grabbing one goes to the board as it is. */
  const float arm_k =
      (b->upper_arm + b->forearm) / (b0->upper_arm + b0->forearm);
  for (int i = 0; i < 2; i++) {
    float s = i ? 1.0f : -1.0f;
    vec3_t sh = xform(&torso, v3(0.0f, b->shoulder_up, s * b->shoulder_half));
    vec3_t sh0 =
        xform(&torso0, v3(0.0f, b0->shoulder_up, s * b0->shoulder_half));
    vec3_t target = v3_add(sh, v3_scale(v3_sub(p->hand[i], sh0), arm_k));
    if (i == p->grab_hand)
      target = v3_lerp(target, p->hand[i], p->attach);
    vec3_t pole = m4_mul_dir(&torso, v3(-0.6f, -0.4f, s * 0.7f));
    vec3_t elbow, hand;
    ik(sh, target, b->upper_arm, b->forearm, pole, &elbow, &hand);
    vec3_t face = m4_mul_dir(&torso, v3(1.0f, 0.0f, 0.0f));
    out->part[RIG_UPPER_ARM0 + i] = bone(sh, elbow, face);
    out->part[RIG_FOREARM0 + i] = bone(elbow, hand, face);
    out->hand[i] = hand;
  }
  /* The board (and the feet on it) follows the grabbing hand. */
  vec3_t shift = v3(0.0f, 0.0f, 0.0f);
  out->grab_pt = xform(&board, p->grab_pt);
  if (p->attach > 0.0f && p->grab_hand >= 0) {
    shift = v3_scale(v3_sub(out->hand[p->grab_hand], out->grab_pt),
                     p->attach);
    mat4_t m = m4_translate(shift);
    board = m4_mul(&m, &board);
    out->grab_pt = xform(&board, p->grab_pt);
  }
  out->board = board;

  vec3_t knee_dir = m4_mul_dir(&pelvis, v3(1.0f, 0.0f, 0.0f));
  for (int i = 0; i < 2; i++) {
    float s = i ? 1.0f : -1.0f;
    vec3_t hj = xform(&pelvis, v3(0.0f, -b->hip_drop, s * b->hip_half));
    vec3_t pole = v3_add(knee_dir, v3(0.0f, 0.0f, s * 0.1f));
    vec3_t knee, ankle;
    vec3_t target = v3_add(p->foot[i], v3_scale(shift, 1.0f));
    ik(hj, target, b->thigh, b->shin, pole, &knee, &ankle);
    out->part[RIG_THIGH0 + i] = bone(hj, knee, knee_dir);
    out->part[RIG_SHIN0 + i] = bone(knee, ankle, knee_dir);
    /* Feet stay flat on the board, at the ankle, turned with the body
     * (pushing: pointing forward). */
    mat4_t foot = m4_rotate_y(p->twist);
    foot = m4_mul(&board, &foot);
    foot.m[0][3] = ankle.x;
    foot.m[1][3] = ankle.y;
    foot.m[2][3] = ankle.z;
    out->part[RIG_FOOT0 + i] = foot;
    out->ankle[i] = ankle;
  }
}
