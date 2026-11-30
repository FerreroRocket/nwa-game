/* Every tuning constant for the skater's physics and the chase camera.
 * Units: metres, seconds, radians (DEG2RAD for degrees). Physics runs at
 * TICK_HZ (platform.h); nothing here depends on the render rate.
 *
 * "Lag" constants are time constants: each tick a smoothed value moves
 * dt / (lag + dt) of the way to its target, so after `lag` seconds it has
 * covered about 63% of a step change. */
#ifndef GAME_TUNING_H
#define GAME_TUNING_H

#include "../platform/platform.h"

#define TICK_DT (1.0f / (float)TICK_HZ)
#define GRAVITY 9.8f

/* Pushing (UP). Each kick accelerates for PUSH_TIME, then the next can't
 * start for PUSH_COOLDOWN. Holding UP keeps kicking. A kick adds
 * PUSH_ACCEL * PUSH_TIME (1.35 m/s), but never takes you past
 * PUSH_MAX_SPEED. Only on near-flat ground (normal.y >= PUSH_MIN_UP). */
#define PUSH_ACCEL 9.0f
#define PUSH_TIME 0.15f
#define PUSH_COOLDOWN 0.33f
#define PUSH_MAX_SPEED 7.6f
#define PUSH_MIN_UP 0.9f

/* Carving (LEFT/RIGHT, grounded): the board yaws about its up axis at
 * CARVE_RATE, easing to CARVE_RATE_FAST at CARVE_FAST_SPEED and above. The
 * wheels turn the velocity toward the board's direction at GRIP (1/s),
 * keeping its magnitude. */
#define CARVE_RATE 2.6f
#define CARVE_RATE_FAST 1.7f
#define CARVE_FAST_SPEED 7.0f
#define GRIP 14.0f

/* Braking / powerslide (DOWN, grounded): the board kicks sideways
 * (SLIDE_ANGLE, eased in over SLIDE_LAG), grip drops to SLIDE_GRIP so the
 * velocity drifts, and it decelerates at BRAKE_DECEL. Carving while sliding
 * pivots at SLIDE_CARVE_RATE. */
#define BRAKE_DECEL 5.5f
#define SLIDE_GRIP 2.5f
#define SLIDE_ANGLE DEG2RAD(75.0f)
#define SLIDE_LAG 0.08f
#define SLIDE_CARVE_RATE 3.2f

/* Friction, always on while grounded: rolling resistance (constant) plus
 * air drag (k v^2). Below STOP_SPEED on flat ground, the board stops. */
#define ROLL_DECEL 0.25f
#define AIR_DRAG 0.004f
#define STOP_SPEED 0.08f

/* Staying on the surface. Each grounded tick the board snaps to the topmost
 * surface within SNAP_ABOVE above / SNAP_BELOW below it whose normal is
 * within SNAP_MAX_TURN of the current one; with none, it goes airborne.
 * Walls: the board is a circle of BOARD_RADIUS in the ground plane; solids
 * taller than STEP_HEIGHT above it block it, bouncing WALL_BOUNCE of the
 * speed into the wall back out. */
#define SNAP_ABOVE 0.12f
#define SNAP_BELOW 0.35f
#define SNAP_MAX_TURN DEG2RAD(40.0f)
#define BOARD_RADIUS 0.3f
#define STEP_HEIGHT 0.08f
#define WALL_BOUNCE 0.3f

/* Air. LEFT/RIGHT spin the board about its own up axis. A landing whose
 * board up is within LAND_MAX_TILT of the surface normal is clean and keeps
 * all the speed along the surface; otherwise it's a bail and keeps
 * BAIL_KEEP of it. Leaving a ramp's coping going up, the board is put
 * LIP_ASSIST in front of the coping, moving straight up, so it comes back
 * down into the transition. */
#define AIR_SPIN_RATE 5.0f
#define LAND_MAX_TILT DEG2RAD(45.0f)
#define BAIL_KEEP 0.3f
#define LIP_ASSIST 0.03f

/* Visual only: the rider leans into carves (LEAN_ANGLE, LEAN_LAG). */
#define LEAN_ANGLE DEG2RAD(14.0f)
#define LEAN_LAG 0.12f

/* Chase camera. It sits CAM_DIST behind the rider (horizontally) and
 * CAM_HEIGHT above, looking at a point CAM_LOOK_HEIGHT above the board.
 * Its heading follows the rider's horizontal velocity (CAM_YAW_LAG), fully
 * once moving at CAM_TRACK_SPEED, less when slower, not at all in the air;
 * near standstill it follows the board instead. In the air it rises by
 * CAM_AIR_RAISE and looks CAM_AIR_LOOK_UP higher (eased over CAM_AIR_LAG).
 * Height follows the rider with CAM_HEIGHT_LAG, position with CAM_POS_LAG.
 * It's kept CAM_MARGIN clear of all geometry (the near plane is
 * CAM_NEAR), and its line of sight to the look point CAM_RAY_MARGIN clear:
 * if that line is blocked, it moves in front of the obstacle (or above it,
 * if that keeps it further back); if it would end up closer than
 * CAM_MIN_DIST, it swings around the rider to a clear spot. It eases to that position over
 * CAM_EYE_LAG, unless the eased position's view would be blocked. */
#define CAM_DIST 4.4f
#define CAM_HEIGHT 1.8f
#define CAM_LOOK_HEIGHT 1.0f
#define CAM_TRACK_SPEED 1.5f
#define CAM_YAW_LAG 0.3f
#define CAM_HEIGHT_LAG 0.25f
#define CAM_POS_LAG 0.1f
#define CAM_FOCUS_LAG 0.06f
#define CAM_AIR_RAISE 0.5f
#define CAM_AIR_LOOK_UP 0.4f
#define CAM_AIR_LAG 0.25f
#define CAM_MARGIN 0.4f
#define CAM_RAY_MARGIN 0.1f
#define CAM_MIN_DIST 1.5f
#define CAM_EYE_LAG 0.15f
#define CAM_FOVY_DEG 60.0f
#define CAM_NEAR 0.3f

#endif
