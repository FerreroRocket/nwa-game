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

/* Pushing (OK). A push is a cycle of PUSH_CYCLE: the back foot steps off
 * (PUSH_STEP_TIME), kicks along the ground (PUSH_TIME, accelerating at
 * PUSH_ACCEL: this is when the speed comes), then returns to the board.
 * Holding OK keeps pushing, one cycle after another. A kick adds
 * PUSH_ACCEL * PUSH_TIME (2.5 m/s), but never takes you past
 * PUSH_MAX_SPEED. Only on near-flat ground (normal.y >= PUSH_MIN_UP);
 * braking or leaving the ground cancels it. */
#define PUSH_ACCEL 9.0f
#define PUSH_STEP_TIME 0.22f
#define PUSH_TIME 0.28f
#define PUSH_CYCLE 0.84f
#define PUSH_MAX_SPEED 8.5f
#define PUSH_MIN_UP 0.9f

/* Wheels. Velocity and board heading are separate. Each grounded tick the
 * velocity splits into the part along the board's rolling axis and the
 * sideways part. The along part rolls freely either way (nose first =
 * regular, tail first = fakie), slowed only by the friction below. Rolling,
 * the sideways part is scrubbed off by tyre grip, at most GRIP m/s^2, so
 * turning the board never snaps the velocity round: carves curve as fast
 * as the grip allows. Powersliding (DOWN held), the wheels skid: the whole
 * velocity slows along its own direction at SLIDE_GRIP m/s^2 times how far
 * across the motion the board is (full when square across), so the slide
 * holds its line. */
#define GRIP 20.0f
#define SLIDE_GRIP 7.0f

/* Carving (LEFT/RIGHT, grounded): the board yaws about its up axis at
 * CARVE_RATE, easing to CARVE_RATE_FAST at CARVE_FAST_SPEED and above. */
#define CARVE_RATE 2.6f
#define CARVE_RATE_FAST 1.7f
#define CARVE_FAST_SPEED 7.0f

/* Powerslide (DOWN, grounded). Alone, it pivots the board toward 90
 * degrees across the motion (to the side last steered; left at first) and
 * holds it there: a hard brake. With LEFT/RIGHT it pivots that way, but
 * never past square across the motion (no spinning round into fakie).
 * Both turn at SLIDE_PIVOT_RATE while the board is in line with the
 * motion; the wheels scrubbing sideways resist, so it slows to
 * (1 - SLIDE_PIVOT_RESIST) of that when square across. The rate needs
 * speed: at a standstill it is CARVE_RATE, rising to the full rate at
 * SLIDE_PIVOT_FULL_SPEED. A rider counts as fakie/regular once rolling at
 * FAKIE_MIN_SPEED along the board. */
#define SLIDE_PIVOT_RATE 4.0f
#define SLIDE_PIVOT_RESIST 0.35f
#define SLIDE_PIVOT_FULL_SPEED 3.0f
#define FAKIE_MIN_SPEED 0.3f

/* Friction, always on while grounded: rolling resistance (constant, along
 * the board) plus air drag (k v^2). Below STOP_SPEED on flat ground, the
 * board stops. */
#define ROLL_DECEL 0.25f
#define AIR_DRAG 0.004f
/* On a pipe or a loop the wheels' grip and rolling resistance follow the
 * load (how hard the surface presses the board, in g: v^2 x the bend +
 * gravity's push into it): grip is GRIP at TUBE_GRIP_FULL g and above,
 * less below it, none at 0 (a slow carve high on the wall slides down
 * it); rolling resistance is ROLL_DECEL x TUBE_ROLL_PER_G per g. The
 * auto-pump's held energy ends on them. */
/* In a bent tube (a sweep), how much of the bend the board follows by
 * itself (1: all of it; the rest is up to the wall, and the steering). */
#define TUBE_FOLLOW 1.0f
/* ... and, not steering in one, the time (s) the rider takes to make for
 * its bottom (and to ease the motion across it to that). */
#define TUBE_SETTLE 0.8f
#define TUBE_GRIP_FULL 1.0f
#define TUBE_ROLL_PER_G 0.5f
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

/* Dropping in: rolling off a deck over a vertical coping slower than
 * DROP_IN_MAX_SPEED puts the board on the wall below the coping, its speed
 * turned down the face (faster, it flies off into the air). Full pushing
 * speed still drops in: rolling in fast is how a big bowl gets going. */
#define DROP_IN_MAX_SPEED 9.0f
/* ... and off a strip's piece onto a roll-in steeper than this (its fall
 * per metre: 45 degrees) just ahead (park.c strip_drop_in). */
#define STRIP_DROP_IN_G 1.0f

/* Popping near the top of a vertical wall (board up within
 * LIP_POP_MAX_UP of horizontal), moving up, adds LIP_POP_SCALE of the pop
 * along the motion instead of off the wall: an ollie at the lip for a
 * higher air (once per climb: it resets going down or on the flat). */
/* In an air off a vertical lip, with LEFT/RIGHT not held, the board
 * turns (about its up) toward its path along the wall, either end
 * leading, easing over LIP_AIR_TURN_LAG; corrections under
 * LIP_AIR_TURN_MIN are left alone. Angled airs come down lined up. */
#define LIP_AIR_TURN_LAG 0.15f
#define LIP_AIR_TURN_MIN DEG2RAD(2.0f)
#define LIP_POP_MAX_UP 0.4f
#define LIP_POP_SCALE 0.4f

/* Auto-pump. Landing back into a transition after
 * an air off its vertical lip (with the re-entry helper on) pumps. From
 * that landing (or a drop-in) the energy (v^2/2 + g y) is held for
 * PUMP_REF_TIME s while riding (no friction losses; braking or landing
 * anywhere else ends it), so a pass costs the same on a big bowl as on a
 * small one, and the next landing gives back anything lost. Then its
 * speed is scaled by (1 + b): with a trick in the air,
 * b = q (PUMP_GAIN + PUMP_SCORE_GAIN min(score / PUMP_SCORE_FULL, 1)),
 * q = 1 for a CLEAN landing, PUMP_SKETCHY_Q for a SKETCHY one; with no
 * trick, b = -PUMP_PLAIN_LOSS. The result is capped at PUMP_TOP_SPEED (a
 * landing already faster keeps its speed, less the plain loss). */
#define PUMP_REF_TIME 6.0f
#define PUMP_GAIN 0.08f
#define PUMP_SCORE_GAIN 0.04f
#define PUMP_SCORE_FULL 1000.0f
#define PUMP_SKETCHY_Q 0.5f
#define PUMP_PLAIN_LOSS 0.04f
#define PUMP_TOP_SPEED 8.0f

/* Pumping: the PUMP_KEY number key (always that key, whichever way the
 * rider faces), on a curved wall (quarter pipe, half pipe or bowl
 * transition rising to vertical: not kickers or slopes; park.h
 * park_pump_wall). There it never starts a manual (held on from
 * a pump, it can't start one on the flat either, until pressed again).
 *
 * A pass is one trip down a wall: it starts at the top (the motion turns
 * downward on the wall, or landing or dropping in going down) and ends at
 * the bottom (no longer going down, or off the curve onto the flat).
 * Held while going down, the key adds energy per kg at
 *   PUMP_ACCEL q_press g s(n) |dy| f,  s(n) = 2 n.y sqrt(1 - n.y^2),
 * s the surface's pull shape: 0 on flat and on vertical, 1 at 45 degrees
 * (a full held descent of a quarter circle of radius r is worth
 * PUMP_ACCEL g 2r/3, so bigger walls give more a pump). q_press is the
 * press timing: the time between the top and the press (or how long it
 * was already held at the top, or before a landing) scored by
 * pump_timing(): 1 within PUMP_SWEET, falling linearly to 0 at
 * PUMP_TIMING_ZERO. At the end of the pass the release is scored the same
 * way (the time between the bottom and letting go, either way round),
 * and the share of the pass's gain the release missed, (1 - q_release),
 * is taken back. Holding the key while climbing a wall costs
 * PUMP_CLIMB_LOSS g s(n) dy. A pass's quality q = q_press q_release;
 * PUMP_GOOD_Q and up shows PUMP!, PUMP_PERFECT_Q and up PERFECT PUMP.
 *
 * No fixed top speed: the gain fades with the height it would carry the
 * rider above the wall's coping, A = E / g - coping y (metres; none
 * below the coping): f = 1 / (1 + (A / A_ref)^2), with A_ref =
 * max(PUMP_FADE_AIR_MIN, PUMP_FADE_AIR_FRAC x wall height) x the rider's
 * pump_speed^2. Pumped energy isn't added to the auto-pump's held energy
 * (only a landing sets that), so drag and the plain loss work on it: how
 * well the passes are timed sets where the speed levels off. The pause
 * menu's PUMP FADE: OFF drops f (only the losses then slow it). */
#define PUMP_KEY 2 /* the tail key (a manual off the walls) */
#define PUMP_ACCEL 1.5f
#define PUMP_CLIMB_LOSS 0.25f
#define PUMP_SWEET 0.05f
#define PUMP_TIMING_ZERO 0.25f
#define PUMP_GOOD_Q 0.7f
#define PUMP_PERFECT_Q 0.95f
#define PUMP_FADE_AIR_MIN 1.5f
#define PUMP_FADE_AIR_FRAC 1.0f
#define PUMP_EXTEND_TIME 0.25f /* the legs-extended pose after a pump */
#define PUMP_POPUP_TIME 0.8f   /* PUMP! on screen */

/* Air pump: PUMP_KEY pressed (not grabbing) no more than AIR_PUMP_WINDOW
 * s before a re-entry landing and held through it adds AIR_PUMP_BONUS q
 * to the auto-pump's b (q: 1 pressed within AIR_PUMP_SWEET of touchdown,
 * falling linearly to 0 at the window; x PUMP_SKETCHY_Q if sketchy) and
 * lifts its cap to PUMP_TOP_SPEED (1 + AIR_PUMP_CAP_EXTRA q). Pressed
 * earlier: the plain auto-pump. On an air off a lip, the key pressed when
 * the predicted time to touchdown (falling back to the takeoff height) is
 * within the window never starts a flick; nor does the key held as a
 * pump, unless pressed within FLICK_WINDOW of the flick's second key. */
#define AIR_PUMP_WINDOW 0.25f
#define AIR_PUMP_SWEET 0.067f
#define AIR_PUMP_BONUS 0.06f
#define AIR_PUMP_CAP_EXTRA 0.10f

/* Airing out: UP held as the board leaves a vertical lip, or pressed
 * within AIR_OUT_WINDOW s of leaving it (not grabbing), turns the re-entry
 * helper off for that air: a push toward the deck, enough to come down
 * AIR_OUT_DIST past the coping (AIR_OUT_PUSH_MIN..AIR_OUT_PUSH_MAX m/s),
 * and the board eases flat over AIR_OUT_LAG, to land on the deck (or the
 * ground behind the ramp, if the deck is narrow or the air short). */
#define AIR_OUT_WINDOW 0.3f
#define AIR_OUT_DIST 0.8f
#define AIR_OUT_PUSH_MIN 0.8f
#define AIR_OUT_PUSH_MAX 3.0f
#define AIR_OUT_LAG 0.1f

/* Body flips: grabbing in the air, UP starts a frontflip and DOWN a
 * backflip: rider and board turn together about the board's axle axis
 * (head back over the tail for a backflip, over the nose for a
 * frontflip; the leading end when fakie) at BODY_FLIP_RATE rad/s, pivoting
 * BODY_FLIP_PIVOT above the board, until one full turn is done; held, it
 * keeps going round at the same rate, a turn at a time (double, triple,
 * quad: no limit,
 * each turn past four scores FLIP_EXTRA_SCORE more). Landing with the
 * flip unfinished by more than LAND_FLIP_SLACK is a bail; less is
 * SKETCHY. */
#define BODY_FLIP_RATE 9.0f
#define BODY_FLIP_PIVOT 0.8f
#define FLIP_EXTRA_SCORE 1000.0f
#define LAND_FLIP_SLACK DEG2RAD(30.0f)

/* Body spins (LEFT/RIGHT in the air) count as a trick once the board has
 * turned within SPIN_SLACK of 180 degrees, 360 or 540 (the most). */
#define SPIN_SLACK DEG2RAD(30.0f)

/* Air. LEFT/RIGHT spin the board about its own up axis. A landing whose
 * board up is within LAND_MAX_TILT of the surface normal keeps the speed
 * along the surface; otherwise it's a bail, and the rider tumbles on with
 * BAIL_KEEP of it (also for every other bail). Leaving a ramp's coping going up, the board is put
 * LIP_ASSIST in front of the coping, moving straight up, so it comes back
 * down into the transition. */
#define AIR_SPIN_RATE 6.0f
/* Airs off a sloped takeoff (a kicker, a bank, part way up a transition:
 * board up between FLOW_MIN_UP and FLOW_MAX_UP from vertical) "flow":
 * the board pitches with the trajectory, then, within FLOW_ALIGN_HEIGHT
 * of the surface FLOW_PROBE_TIME ahead, lines up with that surface,
 * easing at FLOW_LAG either way. Airs off a vert wall (up near
 * horizontal) and pops on the flat keep the board as it was. */
#define FLOW_MIN_UP 0.5f
#define FLOW_MAX_UP 0.995f
#define FLOW_LAG 0.2f
#define FLOW_PROBE_TIME 0.3f
#define FLOW_ALIGN_HEIGHT 2.5f
#define LAND_MAX_TILT DEG2RAD(45.0f)
#define BAIL_KEEP 0.6f
#define LIP_ASSIST 0.03f

/* Landing quality (also see the tricks below). BAD is a bail (below): the
 * board tilted past LAND_MAX_TILT, or turned more than LAND_MAX_YAW off the
 * direction of travel (either end leading; only when moving faster than
 * LAND_YAW_MIN_SPEED along the surface), or not caught yet (a trick still
 * turning it, or still grabbed), or a body flip short by more than
 * LAND_FLIP_SLACK. SKETCHY: caught less than LAND_LATE_CATCH before
 * touching down, tilted more than LAND_CLEAN_TILT, more than LAND_CLEAN_YAW
 * off the direction of travel, or a body flip not quite finished; keeps
 * LAND_SKETCHY_KEEP. Otherwise CLEAN, keeping all of it. */
#define LAND_MAX_YAW DEG2RAD(60.0f)
#define LAND_YAW_MIN_SPEED 1.5f
#define LAND_LATE_CATCH 0.12f
#define LAND_CLEAN_TILT DEG2RAD(30.0f)
#define LAND_CLEAN_YAW DEG2RAD(30.0f)
#define LAND_SKETCHY_KEEP 0.9f
/* A landing found deeper into a surface than the tick's speed into it
 * still counts if the tick crossed into it, up to this deep (m): off a
 * coping onto the steep transition just below it, falling along it
 * (skater.c find_landing). */
#define LAND_CROSS_DEPTH 0.3f

/* Flick tricks. The number pad is a stick (8 toward the nose, 2 toward the
 * tail, in the rider's stance; mirrored when riding fakie). A gesture A->B
 * counts when the stick arrives at B no more than FLICK_WINDOW after it
 * last was at A, with only neutral (no key, or 5) in between. The stick's
 * last FLICK_HISTORY ticks are kept (40 ticks = 20 rendered frames).
 * Flick time is from the last tick at A to the first at B: at FLICK_FAST
 * or quicker the pop is POP_SPEED_MAX (straight up off the surface), at
 * FLICK_WINDOW it is POP_SPEED_MIN, linear in between. Heights: v^2 / 2g,
 * 0.29 m .. 0.66 m. */
#define FLICK_HISTORY 40
#define FLICK_WINDOW 0.2f
#define FLICK_FAST (1.0f / 60.0f)
#define POP_SPEED_MIN 2.4f
#define POP_SPEED_MAX 3.6f

/* Grabs: in the air, with the board under the feet, hold 0 and press a
 * stick direction (in the rider's stance) to start one; it lasts while 0
 * is held. It counts as a trick after GRAB_MIN_TIME, worth its score in
 * the trick table plus GRAB_SCORE_PER_S for each second held after that.
 * The board is in the hand, not under the feet: landing still holding it
 * is BAD. While 0 is held in the air, flicks are ignored. */
#define GRAB_MIN_TIME 0.15f
#define GRAB_SCORE_PER_S 100.0f

/* Grinds and slides (park.h: the segments). In the air, the board locks
 * onto a segment when all of these hold: it is within GRIND_SNAP_DIST of
 * the segment's line sideways, at least GRIND_END_MARGIN in from its ends;
 * the board's bottom is between GRIND_SNAP_BELOW below and GRIND_SNAP_ABOVE
 * above it (so a pop that just fails to clear a rail still makes it); it is
 * no longer rising faster than GRIND_SNAP_VY (so a trick off a pop has its
 * air first); it moves along the segment at GRIND_MIN_SPEED or more, within
 * GRIND_MAX_APPROACH of its direction. The board's angle to the segment
 * decides parallel (grinds) or across (slides), at 45 degrees. On it: only
 * the speed along it is kept, bleeding off at GRIND_FRICTION m/s^2 (plus
 * gravity along a slope); below GRIND_STALL_SPEED the board drops off to
 * the side. Popping off (any pop gesture) adds GRIND_EXIT_SIDE m/s toward
 * the side it came from; that segment can't be locked again for
 * GRIND_RELOCK_TIME. Rolling off an end just falls. */
#define GRIND_SNAP_DIST 0.55f
#define GRIND_END_MARGIN 0.1f
#define GRIND_SNAP_BELOW 0.25f
#define GRIND_SNAP_ABOVE 0.1f
#define GRIND_SNAP_VY 0.5f
#define GRIND_MIN_SPEED 1.0f
#define GRIND_MAX_APPROACH DEG2RAD(40.0f)
#define GRIND_FRICTION 0.6f
#define GRIND_STALL_SPEED 0.5f
#define GRIND_EXIT_SIDE 1.2f
#define GRIND_RELOCK_TIME 0.4f

/* Manuals: on the ground, hold 2 (manual, on the back wheels) or 8 (nose
 * manual) in the rider's stance for MANUAL_HOLD_TIME without flicking; or
 * land holding it, which starts one at once and keeps the combo going.
 * While manualling LEFT/RIGHT balance instead of carving, and OK/DOWN do
 * nothing. Letting go of the key ends it after MANUAL_RELEASE_TIME (time to
 * finish a flick out of it, which pops as usual); pressing another key
 * that isn't a gesture ends it at once. */
#define MANUAL_HOLD_TIME 0.3f
#define MANUAL_RELEASE_TIME 0.2f

/* Balance meter, for grinds and manuals: a position x (-1 left .. +1
 * right; at +-1 you bail) that tips away from the centre like an inverted
 * pendulum, harder the longer you've been on (BAL_TIP + BAL_TIP_GROW * t,
 * per s^2), and is pushed by a wobble that picks a new random strength
 * every BAL_WOBBLE_PERIOD (BAL_WOBBLE * (1 + BAL_WOBBLE_GROW * t)). Holding
 * LEFT or RIGHT pushes it that way at BAL_STEER; its speed is damped at
 * BAL_DAMP per s. It starts BAL_START off centre, drifting at BAL_START_V,
 * to a random side. With no input it fails in 1.4-2.5 s; steering
 * against it, a manual lasts 10-20 s (scores: the table in tricks.c). */
#define BAL_TIP 2.0f
#define BAL_TIP_GROW 0.8f
#define BAL_WOBBLE 0.5f
#define BAL_WOBBLE_GROW 0.3f
#define BAL_WOBBLE_PERIOD 0.4f
#define BAL_STEER 4.0f
#define BAL_DAMP 1.2f
#define BAL_START 0.05f
#define BAL_START_V 0.3f

/* Bails: a BAD landing, a failed balance meter, or hitting a wall
 * head-on: at WALL_BAIL_SPEED or more into it, and with at least
 * WALL_BAIL_HEAD_ON of the speed going into it. The rider tumbles (a point
 * sliding with BAIL_FRICTION m/s^2 on whatever it lies on, rolling over at
 * its speed / BAIL_ROLL_RADIUS rad/s, then settling flat), the board flies
 * off (BAIL_BOARD_UP m/s up, BAIL_BOARD_SIDE sideways, spinning, bouncing
 * BAIL_BOARD_BOUNCE), the combo is lost, and after BAIL_TIME the skater
 * respawns standing still at the last safe spot: where it was rolling
 * normally on flat ground between SAFE_SPOT_EVERY and twice that before. */
#define WALL_BAIL_SPEED 3.5f
#define WALL_BAIL_HEAD_ON 0.75f
#define BAIL_TIME 1.5f
#define BAIL_FRICTION 4.0f
#define BAIL_ROLL_RADIUS 0.45f
#define BAIL_BOARD_UP 3.0f
#define BAIL_BOARD_SIDE 2.2f
#define BAIL_BOARD_BOUNCE 0.4f
/* A rider with bail_drama d > 1 (character.h) bails wilder: the board
 * thrown d times as hard, the rider rolling d times as fast and hopping
 * up BAIL_DRAMA_HOP (d - 1) m/s as they come off. */
#define BAIL_DRAMA_HOP 4.0f
#define SAFE_SPOT_EVERY 0.5f

/* Quirks: each character's odd stats and random event (rider_t in
 * skater.h; the values per character are in tools/gen-characters.py's
 * table). QUIRKS OFF (pause menu, character select; saved) gives everyone
 * the neutral rider. Every roll draws on the skater's seeded rng, and
 * only for a rider whose quirk needs it.
 * Riding time (the CRASHOUT and SLEEP clocks): on the board, not bailing
 * or asleep, and moving at QUIRK_RIDE_SPEED or more (or in the air or
 * grinding). Each event_every s of it rolls event_chance; one that comes
 * up waits until the rider is rolling on the ground (no grind or manual).
 * CRASHOUT: the rider stops dead and throws the board (up
 * CRASHOUT_THROW_UP, forward CRASHOUT_THROW m/s, spinning CRASHOUT_SPIN
 * rad/s), a banner fills the screen, and after CRASHOUT_TIME s the
 * rider respawns on the board.
 * SLEEP: for SLEEP_TIME s no input works and the board rolls on; hitting
 * anything (a wall) or slowing below SLEEP_STOP_SPEED bails. Each press
 * of OK takes SLEEP_MASH s off the time left.
 * FALL: rolling on the ground at QUIRK_RIDE_SPEED or more, never in the
 * first QUIRK_FALL_GRACE s after a respawn (or start), a fall comes at
 * random (a constant chance a tick) so that it takes event_every s from
 * a respawn on average.
 * Transitions (trans_bail): riding up a quarter pipe or bowl wall
 * (transition or vert, moving up faster than QUIRK_CLIMB_VY; once per
 * climb), a re-entry landing, a drop-in. */
#define QUIRK_RIDE_SPEED 1.0f
#define CRASHOUT_TIME 2.5f
#define CRASHOUT_THROW 4.0f
#define CRASHOUT_THROW_UP 6.5f
#define CRASHOUT_SPIN 14.0f
#define SLEEP_TIME 3.0f
#define SLEEP_STOP_SPEED 0.4f
#define SLEEP_MASH 0.35f
#define QUIRK_FALL_GRACE 10.0f
/* AURA (rider_t.prove_tricks): shown for AURA_TIME s once the rider has
 * proved himself (the first push and the tricks after a respawn). */
#define AURA_TIME 3.0f
#define QUIRK_CLIMB_VY 0.5f

/* Rider poses (rig.c): cross-fade times into a new pose. */
#define POSE_BLEND_TIME 0.1f
#define POSE_GRAB_BLEND_TIME 0.08f

/* Trick scoring: a landed air scores the sum of its tricks times their
 * number (one trick x1, two x2, ...), times 1 (CLEAN), LAND_SKETCHY_SCORE
 * or 0 (BAD). The popup stays POPUP_TIME. */
#define LAND_SKETCHY_SCORE 0.5f
#define POPUP_TIME 1.5f

/* Visual only. A pop pitches the board up to POP_PITCH (nose up off the
 * tail, down off the nose) and back over POP_PITCH_TIME. A flip or spin
 * lifts the board by up to FLIP_LIFT and the rider by FLIP_TUCK (clear of
 * the turning board). */
#define POP_PITCH DEG2RAD(22.0f)
#define POP_PITCH_TIME 0.3f
#define FLIP_LIFT 0.1f
#define FLIP_TUCK 0.26f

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
/* In an air off the quarter pipe's vertical (board up near horizontal) the
 * camera swings CAM_VERT_SWING round to the side the rider faces, eased
 * over CAM_VERT_LAG, so the rider is seen in profile; back after landing. */
#define CAM_VERT_SWING DEG2RAD(60.0f)
#define CAM_VERT_LAG 0.25f
/* In a manual or nose manual the camera swings CAM_MANUAL_SWING round to
 * the side the rider faces, eased over CAM_MANUAL_LAG, so the board's
 * raised nose or tail is seen more side on; back once it ends. */
#define CAM_MANUAL_SWING DEG2RAD(50.0f)
#define CAM_MANUAL_LAG 0.3f
/* In an air with a body flip the camera swings CAM_FLIP_SWING round to
 * the side the rider faces (eased over CAM_FLIP_LAG: the flip only takes
 * 0.7 s), so the flip turns across the view instead of toward it; back
 * over CAM_FLIP_BACK_LAG after landing. */
#define CAM_FLIP_SWING DEG2RAD(75.0f)
#define CAM_FLIP_LAG 0.1f
#define CAM_FLIP_BACK_LAG 0.3f
/* Riding a surface any way up (pipes, loops, lofted ramps: park.h
 * park_surface_free), the camera rolls with the board: its up turns
 * toward the board's over CAM_UP_LAG, and it moves (over CAM_ROLL_LAG) to
 * CAM_ROLL_DIST behind along the motion and CAM_ROLL_HEIGHT up the
 * board's up, looking CAM_LOOK_HEIGHT up it. Off it, both ease back over
 * CAM_UNROLL_LAG; within CAM_UNROLL_SNAP of level it's level again. */
#define CAM_UP_LAG 0.05f
#define CAM_ROLL_LAG 0.2f
#define CAM_UNROLL_LAG 0.35f
#define CAM_UNROLL_SNAP DEG2RAD(1.0f)
#define CAM_ROLL_DIST 3.2f
#define CAM_ROLL_HEIGHT 1.1f
/* In a pipe the camera doesn't roll: level, on the pipe's axis
 * CAM_PIPE_DIST behind the rider along it and CAM_PIPE_RAISE above it,
 * looking at the point CAM_PIPE_LOOK of the way from the rider to the
 * axis (the pipe ahead stays steady in view), while the
 * rider is within CAM_PIPE_REACH of the axis (riding, in the air or
 * bailing in it). */
#define CAM_PIPE_DIST 4.0f
#define CAM_PIPE_RAISE 0.3f
#define CAM_PIPE_LOOK 0.55f
#define CAM_PIPE_REACH 4.0f
/* ... and a rider up to this far past the pipe's end (m) */
#define CAM_PIPE_PAST 0.5f

/* Tunnels (underground pipes, tools/gen-level.py under_light): the eye
 * in one sees a short dark fog (the sky only through the mouths); the
 * rider is lit by the openings as the walls are, UNDER_AMB with none
 * near (the generator's), never darker than UNDER_RIDER_MIN. */
#define UNDER_FOG_START 22.0f
#define UNDER_FOG_END 90.0f
#define UNDER_FOG_DAY RGB565(26, 26, 28)
#define UNDER_FOG_NIGHT RGB565(8, 8, 10)
#define UNDER_AMB 0.1f
#define UNDER_RIDER_MIN 0.65f
/* ... and lit nearly flat there: the ambient light x UNDER_RIDER_AMB, the
 * sun's x UNDER_RIDER_SUN (SUN_AMBIENT 0.4: a face gets 0.62 .. 0.77 of
 * the light, whichever way it faces) */
#define UNDER_RIDER_AMB 1.55f
#define UNDER_RIDER_SUN 0.25f
/* The sun, low in the west-south-west (golden hour, 22 degrees up): the
 * direction its light travels (need not be unit) and the ambient share of
 * the light (0..1). A surface's colour is its base colour times, per
 * channel, SUN_AMBIENT * SUN_AMB_* (cool sky light, what a shadow gets)
 * + (1 - SUN_AMBIENT) * SUN_LIGHT_* * max(0, n.L) * (how much of the sun
 * reaches it). SUN_AMB_* and SUN_LIGHT_* / SUN_GAIN have a luminance
 * (0.299 r + 0.587 g + 0.114 b) of 1; SUN_GAIN makes the low sun strong
 * enough to read against the shadows. tools/gen-level.py reads these to
 * bake the level's lighting and shadows into its colours (prelit
 * meshes), texcache.c and tools/gen-characters.py to tint the texture
 * palettes' shade levels (cool when dark, warm when bright), so the level
 * and everything lit at run time (the rider, props) match. */
#define SUN_DIR_X 0.866f
#define SUN_DIR_Y -0.375f
#define SUN_DIR_Z -0.330f
#define SUN_AMBIENT 0.40f
#define SUN_AMB_R 0.875f
#define SUN_AMB_G 1.0f
#define SUN_AMB_B 1.34f
#define SUN_GAIN 2.05f
#define SUN_LIGHT_R 2.93f /* SUN_GAIN x (1.43, 0.93, 0.21) */
#define SUN_LIGHT_G 1.91f
#define SUN_LIGHT_B 0.44f
/* The golden-hour sky (raster.h r_camera_t): peach at the horizon (also
 * the fog's colour, so the distance hazes into it), blue overhead, the
 * sun's disc and its glow (radii in 160x120 pixels). */
#define SKY_HORIZON_RGB 236, 180, 136
#define SKY_TOP_RGB 82, 118, 180
#define SUN_DISC_RGB 255, 246, 216
#define SUN_GLOW_RGB 255, 212, 140
#define RGB565_OF(c) RGB565_OF_(c) /* RGB565_OF(SKY_TOP_RGB) */
#define RGB565_OF_(r, g, b) RGB565(r, g, b)
/* Night (the NIGHT option; a second baked lighting set): light =
 * NIGHT_AMBIENT * NIGHT_AMB_* (cool) + NIGHT_MOON_K * NIGHT_MOON_* *
 * max(0, n.M) (the moon, travelling NIGHT_MOON_DIR_*; no shadows) + each
 * street lamp's: LAMP_K * LAMP_* * w(d) * max(0, n.l) toward the lamp
 * (LAMP_H m up, its light going from there), w(d) = (1 - (d /
 * LAMP_RANGE)^2)^2 within LAMP_RANGE, blocked by what's in the way.
 * NIGHT_AMB_* and LAMP_* have a luminance of 1. tools/gen-level.py bakes
 * it (the night colours, mesh_t.night), texcache.c tints the texture
 * palettes by it (cool when dark, sodium-warm when bright), game.c lights
 * the rider and props by it, and pools of lamp light on the ground are
 * light decals (raster.h). */
#define NIGHT_AMBIENT 0.22f
#define NIGHT_AMB_R 0.70f
#define NIGHT_AMB_G 0.98f
#define NIGHT_AMB_B 1.87f
#define NIGHT_MOON_K 0.16f
#define NIGHT_MOON_R 0.80f
#define NIGHT_MOON_G 0.98f
#define NIGHT_MOON_B 1.30f
#define NIGHT_MOON_DIR_X -0.40f
#define NIGHT_MOON_DIR_Y -0.80f
#define NIGHT_MOON_DIR_Z 0.45f
#define LAMP_R 1.48f
#define LAMP_G 0.88f
#define LAMP_B 0.36f
#define LAMP_K 1.5f
#define LAMP_H 4.15f
#define LAMP_RANGE 11.0f
/* A lamp's head at night: drawn this colour (lit up) */
#define LAMP_HEAD_RGB 255, 226, 160
/* The night sky: dark blue overhead, a little lighter at the horizon (the
 * fog's colour), and puddles' dark water. */
#define NIGHT_SKY_HORIZON_RGB 40, 46, 74
#define NIGHT_SKY_TOP_RGB 8, 12, 30
#define NIGHT_PUDDLE_WATER_RGB 8, 10, 16

/* Toward the sun the fog and the horizon brighten and warm: toward
 * SUN_HAZE_RGB by SUN_HAZE_K x cos^6 of the bearing between the view and
 * the sun (per 8-px screen column, raster.c fog_target). */
#define SUN_HAZE_RGB 255, 232, 172
#define SUN_HAZE_K 1.0f
/* Light shafts (levels: `shaft`; game.c draw_shafts): drawn within
 * SHAFT_DIST m (fading over the last fifth), fading out nearer than
 * SHAFT_NEAR m; light added at most (SHAFT_R, _G, _B) of (31, 63, 31)
 * (each of the two strips half), along the shaft by SHAFT_PROFILE (top
 * to ground, at SHAFT_SEGS + 1 points). */
#define SHAFT_DIST 70.0f
#define SHAFT_NEAR 12.0f
#define SHAFT_R 10
#define SHAFT_G 13
#define SHAFT_B 2
#define SHAFT_SEGS 4
#define SHAFT_PROFILE {0.7f, 1.0f, 0.9f, 0.6f, 0.15f}
/* Lens flare (game.c draw_flares): per disc {where along the line from
 * the sun (0) through the screen's middle (1), radius px, light added
 * r (of 31), g (of 63), b (of 31)}; faded out within FLARE_EDGE px of
 * the screen's edges. */
#define FLARES                                                              \
  {{0.0f, 9.0f, 5, 8, 1},  /* bloom round the sun */                     \
   {0.45f, 4.0f, 9, 14, 2}, {0.8f, 2.5f, 6, 14, 8}, {1.25f, 7.0f, 4, 9, 6}, \
   {1.6f, 3.5f, 9, 13, 2},  {2.1f, 12.0f, 4, 6, 2}}
#define FLARE_EDGE 24.0f
/* Puddles (reflect decals): the water's own colour, seen straight down
 * (the sky mirrored takes over toward a glancing view). */
#define PUDDLE_WATER_RGB 34, 36, 44
#define SUN_DISC_PX 3.5f
#define SUN_GLOW_PX 16.0f
/* The sun's baked shadows on the ground and on big surfaces are overlays
 * (tools/gen-level.py) drawn within SHADOW_DIST m, fading out over the
 * last third. When the adaptive draw distance pulls in, so do they: to
 * nothing at SHADOW_REACH0 of it (surfaces wholly in shadow are baked,
 * and stay). */
#define SHADOW_DIST 36.0f
#define SHADOW_REACH0 0.6f
/* ... and a chunk's overlays are left out once the triangle queue holds
 * this share of R_MAX_TRIS (the rider, props and decals come after). */
#define SHADOW_QUEUE_MAX 0.6f
#define SHADE_RINGS 4 /* drawn ring by ring out to shade_far, nearest first */
/* The rider's shadow (game.c rider_shadow_begin): each part and the
 * board cast along the sun onto the surface ridden, or the nearest one
 * below whose normal's y is over RIDER_SHADOW_MIN_NY (not a wall),
 * fading out to none RIDER_SHADOW_FADE_H m up; flat ground exactly,
 * planes (slopes, banks, hills) onto their plane; on curved transitions
 * and vert a blob (RIDER_BLOB_HALF m across each way, stretched along
 * the sun to RIDER_BLOB_LONG) where the rider's middle, RIDER_BLOB_MID m
 * up, casts onto the tangent plane. The rider
 * is in shade (no shadow, sky light only) as far as points RIDER_SUN_H m
 * above the board can't see the sun past a collider (marched
 * RIDER_SUN_STEP m at a time, up to RIDER_SUN_DIST m). */
#define RIDER_SHADOW_FADE_H 4.0f
#define RIDER_SHADOW_QUEUE_MAX 0.6f /* of R_MAX_TRIS: none past it */
#define RIDER_SHADOW_MIN_NY 0.2f
#define RIDER_BLOB_HALF 0.4f
#define RIDER_BLOB_LONG 1.0f
#define RIDER_BLOB_MID 0.8f
#define RIDER_BLOB_K 0.8f /* its strength (of the blob decal's) */
#define RIDER_SUN_H {0.2f, 0.9f, 1.6f}
#define RIDER_SUN_STEP 1.0f
#define RIDER_SUN_DIST 48.0f
#define CAM_FOVY_DEG 60.0f
#define CAM_NEAR 0.3f
/* Textured surfaces (level meshes, game/textures.c) are drawn textured
 * nearer than TEX_FAR m (view depth, scaled with the adaptive draw
 * distance, and never past the fog's start), in their flat average colour
 * beyond. */
#define TEX_FAR 16.0f
/* Mip levels (raster.h r_camera_t.tex_lod_bias, tex_dither): each
 * textured row takes the level of its texel density plus TEX_LOD_BIAS
 * (levels; > 0 blurrier, steadier); TEX_LOD_DITHER 1 mixes neighbouring
 * levels by rows where they meet. */
#define TEX_LOD_BIAS 0.25f
#define TEX_LOD_DITHER 0

/* Decals (posters, stickers, stains) are drawn within DECAL_DIST m of the
 * eye (and inside the fog), and a decal of bounding radius r only within
 * r * DECAL_DIST_PER_M m: beyond that it'd be a pixel or two. */
#define DECAL_DIST 24.0f
/* Shadow decals (small casters' shadows on the ground, lvl_shadow_t) are
 * drawn within this many m of the eye (and the fog). */
#define SHADOW_DECAL_DIST 40.0f
#define DECAL_DIST_PER_M 24.0f
/* Contact darkening runs (lvl_contact_t) are cut into pieces at most
 * CONTACT_PIECE_NEAR m long near the eye, longer further off (dist *
 * CONTACT_PIECE_PER_M, at most CONTACT_PIECE_FAR): a decal's affine
 * gradient skews over long pieces seen close; shown within
 * CONTACT_DIST m. */
#define CONTACT_DIST 20.0f
#define CONTACT_PIECE_NEAR 2.0f
#define CONTACT_PIECE_FAR 6.0f
#define CONTACT_PIECE_PER_M 0.3f

/* ------------------------------------------------------ LOD and skyline */
/* Level geometry comes in LOD groups (level.h lvl_group_t: a chunk's
 * objects of one size), each drawn at the level its objects' projected
 * radius (px, at the adaptive draw distance) picks: full down to
 * LOD_PX_1, simplified down to LOD_PX_2, a box or silhouette down to
 * LOD_PX_CULL, then nothing. Nearer than LOD_NEAR_FULL m (where textures
 * and Gouraud show) a group stays full.
 * Each group remembers its level (game.c lod_step): it leaves it only
 * once the size is LOD_HYST past the threshold (so a size hovering at
 * one doesn't flicker), and a change cross-fades (an ordered dither:
 * raster.h r_set_dither) over LOD_FADE_FRAMES rendered frames, then
 * stands: no group is left half-dithered. A group that wasn't on
 * screen last frame starts at its level, as do all after a cut (the
 * eye jumping LOD_CUT m: a lift, a respawn). (LOD_FADE: the half-width of
 * the old size-driven fade band, now only the near limit's margin.) */
#define LOD_PX_1 40.0f
#define LOD_PX_2 12.0f
#define LOD_PX_CULL 1.5f
#define LOD_FADE 0.08f
#define LOD_NEAR_FULL 20.0f
#define LOD_HYST 0.10f
#define LOD_FADE_FRAMES 6
#define LOD_CUT 10.0f /* m: the eye jumping this far in a frame is a cut */
/* A fade draws both levels: while the last frame queued more than this
 * share of R_MAX_TRIS, a change is made at once (shed like the shadows,
 * SHADOW_QUEUE_MAX; the bench counts it as a pop). */
#define LOD_FADE_QUEUE_MAX 0.70f
/* The skyline (game/skyline.c) behind everything, in levels that have
 * one: the fog then stops SKY_FOG_GAP short of the sky and the last of
 * the draw distance dithers out onto the skyline (raster.h fog_gap),
 * whose near layer is as hazy as that; its far layer (hills beyond the
 * bounds) SKY_FAR_GAP short (less hazy than it should be, or it'd be
 * gone). Panoramas blend by 1 / (d^2 + SKY_W0^2)^2
 * of the eye's distance d from each (height counted SKY_W_DY times),
 * less SKY_W_MIN of the total. */
#define SKY_FOG_GAP 0.22f
#define SKY_FAR_GAP 0.3f
#define SKY_W0 30.0f
#define SKY_W_MIN 0.05f
#define SKY_W_DY 2.0f

/* ------------------------------------------------ Adaptive draw distance */
/* When a frame (updates + render + push, measured) runs over ADAPT_SLOW_US,
 * the next frames draw less far: fog start, fog end (the far plane) and
 * the LOD sizes are scaled down by ADAPT_DOWN of themselves per frame, to at most
 * ADAPT_MIN of the zone's; under ADAPT_FAST_US they come back by ADAPT_UP
 * per frame. Render only: game state never depends on it, and headless
 * runs (replays, goldens, tests) read a zero clock, so it stays at 1.
 * The threshold is under the 30 ms target (it was 30 / 27 until
 * 2026-12-02, 28 / 25 until the doubled draw distances, 2026-12-04): it
 * can only act after a slow frame, so it has to start on the frames
 * leading up to the worst. ADAPT_MIN 0.35 (0.5 before 2026-12-04) is
 * still about the old full distances; the skyline shows what's beyond. */
#define ADAPT_SLOW_US 27000u
#define ADAPT_FAST_US 24000u
#define ADAPT_DOWN 0.05f /* 0.08 (of 1, not a share) until LOD fades:
                             a jump that size pops what's fading */
#define ADAPT_UP 0.01f
#define ADAPT_MIN 0.35f

/* ---------------------------------------------------- Camcorder filter */
/* An optional look (pause menu: CAMCORDER, saved), applied per band after
 * rasterising and before the HUD and the push (camcorder.c). All of it is
 * per rendered frame and deterministic (noise from the tick count). */
/* Film grain: each pixel's channels are offset by up to +-VHS_GRAIN steps
 * of 31 (green: of 63, twice that), new noise every frame. 0 = none;
 * at most VHS_GRAIN_MAX (sizes the tables). */
#define VHS_GRAIN 2
#define VHS_GRAIN_MAX 4
/* Vignette: darkens towards the corners, by VHS_VIGNETTE (0..1) at the
 * very corner; none inside VHS_VIGNETTE_START of the centre-to-corner
 * distance (squared, 0..1), eased in between. In VHS_LEVELS steps. */
#define VHS_VIGNETTE 0.5f
#define VHS_VIGNETTE_START 0.15f
#define VHS_LEVELS 16
/* Colour grade, per channel (0..1): contrast about mid-grey, then
 * lift + gain * value, clamped. Golden hour on a cheap tape camera:
 * amber-lifted shadows, warm highlights, weak blue. */
#define VHS_CONTRAST 1.18f
#define VHS_LIFT_R 0.04f
#define VHS_LIFT_G 0.03f
#define VHS_LIFT_B 0.02f
#define VHS_GAIN_R 1.04f
#define VHS_GAIN_G 0.97f
#define VHS_GAIN_B 0.86f
/* Scanlines in the 2x scale-up: every second panel row is dimmed by
 * VHS_SCANLINE quarters (0 = off, 1 = 25%, 2 = 50%, 3 = 75%). */
#define VHS_SCANLINE 1
/* Horizontal softening, as tape smears along a line: each pixel blended
 * with its left and right neighbours, VHS_SOFTEN 1: 1/8 of each, 2: 1/4
 * of each (0 = off); softens jagged edges and texel steps. Overlays (HUD,
 * text) stay crisp. */
#define VHS_SOFTEN 1
/* Chromatic aberration, as a cheap lens smears colour towards the edges:
 * red is taken from VHS_CHROMA pixels nearer the centre at the screen's
 * left and right edges (so the red image spreads outward) and blue from
 * as far nearer the edge, scaling linearly with the distance from the
 * centre column (none in the middle), rounded to whole pixels of the
 * 160-wide image; where it rounds to zero nothing extra is done.
 * Horizontal only, so it stays within a band. 0 = off; at most
 * VHS_CHROMA_MAX (sizes the row's padding). */
#define VHS_CHROMA 1.5f
#define VHS_CHROMA_MAX 4
/* Tracking wobble: in each VHS_WOBBLE_EVERY-second window there is a
 * VHS_WOBBLE_CHANCE (0..1) of one glitch lasting VHS_WOBBLE_TIME s: a
 * band of VHS_WOBBLE_ROWS rows rolls up the screen, its rows shifted
 * sideways by up to VHS_WOBBLE_PX pixels (whole rows only, no vertical
 * warp: that would break the banded renderer), a line of snow at its
 * middle. */
#define VHS_WOBBLE_EVERY 5.0f
#define VHS_WOBBLE_CHANCE 0.6f
#define VHS_WOBBLE_TIME 0.7f
#define VHS_WOBBLE_ROWS 26
#define VHS_WOBBLE_PX 5

/* ---- ALI STRIKE (strike.c): a skydiver without a parachute. ----
 * After each STRIKE_EVERY_MIN + (STRIKE_EVERY_MAX - STRIKE_EVERY_MIN) x
 * the smaller of two uniform randoms s of free skating (2 to 5 min,
 * 3 on average), one falls next to the rider as soon as one may: the
 * rider rolling on the ground, no challenge, lift, bail or quirk event.
 * The landing spot: STRIKE_DIST_MIN .. STRIKE_DIST_MAX m from where the
 * rider will be at impact (rolling on as now), within STRIKE_SPREAD rad
 * of the camera's heading, at least STRIKE_PATH_CLEAR m from the rider's
 * way through the fall and as long again after, flat (every surface over
 * STRIKE_FLAT_R round it the same flat one, and nothing above it), seen
 * by the camera now and at impact (inside STRIKE_VIEW_K of the screen,
 * nothing in between). STRIKE_TRIES spots a go, a go every STRIKE_RETRY
 * s until one fits. */
#define STRIKE_EVERY_MIN 120.0f
#define STRIKE_EVERY_MAX 300.0f
#define STRIKE_DIST_MIN 3.0f
#define STRIKE_DIST_MAX 6.0f
#define STRIKE_SPREAD 0.6f
#define STRIKE_PATH_CLEAR 2.0f
#define STRIKE_FLAT_R 1.1f
#define STRIKE_VIEW_K 0.8f
#define STRIKE_TRIES 12
#define STRIKE_RETRY 0.25f
/* The fall: a shadow on the spot for STRIKE_FALL_TIME s before impact,
 * growing, the skydiver coming down at STRIKE_FALL_SPEED m/s (in view
 * for the last few tenths). Then face down for STRIKE_DOWN_TIME s, up in
 * STRIKE_RISE_TIME s, walking off at STRIKE_WALK_SPEED m/s until out
 * of view (or STRIKE_WALK_MAX s, or 30 m from the camera). */
#define STRIKE_FALL_TIME 1.5f
#define STRIKE_FALL_SPEED 18.0f
#define STRIKE_DOWN_TIME 2.0f
#define STRIKE_RISE_TIME 0.4f
#define STRIKE_WALK_SPEED 1.6f
#define STRIKE_WALK_MAX 30.0f
/* Impact: the camera shakes up to STRIKE_SHAKE m for STRIKE_SHAKE_TIME
 * s; "ALI STRIKE" for STRIKE_HUD_TIME s, the camcorder glitching for
 * the first STRIKE_GLITCH_TIME s; the outline stays STRIKE_OUTLINE_TIME
 * s, fading over the last STRIKE_OUTLINE_FADE. */
#define STRIKE_SHAKE 0.14f
#define STRIKE_SHAKE_TIME 0.6f
#define STRIKE_HUD_TIME 2.0f
#define STRIKE_GLITCH_TIME 0.7f
#define STRIKE_OUTLINE_TIME 60.0f
#define STRIKE_OUTLINE_FADE 10.0f
/* ALI GAP: an air that popped (an ollie or any flick) passing over the
 * outline (within STRIKE_GAP_R m of its middle) and landing: +STRIKE_GAP_POINTS. */
#define STRIKE_GAP_R 0.9f
#define STRIKE_GAP_POINTS 500u
#define STRIKE_GAP_POPUP_TIME 1.5f

#endif
