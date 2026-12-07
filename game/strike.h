/* ALI STRIKE: an easter egg. Every few minutes of free skating (tuning.h
 * "ALI STRIKE") a skydiver with no parachute falls out of the sky next to
 * the rider: a shadow grows on a flat spot in view for STRIKE_FALL_TIME,
 * the skydiver drops in spread-eagle, face-plants (dust, the camera
 * shakes, "ALI STRIKE" flashes), lies there, pops up and walks off out of
 * view. A cartoon outline of the body stays on the ground for a minute;
 * ollieing over it is an ALI GAP.
 *
 * The skydiver is k_skydiver (characters.h, not a rider you can pick) on
 * the riders' skeleton (rig.c), posed from the strike's own timeline.
 * Its random state comes from the game's seed only (and is apart from
 * the skater's, so turning it on or off changes no ride). */
#ifndef GAME_STRIKE_H
#define GAME_STRIKE_H

#include <stdbool.h>
#include <stdint.h>

#include "render/math3d.h"
#include "rig.h"
#include "skater.h"

typedef enum {
  STRIKE_NONE,  /* no skydiver */
  STRIKE_FALL,  /* the shadow growing, the skydiver coming down */
  STRIKE_DOWN,  /* face down in the star */
  STRIKE_RISE,  /* getting up */
  STRIKE_WALK,  /* walking off */
} strike_phase_t;

typedef struct {
  uint32_t rng;
  float wait;       /* s of free skating until the next one is due */
  bool due;         /* due (or called): falls as soon as it may */
  float retry;      /* s until the next look for a spot */
  int phase;        /* strike_phase_t */
  float t;          /* s into the phase */
  vec3_t spot;      /* landing point: the body's middle, on the ground */
  float yaw;        /* lying, the head points this way (0 = -z, + left) */
  vec3_t walk_pos;  /* walking: the feet */
  float walk_yaw;   /* ... the way it walks */
  float outline_t;  /* s the outline has been there; < 0: none */
  vec3_t outline_at;
  float outline_yaw;
  float hud_t;      /* s left of "ALI STRIKE" on the HUD */
  float shake_t;    /* s left of the camera shake */
  bool over;        /* this air has passed over the outline */
  uint32_t landings_seen;
  float gap_popup_t; /* s left of "ALI GAP" */
  uint32_t strikes;  /* impacts so far (tests) */
  uint32_t gaps;     /* ALI GAPs so far (tests) */
} strike_t;

/* What the rider is doing, from game.c, each tick of free skating. */
typedef struct {
  const skater_t *sk;
  vec3_t eye, look; /* the chase camera */
  bool timer;       /* the clock runs (off in replays and tests) */
  bool may;         /* nothing excludes a strike now (no challenge, lift,
                       bail, quirk event; rolling on the ground) */
  bool gaps;        /* ALI GAPs count (no challenge running) */
} strike_in_t;

/* strike_step's events. */
#define STRIKE_EV_IMPACT 1u /* it just landed */
#define STRIKE_EV_GAP 2u    /* an ALI GAP: STRIKE_GAP_POINTS to the score */

/* New game: the random state from the seed, the first wait drawn. */
void strike_init(uint32_t seed);
/* A new session: no skydiver, no outline (the clock keeps its place). */
void strike_clear(void);
/* The rider moved away (a spawn): the skydiver goes; the outline stays. */
void strike_cancel(void);
/* Due now (debug key, replays' `strike`): falls as soon as it may, the
 * clock on or off. */
void strike_call(void);
/* One tick of free skating; STRIKE_EV_* bits. */
unsigned strike_step(const strike_in_t *in);
/* Queues the shadow, the skydiver, the dust and the outline (after the
 * level: the decals lie on it). pose: scratch for the skeleton. */
void strike_draw(rig_out_t *pose);
/* The camera's shake offset now (add to the eye and the look point). */
vec3_t strike_shake(uint32_t ticks);
/* The camcorder's glitch strength now (camfx_glitch), 0..1. */
float strike_glitch(void);
const strike_t *strike_state(void);
/* Next due wait (s) from the random state, for tests of the rate. */
float strike_draw_wait(void);
/* Whether c (on the ground near the rider) would do as a landing spot
 * now, and its height (the game picks with it, having first checked
 * the rider's way ahead is flat and clear). */
bool strike_spot_ok(vec3_t c, const strike_in_t *in, float *y);
/* Where the skydiver's head is now, for tests (false: none). */
bool strike_figure_at(vec3_t *p);

#endif
