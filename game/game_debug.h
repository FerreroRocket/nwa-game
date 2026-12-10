/* Read-only access to game state, for tests and the benchmark only
 * (backends don't use it). */
#ifndef GAME_DEBUG_H
#define GAME_DEBUG_H

#include "challenge.h"
#include "render/raster.h"
#include "rig.h"
#include "save.h"
#include "skater.h"
#include "tricks.h"

const skater_t *game_skater(void);
const tricks_t *game_tricks(void);
const rig_t *game_rig(void);
const chal_t *game_chal(void);
const save_t *game_save(void);
/* 0 title, 1 play, 2 menu, 3 card, 4 fly-through, 5 character select. */
int game_state(void);
bool game_on_lift(void);
/* The challenge marker the skater is in (free skate), -1. */
int game_marker(void);
/* Starts the fly-through of a level (the benchmark); done once its path
 * has been flown. */
/* The sun, its light and the sky (tuning.h) on a camera. */
void game_sun_camera(r_camera_t *cam);
void game_debug_fly(const char *level);
bool game_debug_fly_done(void);
/* Ends the frame without drawing it (the bench's --area: the fly path
 * moves on as if it had been). */
void game_debug_skip_frame(void);
/* The fly-through report card's page (0-based). */
int game_debug_fly_page(void);
/* The chase camera's eye and look-at point now. */
void game_debug_cam_view(float eye[3], float look[3]);
/* The fly-through camera's eye and look-at point now. */
void game_debug_fly_view(float eye[3], float look[3]);
/* Draws only the level chunks whose bit is set (bit c of bits[c / 8]);
 * NULL: all of them (the default). For finding hidden chunks. */
void game_debug_chunk_filter(const uint8_t *bits);
/* The frame time the adaptive draw distance (tuning.h ADAPT_*) reads at
 * the next render, in us, instead of the clock (-1: the clock again); and
 * the draw distance now (1 = the zone's). */
void game_debug_frame_time(int64_t us);
float game_debug_reach(void);
/* The far plane (fog end, m) of the last frame drawn. */
float game_debug_fog_end(void);
/* Scales every LOD group's size on screen (bench experiments; 1 = as
 * tuned, < 1 coarser sooner). */
void game_debug_lod_scale(float k);
/* Each frame, per LOD group (level.h lvl_group_t, up to n): where it
 * drew, level * R_DITHER_ALL + its fade (game.c lod_pick; 3 *
 * R_DITHER_ALL: culled by its size), or 0xFF if it wasn't looked at
 * (frustum, chunk visibility). NULL: off. */
void game_debug_lod_trace(uint8_t *per_group, int n);
/* Every LOD group straight to its level each frame (no fades from the
 * last frame's state): one view rendered alone, as tests compare. */
void game_debug_lod_snap(bool on);
/* Textured surfaces (tuning.h TEX_FAR) on (the default) or off: every
 * surface flat, as before milestone 10. */
void game_debug_textures(bool on);
/* Scales TEX_FAR (bench experiments; 1 = as tuned). */
void game_debug_tex_far(float k);
/* Mip level bias and dither (tuning.h TEX_LOD_BIAS, TEX_LOD_DITHER);
 * bias < -50: no mip levels (always the full texture). */
void game_debug_tex_lod(float bias, int dither);
/* Chunk visibility (level.h pvs) on (the default) or off. */
void game_debug_pvs(bool on);
/* false: shadow overlays and the rider's shadow aren't shed when the
 * triangle queue fills (SHADOW_QUEUE_MAX, RIDER_SHADOW_QUEUE_MAX), so the
 * image doesn't depend on what else is queued. */
void game_debug_shadow_cap(bool on);
/* During a fly-through: the camera's eye and look-at point, until the next
 * tick moves them. */
void game_debug_view(const float eye[3], const float look[3]);
/* Puts the skater standing at (x, y, z) facing yaw. */
void game_debug_place(float x, float y, float z, float yaw);
/* The chosen character (characters.h), and choosing one at once (not
 * saved; out of range: the first). */
int game_character(void);
void game_debug_character(int i);
/* Character quirks on (the option; game_set_quirks). */
bool game_quirks(void);
/* Starts city challenge i at once (no menus). */
void game_debug_challenge(int i);

#endif
