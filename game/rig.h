/* The rider's skeleton and pose system.
 *
 * Parts: pelvis, torso (with head), and two each of thigh, shin, foot,
 * upper arm and forearm (meshes.h). Index 0 of a pair is on the nose side
 * (-z), 1 on the tail side. Everything is in the board's riding frame: x
 * toward the toe side (the rider faces +x), y up, z toward the tail, origin
 * at the board's contact point.
 *
 * A pose (pose_t, static const, in flash) gives the hip position, the
 * torso's lean, the ankle and hand targets and an offset for the board.
 * Knees and elbows come from two-bone IK, so poses blend by just
 * interpolating targets. Ankles are given on the board: they move with its
 * offset (a grab lifts the board, and the feet with it). A grab pose names
 * the hand that holds the board and the point it holds; the board is then
 * moved so that point is exactly at the hand.
 *
 * rig_update() cross-fades from a snapshot of the current pose to the
 * target over a blend time. The push is a keyframed cycle sampled by the
 * skater's push phase, mirrored (the other foot pushes) when riding fakie. */
#ifndef GAME_RIG_H
#define GAME_RIG_H

#include <stdbool.h>
#include <stdint.h>

#include "render/math3d.h"
#include "render/mesh.h"

/* Bone lengths of the base rider (a character's own are in its
 * rig_body_t; tools/gen-characters.py scales these). */
#define RIG_THIGH 0.38f
#define RIG_SHIN 0.36f
#define RIG_UPPER_ARM 0.30f
#define RIG_FOREARM 0.31f
/* Height of the board's turning centre above its contact point. */
#define RIG_BOARD_PIVOT 0.06f

/* Static poses. */
enum {
  POSE_RIDE,
  POSE_CROUCH,
  POSE_TUCK,
  POSE_GRAB_NOSE,
  POSE_GRAB_TAIL,
  POSE_GRAB_INDY,
  POSE_GRAB_MELON,
  POSE_GRAB_MUTE,
  POSE_GRAB_STALEFISH,
  POSE_GRIND_5050,
  POSE_GRIND_5_0,
  POSE_GRIND_NOSE,
  POSE_BOARDSLIDE,
  POSE_LIPSLIDE,
  POSE_MANUAL,
  POSE_NOSE_MANUAL,
  POSE_BAIL,
  POSE_SLUMP,    /* asleep on the board (QUIRK_EV_SLEEP) */
  POSE_CRASHOUT, /* off the board, standing, having thrown it */
  POSE_EXTEND,   /* legs pushed straight: letting go of a pump */
  POSE_COUNT,
  RIG_PUSH = POSE_COUNT /* rig target: the push cycle */
};

typedef struct {
  vec3_t hip;                  /* pelvis centre */
  float lean, side, twist;     /* torso: toward the toes, toward the nose,
                                  turned toward the nose (rad) */
  vec3_t foot[2];              /* ankles, on the board (move with it) */
  vec3_t hand[2];
  vec3_t board_pos;            /* board offset */
  vec3_t board_rot;            /* rad about x (+ nose up), y, z (+ toe
                                  edge up) */
  int8_t grab_hand;            /* hand holding the board, -1 for none */
  vec3_t grab_pt;              /* ... at this point on the board */
} pose_t;

extern const pose_t k_poses[POSE_COUNT];

/* A pose with its targets in the riding frame, ready to blend. */
typedef struct {
  vec3_t hip;
  float lean, side, twist;
  vec3_t foot[2], hand[2];
  vec3_t board_pos, board_rot;
  float attach; /* 0..1: how much the board follows the grabbing hand */
  int grab_hand;
  vec3_t grab_pt;
} rig_pose_t;

typedef struct {
  int target;   /* POSE_* or RIG_PUSH */
  bool mirror;  /* push with the other foot (fakie) */
  float w;      /* cross-fade progress 0..1 */
  float blend;  /* s for this cross-fade */
  rig_pose_t from, cur;
} rig_t;

enum {
  RIG_PELVIS,
  RIG_TORSO,
  RIG_HEAD,   /* on the torso, neck_up above the waist */
  RIG_THIGH0, RIG_THIGH1,
  RIG_SHIN0, RIG_SHIN1,
  RIG_FOOT0, RIG_FOOT1,
  RIG_UPPER_ARM0, RIG_UPPER_ARM1,
  RIG_FOREARM0, RIG_FOREARM1,
  RIG_PARTS
};

typedef struct {
  mat4_t part[RIG_PARTS]; /* each part's mesh -> riding frame */
  mat4_t board;           /* board offset (riding frame) */
  vec3_t hand[2];         /* where the hands ended up */
  vec3_t ankle[2];
  vec3_t grab_pt;         /* the held point on the board, after the offset */
} rig_out_t;

/* A skeleton's sizes (m): bones, then where the joints are: hips
 * hip_drop below the pelvis centre and hip_half either side; the torso's
 * origin waist_up above the pelvis centre; shoulders shoulder_up above
 * it and shoulder_half either side; the head neck_up above it. Poses are
 * made for the base rider (k_rig_body_base) and fitted to the others:
 * the hips raised or lowered with the legs' length, free hands kept
 * where they are relative to the shoulders, scaled with the arms. */
typedef struct {
  float thigh, shin, upper_arm, forearm;
  float hip_drop, hip_half, waist_up, shoulder_up, shoulder_half, neck_up;
} rig_body_t;
extern const rig_body_t k_rig_body_base;

void rig_reset(rig_t *r);
/* One tick: blend toward `target` (a new target or mirror starts a new
 * cross-fade over `blend` s). push_t is the push phase for RIG_PUSH. */
void rig_update(rig_t *r, int target, bool mirror, float push_t,
                float blend);
/* Solves the current pose for a skeleton: part transforms, board
 * offset, hands. */
void rig_build(const rig_t *r, const rig_body_t *body, rig_out_t *out);
/* Solves a pose (rig_build does it for the rig's current one). */
void rig_build_pose(const rig_pose_t *p, const rig_body_t *body,
                    rig_out_t *out);
/* Pose a, moved t (0..1, linear) of the way to pose b: for figures that
 * aren't the rider (strike.c), posed straight from their own timeline. */
rig_pose_t rig_pose_mix(const pose_t *a, const pose_t *b, float t);
/* The push cycle's pose at phase t (s), mirrored or not (for tests). */
rig_pose_t rig_push_pose(float t, bool mirror);

#endif
