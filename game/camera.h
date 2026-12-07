/* Chase camera: behind and above the skater, lagging smoothly on turns,
 * raising its view in the air, and kept out of the park's geometry.
 * Updated once per physics tick; tuning constants in tuning.h. */
#ifndef GAME_CAMERA_H
#define GAME_CAMERA_H

#include "render/math3d.h"
#include "skater.h"

typedef struct {
  float yaw;      /* heading the camera looks along (0 = -z, + = left) */
  float ride_y;   /* rider height, lagged */
  float air;      /* 0 grounded .. 1 airborne, eased */
  float vert;     /* 0 .. 1, eased: in an air off the vertical */
  float vert_side; /* +1 / -1: which way the camera swings for it */
  float manual;   /* 0 .. 1, eased: manualling */
  float manual_side; /* +1 / -1: which way the camera swings for it */
  float flip;     /* 0 .. 1, eased: in an air with a body flip */
  float flip_side; /* +1 / -1: which way the camera swings for it */
  /* Riding a surface any way up (park_surface_free: pipes, loops,
   * lofted ramps): `roll` eases to 1 and `up` (the camera's up) toward
   * the board's, so the view rolls round with it; off it, back to 0 and
   * the world's up (exactly, once close). */
  float roll;
  vec3_t up;
  vec3_t focus;   /* point looked at, lagged */
  vec3_t ideal;   /* lagged position, before collision */
  vec3_t eye;     /* final position: ideal, moved out of geometry */
} chase_cam_t;

/* Snaps straight to the resting position behind the skater. */
void cam_reset(chase_cam_t *c, const skater_t *sk);
void cam_update(chase_cam_t *c, const skater_t *sk);
/* The camera position nearest `ideal` with a clear view of `focus` (the
 * collision search cam_update runs every tick; the benchmark uses it to
 * cost the camera along its fly path). */
vec3_t cam_clear_view(vec3_t focus, vec3_t ideal);

#endif
