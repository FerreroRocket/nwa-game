/* The game: title screen, free skate, pause menu, challenges, and the
 * fly-through benchmark, around a skater in a level with a chase camera
 * and flick tricks.
 *
 * Riding:
 *   OK     push (hold to keep pushing)
 *   LEFT/RIGHT  carve (in the air: spin; 180, 360, 540 score)
 *   DOWN   brake / powerslide: the board swings square across the motion
 *          (to the side last steered, or the side LEFT/RIGHT picks) and
 *          skids to a stop in a straight line; never past square
 *   1-9    trick stick (flick.h, tricks.c): 2->8 ollie, 8->2 nollie,
 *          2->7 kickflip, 2->9 heelflip, 2->1 pop shove-it,
 *          2->3 frontside shove-it, 8->1 nollie kickflip,
 *          8->3 nollie heelflip; mirrored when riding fakie
 *   0      grab: in the air, hold 0 and press a direction (8 nose,
 *          2 tail, 6 indy, 4 melon, 9 mute, 1 stalefish); lasts while 0
 *          is held
 *          grinds: come down on a rail or ledge edge (park.h) moving
 *          along it; the board's angle picks a grind (along it) or a
 *          slide (across it, spun in the air), and the key held as it
 *          locks on the variant: along, 2 = 5-0, 8 = nosegrind, else
 *          50-50; across, 2 = lipslide, else boardslide. LEFT/RIGHT keep
 *          the balance meter centred; pop gestures pop off
 *          manuals: hold 2 (manual) or 8 (nose manual) on the ground for
 *          0.3 s, or land holding it; LEFT/RIGHT balance; let go to end
 *          it, or flick out of it (2->8 ollie, 2->7 kickflip, ...)
 *   2      on a curved wall (quarter pipe, half pipe, bowl) pumps
 *          instead (always the 2 key, either way round): press as the
 *          rider starts down the wall, let go at the bottom of the curve;
 *          the better timed, the more speed (PUMP! / PERFECT PUMP).
 *          Pressed just before landing back into a wall from an air and
 *          held through it: an air pump (tuning.h, "Pumping")
 *   EXE    quick reset: respawn at the last safe spot
 *   BACK   pause menu: resume, restart, challenges, travel, quit to title
 *   UP     off a vertical lip (held as it leaves, or just after; not
 *          grabbing): air out onto the deck instead of coming back in.
 *          Grabbing in the air: UP frontflip, DOWN backflip (let go of
 *          the grab before landing). Landing back
 *          into a transition after an air pumps on its own, more for a
 *          trick landed clean (tuning.h, "Auto-pump"). Popping near the
 *          top of a vert wall ollies up along it for a higher air
 *   SHIFT  toggle the debug readout (ms per frame: render and display push;
 *          speed and grounded/airborne; triangles; band height; RAM)
 *   ALPHA  cycle the band height (8, 15 or 20 rows; the image is the same)
 * The pause menu's QUIRKS item turns the characters' quirks on or off
 * (rider_t, skater.h: odd stats, random crashouts, naps and falls; also
 * UP/DOWN on the character screen; on by default, saved).
 * ALI STRIKE (strike.h): every few minutes of free skate a skydiver
 * without a parachute lands face first next to the rider and leaves an
 * outline; an ollie over it is an ALI GAP (+500). Always on in play
 * (no option); replays and tests turn its clock off.
 * The pause menu's PUMP FADE item: ON (default, saved), pumping (2)
 * gains less the higher above the coping it would carry the rider; OFF,
 * only drag and the landings' losses hold it back.
 * The pause menu's CAMCORDER item turns the camcorder look on or off
 * (camcorder.c: grain, vignette, grade, tracking wobble, scanlines; REC
 * and a timecode on the HUD); on by default, the choice kept in the save.
 * Menus: UP/DOWN choose, OK selects, BACK goes back. Riding through a
 * challenge marker (the floating diamonds) shows its name in a small
 * banner; stopping in it opens its intro card, and so does the pause
 * menu's START CHALLENGE while in it.
 *
 * game_update() is one physics tick (TICK_HZ); the backend calls it
 * TICKS_PER_FRAME times per rendered frame. Physics: skater.c on park.c's
 * colliders (the level: level.h); camera: camera.c; tuning: tuning.h;
 * challenges: challenge.c; save: save.c. */
#include "game.h"

#include <stddef.h>

#include <string.h>

#include "camcorder.h"
#include "camera.h"
#include "challenge.h"
#include "characters.h"
#include "decals.h"
#include "texcache.h"
#include "game_debug.h"
#include "level.h"
#include "meshes.h"
#include "park.h"
#include "perf.h"
#include "present.h"
#include "render/raster.h"
#include "render/text.h"
#include "rig.h"
#include "save.h"
#include "skyline.h"
#include "skater.h"
#include "strike.h"
#include "tricks.h"
#include "tuning.h"

#define SKY RGB565_OF(SKY_HORIZON_RGB)

/* Rows rasterised and pushed at a time. ALPHA cycles the listed heights
 * that fit the band buffers (R_BAND_H_MAX, FB_W * 4 B per row). 15 was
 * chosen on a real N0120 (2026-11-30): as fast as 20, 3.2 KB less RAM;
 * 8 was slower and less steady. Build with BAND_H=20 to compare again. */
#ifndef BAND_H_DEFAULT
#define BAND_H_DEFAULT 15
#endif
static const int k_band_heights[] = {8, 15, 20};
#define N_BAND_HEIGHTS ((int)(sizeof k_band_heights / sizeof k_band_heights[0]))

/* Challenge markers: within MARKER_R (m, horizontally) of one, a banner
 * names it; stopping there (below MARKER_STOP_SPEED, on the ground) opens
 * its intro card. Cancelled, it opens again only after leaving the marker
 * or moving faster than MARKER_REARM_SPEED. */
#define MARKER_R 1.6f
#define MARKER_STOP_SPEED 0.5f
#define MARKER_REARM_SPEED 1.0f
/* Lifts: stopping (below LIFT_MAX_SPEED) on a lift's pad rides it up at
 * LIFT_SPEED m/s to its spawn. */
#define LIFT_MAX_SPEED 1.5f
#define LIFT_SPEED 5.0f
/* A teleport: TELEPORT_WARP s standing on its pad (the camcorder's glitch
 * rising), then at its spawn, the glitch dying away over TELEPORT_AFTER s. */
#define TELEPORT_WARP 0.7f
#define TELEPORT_AFTER 0.5f
/* Level chunks to draw (game_debug_chunk_filter); NULL: all. */
static const uint8_t *s_chunk_filter;
static bool s_no_pvs; /* game_debug_pvs(false) */
static bool s_no_shadow_cap; /* game_debug_shadow_cap(false) */

/* Fly-through benchmark: speed along the level's fly path (m/s); pages of
 * its report card. */
#define FLY_SPEED 9.0f
#define FLY_PAGES 3
/* Title screen: the camera circles the first spawn. */
#define TITLE_ORBIT_R 15.0f
#define TITLE_ORBIT_H 7.0f
#define TITLE_ORBIT_RATE 0.08f /* rad/s */

typedef enum { ST_TITLE, ST_PLAY, ST_MENU, ST_CARD, ST_FLY, ST_CHARS } state_t;
typedef enum { MENU_TITLE, MENU_PAUSE, MENU_CHALLENGES, MENU_TRAVEL } menu_t;
typedef enum { CARD_INTRO, CARD_FAILED, CARD_FLY } card_t;
/* Asleep (QUIRK_EV_SLEEP): the cross-fade into the slump is slow. */
#define SLUMP_BLEND_TIME 0.5f
/* Character select: the rider turns on the spot (rad/s) at the city's
 * PREVIEW_SPAWN, seen from PREVIEW_DIST m away (PREVIEW_ANGLE rad round
 * from the way the spawn faces: the park behind the rider), PREVIEW_EYE_H
 * up, looking at PREVIEW_LOOK_H. */
#define PREVIEW_SPAWN "park"
#define PREVIEW_SPIN 0.9f
#define PREVIEW_DIST 3.3f
#define PREVIEW_ANGLE 4.4f
#define PREVIEW_EYE_H 1.35f
#define PREVIEW_LOOK_H 1.1f
/* How long the "challenge complete" banner shows (s). */
#define BANNER_TIME 3.5f

static struct {
  state_t state;
  menu_t menu;
  int cursor;
  menu_t list_parent; /* where BACK goes from the challenge list */
  card_t card;
  int card_ch;        /* the challenge a card is about */
  state_t card_back;  /* where BACK (cancel) goes from an intro card */
  int marker_in;      /* marker the skater is in (free skate), -1 */
  int marker_block;   /* marker whose card was shown, until rearmed; -1 */
  int lift;           /* lift being ridden, -1 */
  float lift_y;       /* its car's height (a teleport: its warp's time) */
  float tele_after;   /* s since a teleport put the rider down, or < 0 */
  float banner_t;     /* s left showing "challenge complete" */
  int banner_ch;
  uint32_t banner_result;
  uint32_t ticks;     /* game_update calls (title animation) */

  const level_t *lv;
  int spawn;          /* where this session (re)starts */
  bool debug;
  buttons_t prev;
  skater_t sk;
  chase_cam_t cam;
  tricks_t tricks;
  rig_t rig;
  chal_t chal;
  save_t save;
  bool save_locked;   /* the stored save is from a newer version */
  bool camcorder;     /* the camcorder filter is on (saved option) */
  bool night;         /* night: the second lighting set (saved option) */
  bool quirks;        /* character quirks are on (saved option) */
  bool pump_fade;     /* pumping's gain fades (saved option, PUMP FADE) */
  bool ali_strike;    /* ALI STRIKE's clock runs (always, but in replays
                         and tests: game_set_ali_strike) */
  int ch;             /* the chosen character (saved option) */
  int ch_was;         /* ... when the character screen opened (BACK) */
  bool quirks_was;    /* ... and quirks */
  uint32_t ch_t0;     /* ticks when the character screen opened */
  uint32_t rec_ticks; /* ticks of play: the camcorder's timecode */
  uint32_t respawns_seen;
  uint32_t airs_seen;
  uint32_t seed;

  /* Fly-through. */
  float fly_s;          /* m along the path */
  vec3_t fly_eye, fly_look;
  bool fly_done;
  int fly_page;         /* the report card's page */
  int frame_ticks;      /* ticks run since the last render */

  int band_h;
  float reach;         /* adaptive draw distance: x the zone's (tuning.h) */
  float fly_min_reach; /* the fly-through's lowest */
  int64_t frame_us_override; /* game_debug_frame_time; -1: the clock */
  bool frame_open;     /* a tick ran since the last render */
  uint32_t perf_start; /* start of this frame's first game_update */
} s;

/* The chosen character's stats on the skater (after skater_reset):
 * neutral with quirks off. */
static void set_rider(void) {
  skater_set_rider(&s.sk,
                   s.quirks ? &k_characters[s.ch].rider : &k_rider_neutral);
}

/* Free skate from spawn i of level lv: the skater stands there, the camera
 * and rider start afresh, the session score is zero. */
static void start_session(const level_t *lv, int spawn) {
  s.lv = lv;
  s.spawn = spawn;
  park_set_level(lv);
  const lvl_spawn_t *sp = &lv->spawns[spawn];
  skater_reset(&s.sk, sp->x, sp->z, sp->yaw);
  set_rider();
  if (sp->y != 0.0f) {
    s.sk.pos.y = sp->y;
    for (int i = 0; i < 2; i++) s.sk.safe_pos[i].y = sp->y;
    s.sk.surface = SURF_NONE;
  }
  s.respawns_seen = s.sk.respawns;
  cam_reset(&s.cam, &s.sk);
  tricks_reset(&s.tricks, &s.sk);
  rig_reset(&s.rig);
  chal_reset(&s.chal, lv, &s.sk, &s.tricks);
  strike_clear();
  s.airs_seen = s.tricks.airs_landed;
  s.marker_block = -1;
  s.marker_in = -1;
  s.banner_t = 0.0f;
  s.lift = -1;
  s.tele_after = -1.0f;
  s.state = ST_PLAY;
}

/* Moves the skater to spawn i, keeping the session (score, challenge)
 * and a rider's proof (rider_t.prove_tricks: only a bail loses it). */
static void move_to_spawn(int spawn) {
  const lvl_spawn_t *sp = &s.lv->spawns[spawn];
  uint32_t total = s.tricks.total;
  const rider_t rider = s.sk.rider;
  const bool push_proven = s.sk.push_proven;
  const int tricks_proven = s.sk.tricks_proven;
  skater_reset(&s.sk, sp->x, sp->z, sp->yaw);
  set_rider();
  s.sk.rider = rider;
  s.sk.push_proven = push_proven;
  s.sk.tricks_proven = tricks_proven;
  if (sp->y != 0.0f) {
    s.sk.pos.y = sp->y;
    for (int i = 0; i < 2; i++) s.sk.safe_pos[i].y = sp->y;
    s.sk.surface = SURF_NONE;
  }
  s.respawns_seen = s.sk.respawns;
  cam_reset(&s.cam, &s.sk);
  tricks_reset(&s.tricks, &s.sk);
  s.tricks.total = total;
  rig_reset(&s.rig);
  strike_cancel(); /* the skydiver was by the old place */
  s.airs_seen = s.tricks.airs_landed;
  s.marker_block = -1;
  s.marker_in = -1;
  s.lift = -1;
}

void game_init(uint32_t seed) {
  s.debug = false;
  /* Keys already down at startup count as held, not pressed: the OK or
   * EXE that opened the app from the calculator's home screen is still
   * down on the first tick, and would select SKATE on the title. They
   * act again once released. */
  s.prev = ~(buttons_t)0;
  s.ticks = 0;
  s.seed = seed;
  /* The skater's random state (balance wobble, bail scatter) comes only
   * from the seed. */
  s.sk.rng = 0x2545F491u ^ (seed * 2654435761u);
  /* A missing or corrupt save just starts fresh; one from a newer version
   * of the game starts fresh too, and is left alone. */
  s.save_locked = save_load(&s.save) == SAVE_NEWER;
  s.camcorder = (s.save.options & SAVE_OPT_CAMCORDER) != 0;
  s.night = (s.save.options & SAVE_OPT_NIGHT) != 0;
  s.quirks = !(s.save.options & SAVE_OPT_NO_QUIRKS);
  s.pump_fade = !(s.save.options & SAVE_OPT_NO_PUMP_FADE);
  s.ali_strike = true;
  strike_init(seed);
  s.ch = (int)((s.save.options & SAVE_OPT_CHAR_MASK) >> SAVE_OPT_CHAR_SHIFT);
  if (s.ch >= CHARACTER_COUNT) s.ch = 0;
  s.rec_ticks = 0;
  camfx_init();
  texcache_init();
  if (s.night) texcache_set_night(true);
  /* The title screen shows the city behind it. */
  start_session(&k_level_city, 0);
  s.state = ST_TITLE;
  s.menu = MENU_TITLE;
  s.cursor = 0;
  s.band_h = BAND_H_DEFAULT > R_BAND_H_MAX ? R_BAND_H_MAX : BAND_H_DEFAULT;
  perf_reset();
  s.reach = 1.0f;
  s.frame_us_override = -1;
  s.frame_open = false;
  s.frame_ticks = 0;
  s.perf_start = platform_perf_micros();
}

void game_set_camcorder(bool on) { s.camcorder = on; }

void game_set_night(bool on) {
  s.night = on;
  texcache_set_night(on);
}

void game_set_ali_strike(bool on) { s.ali_strike = on; }
void game_ali_strike_now(void) { strike_call(); }

void game_set_quirks(bool on) {
  s.quirks = on;
  set_rider();
}
bool game_quirks(void) { return s.quirks; }

void game_debug_character(int i) {
  s.ch = i >= 0 && i < CHARACTER_COUNT ? i : 0;
  set_rider();
}
int game_character(void) { return s.ch; }

bool game_start_level(const char *name) {
  /* "level" or "level:spawn" */
  char level[16];
  const char *spawn = NULL;
  int n = 0;
  while (name[n] && name[n] != ':' && n < (int)sizeof level - 1) {
    level[n] = name[n];
    n++;
  }
  level[n] = '\0';
  if (name[n] == ':') spawn = name + n + 1;
  else if (name[n]) return false;
  const level_t *lv = level_by_name(level);
  if (!lv) return false;
  int sp = spawn ? level_spawn(lv, spawn) : 0;
  if (sp < 0) return false;
  start_session(lv, sp);
  s.prev = 0; /* replays and tests: keys act from the first tick */
  return true;
}


/* --------------------------------------------------------------- menus */

/* Pause menu actions (at most PAUSE_MAX items listed). */
#define PAUSE_MAX 14
enum {
  ACT_START,
  ACT_RESUME,
  ACT_RESTART,
  ACT_TOP,
  ACT_CHALLENGES,
  ACT_TRAVEL,
  ACT_END,
  ACT_QUIRKS,
  ACT_PUMP_FADE,
  ACT_CAMCORDER,
  ACT_NIGHT,
  ACT_QUIT
};

/* Items of the current menu (and, for the pause menu, their actions);
 * returns how many. */
static int menu_items(const char *items[], int acts[], int max) {
  int n = 0;
  switch (s.menu) {
    case MENU_TITLE:
      items[n++] = "SKATE";
      items[n++] = "CHARACTERS";
      items[n++] = "CHALLENGES";
      items[n++] = "LAB";
      items[n++] = "FLY-THROUGH TEST";
      items[n++] = "EXIT";
      break;
    case MENU_PAUSE:
      if (s.marker_in >= 0 && s.chal.active < 0)
        acts[n] = ACT_START, items[n++] = "START CHALLENGE";
      acts[n] = ACT_RESUME, items[n++] = "RESUME";
      acts[n] = ACT_RESTART;
      items[n++] = s.chal.active >= 0 ? "RESTART CHALLENGE" : "RESTART";
      if (s.lv->n_lifts) acts[n] = ACT_TOP, items[n++] = "TELEPORT TO TOP";
      if (s.lv->n_challenges)
        acts[n] = ACT_CHALLENGES, items[n++] = "CHALLENGES";
      if (s.lv->n_areas) acts[n] = ACT_TRAVEL, items[n++] = "TRAVEL";
      if (s.chal.active >= 0) acts[n] = ACT_END, items[n++] = "END CHALLENGE";
      acts[n] = ACT_NIGHT;
      items[n++] = s.night ? "NIGHT: ON" : "NIGHT: OFF";
      acts[n] = ACT_PUMP_FADE;
      items[n++] = s.pump_fade ? "PUMP FADE: ON" : "PUMP FADE: OFF";
      acts[n] = ACT_QUIRKS;
      items[n++] = s.quirks ? "QUIRKS: ON" : "QUIRKS: OFF";
      acts[n] = ACT_CAMCORDER;
      items[n++] = s.camcorder ? "CAMCORDER: ON" : "CAMCORDER: OFF";
      acts[n] = ACT_QUIT, items[n++] = "QUIT TO TITLE";
      break;
    case MENU_CHALLENGES:
      for (int i = 0; i < s.lv->n_challenges && n < max; i++)
        items[n++] = s.lv->challenges[i].name;
      break;
    case MENU_TRAVEL:
      for (int i = 0; i < s.lv->n_areas && n < max; i++)
        items[n++] = s.lv->areas[i].name;
      break;
  }
  return n;
}

static void open_menu(menu_t m) {
  s.state = ST_MENU;
  s.menu = m;
  s.cursor = 0;
}

static void open_card(card_t c, int ch, state_t back) {
  s.state = ST_CARD;
  s.card = c;
  s.card_ch = ch;
  s.card_back = back;
}

static void store_save(void) {
  if (!s.save_locked) save_store(&s.save);
}

static void remember_bests(void) {
  bool changed = false;
  if (s.tricks.total > s.save.best_session && s.chal.active < 0) {
    s.save.best_session = s.tricks.total;
    changed = true;
  }
  if (changed) store_save();
}

/* Starts challenge i: at its spawn, the clock running. */
static void start_challenge(int i) {
  if (s.lv != &k_level_city) start_session(&k_level_city, 0);
  move_to_spawn(s.lv->challenges[i].spawn);
  chal_reset(&s.chal, s.lv, &s.sk, &s.tricks);
  chal_start(&s.chal, i, &s.sk, &s.tricks);
  strike_clear(); /* nothing of it in a challenge */
  s.marker_block = i; /* its card is done with until rearmed */
  s.state = ST_PLAY;
}

static void quit_to_title(void) {
  remember_bests();
  chal_stop(&s.chal);
  start_session(&k_level_city, 0);
  s.state = ST_TITLE;
  s.menu = MENU_TITLE;
  s.cursor = 0;
}

static void start_fly(const level_t *lv) {
  start_session(lv, 0);
  s.state = ST_FLY;
  s.fly_s = 0.0f;
  s.fly_page = 0;
  s.fly_min_reach = 1.0f;
  perf_fly_start();
  s.fly_done = lv->n_fly < 2;
  if (lv->n_fly) {
    s.fly_eye = v3(lv->fly[0].ex, lv->fly[0].ey, lv->fly[0].ez);
    s.fly_look = v3(lv->fly[0].tx, lv->fly[0].ty, lv->fly[0].tz);
  }
}

/* OK on a menu item. Returns false to quit the app. */
static bool menu_select(void) {
  int i = s.cursor;
  switch (s.menu) {
    case MENU_TITLE:
      if (i == 0) {
        start_session(&k_level_city, 0);
      } else if (i == 1) {
        s.state = ST_CHARS;
        s.ch_was = s.ch;
        s.quirks_was = s.quirks;
        s.ch_t0 = s.ticks;
        rig_reset(&s.rig);
      } else if (i == 2) {
        s.list_parent = MENU_TITLE;
        open_menu(MENU_CHALLENGES);
      } else if (i == 3) {
        /* The test park (levels/lab.lvl): pick where to start. */
        start_session(&k_level_lab, 0);
        s.list_parent = MENU_TITLE;
        open_menu(MENU_TRAVEL);
      } else if (i == 4) {
        start_fly(&k_level_city);
      } else {
        return false;
      }
      break;
    case MENU_PAUSE: {
      const char *items[PAUSE_MAX];
      int acts[PAUSE_MAX];
      menu_items(items, acts, PAUSE_MAX);
      switch (acts[i]) {
        case ACT_START: /* the marker's card; BACK returns here */
          s.list_parent = MENU_PAUSE;
          open_card(CARD_INTRO, s.marker_in, ST_MENU);
          break;
        case ACT_RESUME:
          s.state = ST_PLAY;
          break;
        case ACT_RESTART:
          if (s.chal.active >= 0) {
            start_challenge(s.chal.active);
          } else {
            remember_bests();
            start_session(s.lv, s.spawn);
          }
          break;
        case ACT_TOP:
          chal_stop(&s.chal);
          move_to_spawn(s.lv->lifts[0].spawn);
          s.state = ST_PLAY;
          break;
        case ACT_CHALLENGES:
          s.list_parent = MENU_PAUSE;
          open_menu(MENU_CHALLENGES);
          break;
        case ACT_TRAVEL:
          s.list_parent = MENU_PAUSE;
          open_menu(MENU_TRAVEL);
          break;
        case ACT_END:
          chal_stop(&s.chal);
          s.state = ST_PLAY;
          break;
        case ACT_QUIRKS: /* toggles in place, like the camcorder */
          s.quirks = !s.quirks;
          if (s.quirks) s.save.options &= ~SAVE_OPT_NO_QUIRKS;
          else s.save.options |= SAVE_OPT_NO_QUIRKS;
          set_rider();
          store_save();
          break;
        case ACT_PUMP_FADE: /* toggles in place */
          s.pump_fade = !s.pump_fade;
          if (s.pump_fade) s.save.options &= ~SAVE_OPT_NO_PUMP_FADE;
          else s.save.options |= SAVE_OPT_NO_PUMP_FADE;
          store_save();
          break;
        case ACT_CAMCORDER: /* toggles in place; the menu stays open */
          s.camcorder = !s.camcorder;
          if (s.camcorder) s.save.options |= SAVE_OPT_CAMCORDER;
          else s.save.options &= ~SAVE_OPT_CAMCORDER;
          store_save();
          break;
        case ACT_NIGHT: /* toggles in place */
          game_set_night(!s.night);
          if (s.night) s.save.options |= SAVE_OPT_NIGHT;
          else s.save.options &= ~SAVE_OPT_NIGHT;
          store_save();
          break;
        default:
          quit_to_title();
          break;
      }
      break;
    }
    case MENU_CHALLENGES:
      open_card(CARD_INTRO, i, ST_MENU);
      break;
    case MENU_TRAVEL:
      s.list_parent = MENU_PAUSE;
      chal_stop(&s.chal);
      move_to_spawn(s.lv->areas[i].spawn);
      s.spawn = s.lv->areas[i].spawn;
      s.state = ST_PLAY;
      break;
  }
  return true;
}

/* Where pause menu action `act` is listed (0 if it isn't). */
static int pause_item(int act) {
  const char *items[PAUSE_MAX];
  int acts[PAUSE_MAX];
  menu_t m = s.menu;
  s.menu = MENU_PAUSE;
  int n = menu_items(items, acts, PAUSE_MAX);
  s.menu = m;
  for (int i = 0; i < n; i++)
    if (acts[i] == act) return i;
  return 0;
}

static void menu_back(void) {
  switch (s.menu) {
    case MENU_TITLE: break;
    case MENU_PAUSE: s.state = ST_PLAY; break;
    case MENU_CHALLENGES: {
      menu_t p = s.list_parent;
      open_menu(p);
      s.cursor = p == MENU_TITLE ? 2 : pause_item(ACT_CHALLENGES);
      break;
    }
    case MENU_TRAVEL:
      if (s.list_parent == MENU_TITLE) { /* the title's LAB */
        quit_to_title();
        s.cursor = 3;
        break;
      }
      open_menu(MENU_PAUSE);
      s.cursor = pause_item(ACT_TRAVEL);
      break;
  }
}

/* Returns false to quit. */
static bool update_menu(buttons_t pressed) {
  const char *items[SAVE_CHALLENGES];
  int acts[SAVE_CHALLENGES];
  int n = menu_items(items, acts, SAVE_CHALLENGES);
  if (n > 0) {
    if (pressed & BTN_UP) s.cursor = (s.cursor + n - 1) % n;
    if (pressed & BTN_DOWN) s.cursor = (s.cursor + 1) % n;
    if (pressed & BTN_OK) return menu_select();
  }
  if (pressed & BTN_BACK) {
    if (s.menu == MENU_TITLE) return false;
    menu_back();
  }
  return true;
}

/* The fly-through's report card: pages, then back to the title. (The card
 * shows while the state is still ST_FLY, so update_fly calls this.) */
static void fly_card_keys(buttons_t pressed) {
  if (pressed & (BTN_OK | BTN_BACK)) {
    quit_to_title();
    return;
  }
  if (pressed & BTN_RIGHT) s.fly_page = (s.fly_page + 1) % FLY_PAGES;
  if (pressed & BTN_LEFT) s.fly_page = (s.fly_page + FLY_PAGES - 1) % FLY_PAGES;
}

static void update_card(buttons_t pressed) {
  switch (s.card) {
    case CARD_INTRO:
      if (pressed & BTN_OK) {
        start_challenge(s.card_ch);
      } else if (pressed & BTN_BACK) {
        s.state = s.card_back;
        if (s.card_back == ST_MENU)
          s.cursor = s.menu == MENU_CHALLENGES ? s.card_ch : 0;
      }
      break;
    case CARD_FAILED:
      if (pressed & BTN_OK)
        start_challenge(s.card_ch);
      else if (pressed & BTN_BACK)
        s.state = ST_PLAY;
      break;
    case CARD_FLY:
      fly_card_keys(pressed);
      break;
  }
}

/* Character select: LEFT/RIGHT go through them (the rider on show
 * changes at once), UP/DOWN turn quirks on or off, OK keeps both (saved),
 * BACK goes back to what was chosen before. */
static void update_chars(buttons_t pressed) {
  if (pressed & BTN_RIGHT) s.ch = (s.ch + 1) % CHARACTER_COUNT;
  if (pressed & BTN_LEFT) s.ch = (s.ch + CHARACTER_COUNT - 1) % CHARACTER_COUNT;
  if (pressed & (BTN_LEFT | BTN_RIGHT)) rig_reset(&s.rig);
  if (pressed & (BTN_UP | BTN_DOWN)) s.quirks = !s.quirks;
  if (pressed & BTN_OK) {
    s.save.options = (s.save.options & ~SAVE_OPT_CHAR_MASK) |
                     (uint32_t)s.ch << SAVE_OPT_CHAR_SHIFT;
    if (s.quirks) s.save.options &= ~SAVE_OPT_NO_QUIRKS;
    else s.save.options |= SAVE_OPT_NO_QUIRKS;
    if (s.ch != s.ch_was || s.quirks != s.quirks_was) store_save();
  } else if (pressed & BTN_BACK) {
    s.ch = s.ch_was;
    s.quirks = s.quirks_was;
  } else {
    return;
  }
  /* Back to the title, its cursor on CHARACTERS; the city's skater takes
   * the rider's stats. */
  game_debug_character(s.ch);
  s.state = ST_TITLE;
  s.menu = MENU_TITLE;
  s.cursor = 1;
}

/* ---------------------------------------------------------------- play */

static void update_rig(void) {
  const skater_t *sk = &s.sk;
  const tricks_t *tr = &s.tricks;
  int target = POSE_RIDE, stick = tr->flick.stick;
  float blend = POSE_BLEND_TIME;
  if (skater_bailing(sk)) {
    target = sk->bail_reason == BAIL_CRASHOUT ? POSE_CRASHOUT : POSE_BAIL;
  } else if (skater_asleep(sk)) {
    target = POSE_SLUMP;
    blend = SLUMP_BLEND_TIME;
  } else if (tr->ride_id >= 0) {
    target = k_tricks[tr->ride_id].pose;
  } else if (sk->grind >= 0) {
    target = sk->grind_perp ? POSE_BOARDSLIDE : POSE_GRIND_5050;
  } else if (sk->grounded) {
    if (sk->push_t >= 0.0f)
      target = RIG_PUSH;
    else if (sk->pump_extend_t > 0.0f)
      target = POSE_EXTEND;
    else if (stick == 2 || stick == 8 || sk->pumping)
      target = POSE_CROUCH;
  } else if (tr->grabbing) {
    target = k_tricks[tr->grab_id].pose;
    blend = POSE_GRAB_BLEND_TIME;
  } else {
    target = POSE_TUCK;
  }
  rig_update(&s.rig, target, sk->fakie, sk->push_t, blend);
}


/* A challenge finished (or the time ran out): record it and show its card. */
static void challenge_event(chal_event_t ev) {
  int i = s.chal.active;
  if (ev == CHAL_COMPLETE) {
    if (i < SAVE_CHALLENGES) {
      s.save.done |= 1u << i;
      if (s.chal.result > s.save.best[i]) s.save.best[i] = s.chal.result;
    }
    store_save();
    s.banner_t = BANNER_TIME;
    s.banner_ch = i;
    s.banner_result = s.chal.result;
    chal_stop(&s.chal);
  } else {
    chal_stop(&s.chal);
    open_card(CARD_FAILED, i, ST_PLAY);
  }
}

/* Challenge markers (free skate): which one the skater is in (for the
 * banner and the pause menu); stopping in one opens its intro card. */
static void check_markers(void) {
  const skater_t *sk = &s.sk;
  s.marker_in = -1;
  if (s.chal.active >= 0 || skater_bailing(sk)) return;
  int inside = -1;
  for (int i = 0; i < s.lv->n_challenges; i++) {
    const lvl_challenge_t *ch = &s.lv->challenges[i];
    float dx = s.sk.pos.x - ch->mx, dz = s.sk.pos.z - ch->mz;
    float dy = s.sk.pos.y - ch->my;
    if (dx * dx + dz * dz < MARKER_R * MARKER_R && dy > -1.0f && dy < 2.5f)
      inside = i;
  }
  s.marker_in = inside;
  float speed = skater_speed(sk);
  if (inside != s.marker_block || speed > MARKER_REARM_SPEED)
    s.marker_block = -1;
  if (inside >= 0 && inside != s.marker_block && sk->grounded &&
      sk->grind < 0 && !sk->manual && speed < MARKER_STOP_SPEED) {
    s.marker_block = inside;
    open_card(CARD_INTRO, inside, ST_PLAY);
  }
}

/* Stopped on a lift's pad: start riding it. */
static void check_lifts(void) {
  const skater_t *sk = &s.sk;
  if (!sk->grounded || skater_bailing(sk) || skater_speed(sk) > LIFT_MAX_SPEED)
    return;
  for (int i = 0; i < s.lv->n_lifts; i++) {
    const lvl_lift_t *l = &s.lv->lifts[i];
    if (sk->pos.x >= l->x0 && sk->pos.x <= l->x1 && sk->pos.z >= l->z0 &&
        sk->pos.z <= l->z1) {
      s.lift = i;
      s.lift_y = l->teleport ? 0.0f : sk->pos.y;
      s.sk.vel = v3(0.0f, 0.0f, 0.0f);
      s.sk.push_t = -1.0f;
      return;
    }
  }
}

/* ALI STRIKE's tick (strike.h): its clock runs in free skate only; one
 * falls only with the rider rolling on the ground, and never in a
 * challenge, on a lift, in a bail or a quirk event (asleep, one due,
 * AURA). An ALI GAP scores. */
static void step_strike(void) {
  const skater_t *sk = &s.sk;
  const bool free_skate = s.chal.active < 0 && s.lift < 0;
  strike_in_t in;
  in.sk = sk;
  in.eye = s.cam.eye;
  in.look = s.cam.focus;
  in.timer = s.ali_strike && free_skate;
  in.may = free_skate && sk->grounded && sk->grind < 0 &&
           !skater_bailing(sk) && !skater_asleep(sk) && !sk->event_due &&
           sk->aura_t <= 0.0f;
  in.gaps = free_skate;
  if (strike_step(&in) & STRIKE_EV_GAP) s.tricks.total += STRIKE_GAP_POINTS;
}

/* Riding a lift: up to its spawn's height, then off at the spawn. */
static void update_lift(void) {
  const lvl_lift_t *lift = &s.lv->lifts[s.lift];
  const lvl_spawn_t *sp = &s.lv->spawns[lift->spawn];
  s.lift_y += (lift->teleport ? 1.0f : LIFT_SPEED) * TICK_DT;
  if (lift->teleport ? s.lift_y >= TELEPORT_WARP : s.lift_y >= sp->y) {
    const bool tele = lift->teleport != 0;
    int spawn = s.lv->lifts[s.lift].spawn;
    uint32_t total = s.tricks.total;
    int chal = s.chal.active;
    chal_t keep = s.chal;
    move_to_spawn(spawn);
    s.tricks.total = total;
    if (chal >= 0) { /* the clock keeps running */
      s.chal = keep;
      s.chal.landings_seen = s.sk.landings;
      s.chal.bails_seen = s.sk.bails;
      s.chal.airs_seen = s.tricks.airs_landed;
      s.chal.in_air = false;
    }
    if (tele) s.tele_after = 0.0f;
    return;
  }
  if (!lift->teleport) s.sk.pos.y = s.lift_y;
  s.sk.safe_pos[0] = s.sk.safe_pos[1] = s.sk.pos;
  update_rig();
  cam_update(&s.cam, &s.sk);
  step_strike();
  if (s.chal.active >= 0) {
    s.chal.time_left -= TICK_DT;
    if (s.chal.time_left <= 0.0f) {
      s.chal.time_left = 0.0f;
      s.lift = -1;
      challenge_event(CHAL_FAILED);
    }
  }
}

static void update_play(buttons_t held, buttons_t pressed) {
  if (s.banner_t > 0.0f) s.banner_t -= TICK_DT;
  if (s.tele_after >= 0.0f && (s.tele_after += TICK_DT) > TELEPORT_AFTER)
    s.tele_after = -1.0f;
  if (s.lift >= 0) {
    update_lift();
    return;
  }
  skater_input_t in = {0};
  in.push = (held & BTN_OK) != 0;
  in.left = (held & BTN_LEFT) != 0;
  in.right = (held & BTN_RIGHT) != 0;
  in.brake = (held & BTN_DOWN) != 0;
  in.pump_no_fade = !s.pump_fade;
  if (pressed & BTN_EXE) skater_respawn(&s.sk);
  /* Asleep, the trick keys do nothing (the skater ignores the rest). */
  tricks_input(&s.tricks, &s.sk,
               skater_asleep(&s.sk) ? 0 : held, &in);
  skater_step(&s.sk, in);
  tricks_after_step(&s.tricks, &s.sk);
  if (s.sk.respawns != s.respawns_seen) {
    /* Respawned (after a bail, or reset): the camera and rider start
     * afresh there. */
    s.respawns_seen = s.sk.respawns;
    cam_reset(&s.cam, &s.sk);
    rig_reset(&s.rig);
  }
  update_rig();
  cam_update(&s.cam, &s.sk);
  step_strike();
  if (s.tricks.airs_landed != s.airs_seen) {
    s.airs_seen = s.tricks.airs_landed;
    if (s.tricks.last_award > s.save.best_combo) {
      s.save.best_combo = s.tricks.last_award;
      store_save();
    }
  }
  chal_event_t ev = chal_step(&s.chal, &s.sk, &s.tricks);
  if (ev != CHAL_NONE) {
    challenge_event(ev);
    return;
  }
  check_markers();
  check_lifts();
}

/* The fly path at distance d along its eye polyline. */
static void fly_at(const level_t *lv, float d, vec3_t *eye, vec3_t *look,
                   bool *end) {
  *end = true;
  for (int i = 0; i + 1 < lv->n_fly; i++) {
    const lvl_fly_t *a = &lv->fly[i], *b = &lv->fly[i + 1];
    vec3_t ea = v3(a->ex, a->ey, a->ez), eb = v3(b->ex, b->ey, b->ez);
    float len = v3_length(v3_sub(eb, ea));
    if (d <= len || i + 2 == lv->n_fly) {
      float t = len > 0.0f ? d / len : 1.0f;
      if (t > 1.0f) t = 1.0f;
      else *end = false;
      *eye = v3_lerp(ea, eb, t);
      *look = v3_lerp(v3(a->tx, a->ty, a->tz), v3(b->tx, b->ty, b->tz), t);
      return;
    }
    d -= len;
  }
}

static void update_fly(buttons_t pressed) {
  if (s.fly_done) {
    fly_card_keys(pressed);
    return;
  }
  if (pressed & BTN_BACK) {
    quit_to_title();
    return;
  }
  /* The path advances TICKS_PER_FRAME ticks' worth a rendered frame,
   * however many ticks the calculator runs to catch up after a slow
   * frame: frame N of the report is the same view on the calculator as in
   * the bench (tests/bench.c). The extra ticks still cost their camera
   * search. */
  bool end = false;
  if (s.frame_ticks <= TICKS_PER_FRAME) {
    s.fly_s += FLY_SPEED * TICK_DT;
    fly_at(s.lv, s.fly_s, &s.fly_eye, &s.fly_look, &end);
  }
  /* The camera's collision search, as a chase camera there would run it
   * every tick (it's part of the frame's cost). */
  (void)cam_clear_view(s.fly_look, s.fly_eye);
  /* The skater stands at the look point (a frame in play always has it
   * on screen). */
  vec3_t d = v3_sub(s.fly_look, s.fly_eye);
  d.y = 0.0f;
  if (v3_length(d) > 0.1f) s.sk.fwd = v3_normalize(d);
  s.sk.pos = v3(s.fly_look.x, s.fly_look.y - CAM_LOOK_HEIGHT, s.fly_look.z);
  if (end) {
    s.fly_done = true;
    perf_fly_end();
  }
}

static bool update(buttons_t held);

bool game_update(buttons_t held) {
  const uint32_t t0 = platform_perf_micros();
  if (!s.frame_open) {
    s.perf_start = t0;
    s.frame_open = true;
    s.frame_ticks = 0;
  }
  s.frame_ticks++;
  const bool keep = update(held);
  perf_add(PS_UPDATE, platform_perf_micros() - t0);
  return keep;
}

static bool update(buttons_t held) {
  buttons_t pressed = held & ~s.prev;
  s.prev = held;
  s.ticks++;
  if (pressed & BTN_SHIFT) s.debug = !s.debug;
  if (pressed & BTN_ALPHA) {
    /* Next listed height that fits the band buffers, wrapping around. */
    int i = 0;
    while (i < N_BAND_HEIGHTS && k_band_heights[i] != s.band_h) i++;
    for (int tries = 0; tries < N_BAND_HEIGHTS; tries++) {
      i = (i + 1) % N_BAND_HEIGHTS;
      if (k_band_heights[i] <= R_BAND_H_MAX) {
        s.band_h = k_band_heights[i];
        break;
      }
    }
  }
  switch (s.state) {
    case ST_TITLE:
    case ST_MENU:
      return update_menu(pressed);
    case ST_CARD:
      update_card(pressed);
      return true;
    case ST_FLY:
      update_fly(pressed);
      return true;
    case ST_CHARS:
      update_chars(pressed);
      return true;
    case ST_PLAY:
      if (pressed & BTN_BACK) {
        open_menu(MENU_PAUSE);
        return true;
      }
      s.rec_ticks++;
      update_play(held, pressed);
      return true;
  }
  return true;
}

const skater_t *game_skater(void) { return &s.sk; }
const tricks_t *game_tricks(void) { return &s.tricks; }
const rig_t *game_rig(void) { return &s.rig; }
const chal_t *game_chal(void) { return &s.chal; }
const save_t *game_save(void) { return &s.save; }
bool game_on_lift(void) { return s.lift >= 0; }
int game_marker(void) { return s.marker_in; }
int game_state(void) { return (int)s.state; }
void game_debug_fly(const char *level) { start_fly(level_by_name(level)); }
void game_debug_fly_view(float eye[3], float look[3]) {
  eye[0] = s.fly_eye.x, eye[1] = s.fly_eye.y, eye[2] = s.fly_eye.z;
  look[0] = s.fly_look.x, look[1] = s.fly_look.y, look[2] = s.fly_look.z;
}
void game_debug_cam_view(float eye[3], float look[3]) {
  eye[0] = s.cam.eye.x, eye[1] = s.cam.eye.y, eye[2] = s.cam.eye.z;
  look[0] = s.cam.focus.x, look[1] = s.cam.focus.y, look[2] = s.cam.focus.z;
}
bool game_debug_fly_done(void) { return s.fly_done; }
void game_debug_skip_frame(void) { s.frame_open = false; }
int game_debug_fly_page(void) { return s.fly_page; }
void game_debug_chunk_filter(const uint8_t *bits) { s_chunk_filter = bits; }
void game_debug_pvs(bool on) { s_no_pvs = !on; }
void game_debug_shadow_cap(bool on) { s_no_shadow_cap = !on; }
void game_debug_frame_time(int64_t us) { s.frame_us_override = us; }
float game_debug_reach(void) { return s.reach; }
static float s_last_fog_end;
float game_debug_fog_end(void) { return s_last_fog_end; }
void game_debug_view(const float eye[3], const float look[3]) {
  s.fly_eye = v3(eye[0], eye[1], eye[2]);
  s.fly_look = v3(look[0], look[1], look[2]);
}
void game_debug_place(float x, float y, float z, float yaw) {
  skater_reset(&s.sk, x, z, yaw);
  set_rider();
  s.sk.pos.y = s.sk.safe_pos[0].y = s.sk.safe_pos[1].y = y;
  s.respawns_seen = s.sk.respawns;
  cam_reset(&s.cam, &s.sk);
}
void game_debug_challenge(int i) {
  start_session(&k_level_city, 0);
  start_challenge(i);
}


/* The level: whole chunks culled first, then each LOD group at the level
 * its size on screen picks (tuning.h LOD_*), then each mesh by r_draw. */
static float s_lod_k = 1.0f; /* game_debug_lod_scale */
static uint8_t *s_lod_trace; /* game_debug_lod_trace */
static int s_lod_trace_n;
void game_debug_lod_trace(uint8_t *per_group, int n) {
  s_lod_trace = per_group;
  s_lod_trace_n = n;
}
void game_debug_lod_scale(float k) { s_lod_k = k; }
static bool s_textures = true; /* game_debug_textures */
void game_debug_textures(bool on) { s_textures = on; }
static float s_tex_far_k = 1.0f; /* game_debug_tex_far */
void game_debug_tex_far(float k) { s_tex_far_k = k; }
static float s_lod_bias = TEX_LOD_BIAS; /* game_debug_tex_lod */
static uint8_t s_lod_dither = TEX_LOD_DITHER;
void game_debug_tex_lod(float bias, int dither) {
  s_lod_bias = bias;
  s_lod_dither = (uint8_t)dither;
}

/* The visibility row for an eye (level.h pvs), or NULL: draw every chunk. */
static const uint8_t *pvs_row(const level_t *lv, vec3_t eye) {
  if (!lv->pvs || s_no_pvs) return NULL;
  const float fx = (eye.x - lv->x0) / lv->pvs_cell,
              fz = (eye.z - lv->z0) / lv->pvs_cell;
  if (!(fx >= 0.0f && fz >= 0.0f)) return NULL;
  const int i = (int)fx, j = (int)fz;
  if (i >= lv->pvs_w || j >= lv->pvs_h) return NULL;
  const int cell = j * lv->pvs_w + i;
  if (park_underground(eye)) { /* in a tunnel: its own rows */
    if (!lv->pvs_under || lv->pvs_under[cell] == 255) return NULL;
    return lv->pvs +
           (2 * lv->pvs_w * lv->pvs_h + lv->pvs_under[cell]) * lv->pvs_stride;
  }
  if (eye.y < 0.0f && lv->pvs_deep && lv->pvs_deep[cell] != 0xFFFF &&
      eye.y <= (float)lv->pvs_deep_y[cell] && park_in_hole(eye))
    return lv->pvs + (size_t)lv->pvs_deep[cell] * lv->pvs_stride; /* deep in a channel */
  if (eye.y < 0.0f && lv->pvs_pit && lv->pvs_pit[cell] != 255 &&
      park_in_hole(eye)) /* down in a pit: what's seen down its tunnels */
    return lv->pvs +
           (2 * lv->pvs_w * lv->pvs_h + lv->pvs_pit[cell]) * lv->pvs_stride;
  const float ceil = (float)lv->pvs_ceil[cell];
  if (eye.y <= ceil) return lv->pvs + cell * lv->pvs_stride;
  if (eye.y <= ceil + lv->pvs_hi) /* the high tier */
    return lv->pvs + (lv->pvs_w * lv->pvs_h + cell) * lv->pvs_stride;
  return NULL;
}

/* LOD state (tuning.h LOD_*): per group, where it stands, 0 .. 3 x
 * R_DITHER_ALL (level x R_DITHER_ALL + how far into the fade to the
 * next), in bits 0-5; bit 6: on screen this frame, bit 7: last frame. */
#define LOD_MAX_GROUPS 768 /* (tools/gen-level.py MAX_GROUPS: no level has more) */
static uint8_t s_lod_q[LOD_MAX_GROUPS];
#define LOD_NOW 0x40u
#define LOD_LAST 0x80u
static const level_t *s_lod_lv;
static bool s_lod_snap; /* game_debug_lod_snap */
static uint16_t s_lod_last_queued; /* the last frame's queue */
void game_debug_lod_snap(bool on) { s_lod_snap = on; }
#define LOD_PLACE 63u
#define LOD_STEP ((R_DITHER_ALL + LOD_FADE_FRAMES - 1) / LOD_FADE_FRAMES)

/* The level a projected size px picks, its thresholds x f (f > 1: coarser). */
static int lod_level_px(float px, float f) {
  return (px < LOD_PX_1 * f) + (px < LOD_PX_2 * f) + (px < LOD_PX_CULL * f);
}

/* A LOD group of `size` m, `dist` m away (from its sphere's middle, less
 * half its spread), on screen this frame: steps its state (s_lod_q[gi])
 * and returns the level to draw (0 full .. 3 culled) and in *t16 how far
 * into the fade to the next one, 0 .. R_DITHER_ALL - 1 (0: the level
 * alone). k scales the projected size (the adaptive draw distance; < 1
 * coarser). */
static int lod_step(int gi, float size, float dist, float focal, float k,
                    int *t16) {
  const float px = size * focal * k / (dist > 1.0f ? dist : 1.0f);
  /* where it may stand: coarser only past LOD_HYST under a threshold,
   * finer only past LOD_HYST over one; full near the eye */
  int lo = lod_level_px(px, 1.0f - LOD_HYST), hi = lod_level_px(px, 1.0f + LOD_HYST);
  if (dist <= LOD_NEAR_FULL) hi = 0;
  if (dist <= LOD_NEAR_FULL * (1.0f + LOD_FADE)) lo = 0;
  if (lo > hi) lo = hi;
  int q;
  if (gi >= LOD_MAX_GROUPS) {
    q = lod_level_px(px, 1.0f) * R_DITHER_ALL;
  } else {
    const uint8_t st = s_lod_q[gi];
    if (s_lod_snap || !(st & LOD_LAST)) {
      /* not on screen last frame: straight to its level */
      int l = lod_level_px(px, 1.0f);
      q = (l < lo ? lo : l > hi ? hi : l) * R_DITHER_ALL;
    } else {
      q = st & LOD_PLACE;
      /* the whole level it heads for: the nearest one, kept in [lo, hi] */
      int l = (q + R_DITHER_ALL / 2) / R_DITHER_ALL;
      l = l < lo ? lo : l > hi ? hi : l;
      const int goal = l * R_DITHER_ALL;
      /* (a full queue: no room to draw two levels) */
      const int step = s_lod_last_queued > LOD_FADE_QUEUE_MAX * R_MAX_TRIS
                           ? 3 * R_DITHER_ALL : LOD_STEP;
      q = q < goal ? (q + step > goal ? goal : q + step)
                   : (q - step < goal ? goal : q - step);
    }
    s_lod_q[gi] = (uint8_t)((unsigned)q | LOD_NOW);
  }
  const int lvl = q / R_DITHER_ALL;
  *t16 = q % R_DITHER_ALL;
  return lvl;
}

/* One instance of the level, posed. */
static void draw_inst(const lvl_inst_t *in) {
  mat4_t m = m4_translate(v3(in->x, in->y, in->z));
  if (in->yaw) {
    mat4_t r = m4_rotate_y((float)in->yaw * (0.5f * M_PI_F));
    m = m4_mul(&m, &r);
  }
  if (s.night) {
    /* night colours; props lit by the lamps near them */
    r_set_light_vis((float)in->lamp * (1.0f / 255.0f));
    r_draw_night(in->mesh, &m, in->night);
    r_set_light_vis(0.0f);
  } else {
    if (in->sun != 255) r_set_light_vis((float)in->sun * (1.0f / 255.0f));
    r_draw(in->mesh, &m);
    if (in->sun != 255) r_set_light_vis(1.0f);
  }
}

/* A LOD group at level lvl, fading t16 / R_DITHER_ALL of the way to the
 * next: what's in both drawn whole, what's only in one dithered (the
 * two patterns complementary). */
static void draw_group(const level_t *lv, const lvl_group_t *g, int lvl,
                       int t16) {
  const unsigned here = 1u << lvl, next = lvl < 2 ? 2u << lvl : 0u;
  for (int i = g->first; i < g->first + g->n; i++) {
    const lvl_inst_t *in = &lv->insts[i];
    const bool a = (in->lods & here) != 0,
               b = t16 > 0 && (in->lods & next) != 0;
    if (!a && !b) continue;
    if (a && !b && t16 > 0) r_set_dither(t16, true); /* fading out */
    if (b && !a) r_set_dither(t16, false);            /* fading in */
    draw_inst(in);
    r_set_dither(R_DITHER_ALL, false);
  }
}

/* The chunks draw_level drew this frame (for the shadow pass). */
/* (tools/gen-level.py MAX_CHUNKS: no level has more) */
#define DRAWN_CHUNKS_MAX 512
static uint8_t s_drawn_chunks[DRAWN_CHUNKS_MAX / 8];

static void draw_level(const level_t *lv, vec3_t eye, float lod_k,
                       float shade_far) {
  const uint8_t *vis = pvs_row(lv, eye);
  const float half = DEG2RAD(CAM_FOVY_DEG) * 0.5f;
  const float focal = 0.5f * (float)FB_H * m_cosf(half) / m_sinf(half);
  memset(s_drawn_chunks, 0, sizeof s_drawn_chunks);
  if (s_lod_trace) memset(s_lod_trace, 0xFF, (size_t)s_lod_trace_n);
  static vec3_t s_lod_eye;
  const vec3_t jump = v3_sub(eye, s_lod_eye);
  s_lod_eye = eye;
  if (s_lod_lv != lv || v3_dot(jump, jump) > LOD_CUT * LOD_CUT) {
    /* a new level, or a cut (a lift, a respawn): every group starts at
     * its level, as if it hadn't been on screen */
    s_lod_lv = lv;
    memset(s_lod_q, 0, sizeof s_lod_q);
  } else { /* this frame's marks become last frame's */
    for (int i = 0; i < LOD_MAX_GROUPS; i++)
      s_lod_q[i] = (uint8_t)(((s_lod_q[i] & LOD_NOW) << 1) | (s_lod_q[i] & LOD_PLACE));
  }
  for (int c = 0; c < lv->n_chunks; c++) {
    const lvl_chunk_t *ch = &lv->chunks[c];
    if (s_chunk_filter && !(s_chunk_filter[c >> 3] >> (c & 7) & 1)) continue;
    if (vis && !(vis[c >> 3] >> (c & 7) & 1)) continue; /* behind solid */
    if (!r_sphere_visible(v3(ch->cx, ch->cy, ch->cz), ch->radius)) continue;
    /* wholly underground (a tunnel) where the fog's end dithers out:
     * the ground in front would let it through its holes (by its top:
     * a tunnel's sphere pokes out of the ground). From above the ground,
     * any of it there: it's only seen through a mouth, and the ground
     * round the mouth dithers out too. */
    if (ch->top < 0.0f &&
        r_sphere_past_haze(v3(ch->cx, ch->cy, ch->cz), ch->radius, eye.y >= 0.0f))
      continue;
    if (c < DRAWN_CHUNKS_MAX) s_drawn_chunks[c >> 3] |= (uint8_t)(1u << (c & 7));
    for (int gi = ch->group_first; gi < ch->group_first + ch->n_groups; gi++) {
      const lvl_group_t *g = &lv->groups[gi];
      if (!r_sphere_visible(v3(g->cx, g->cy, g->cz), g->radius)) continue;
      const float dx = g->cx - eye.x, dy = g->cy - eye.y, dz = g->cz - eye.z;
      const float dist = m_sqrtf(dx * dx + dy * dy + dz * dz) -
                         0.5f * (g->radius - g->size);
      int t16;
      const int lvl = lod_step(gi, g->size, dist, focal, lod_k, &t16);
      if (s_lod_trace && gi < s_lod_trace_n)
        s_lod_trace[gi] = (uint8_t)(lvl * R_DITHER_ALL + t16);
      if (lvl < 3) draw_group(lv, g, lvl, t16);
    }
  }
  /* The shadow overlays of the chunks drawn, over the whole level: in
   * SHADE_RINGS rings out to shade_far, nearest first, while the queue
   * has room (SHADOW_QUEUE_MAX: they're the first detail shed). */
  for (int pass = 1; shade_far > 0.0f && pass <= SHADE_RINGS; pass++)
    for (int c = 0; c < lv->n_chunks; c++) {
      const lvl_chunk_t *ch = &lv->chunks[c];
      if (c >= DRAWN_CHUNKS_MAX || !(s_drawn_chunks[c >> 3] >> (c & 7) & 1) ||
          !ch->shade_n)
        continue;
      const float dx = ch->cx - eye.x, dz = ch->cz - eye.z;
      const float d2 = dx * dx + dz * dz;
      const float near = shade_far * (float)(pass - 1) / SHADE_RINGS + ch->radius;
      const float far = shade_far * (float)pass / SHADE_RINGS + ch->radius;
      if ((pass > 1 && d2 <= near * near) || d2 > far * far)
        continue;
      if (!s_no_shadow_cap &&
          r_stats()->tris_queued > SHADOW_QUEUE_MAX * R_MAX_TRIS)
        continue;
      for (int i = ch->shade_first; i < ch->shade_first + ch->shade_n; i++)
        draw_inst(&lv->insts[i]);
    }
}

/* Lens flare: when the sun is on screen and showed last frame
 * (r_sun_visible), discs along the line from it through the screen's
 * middle (FLARES: where along it, 0 the sun and 1 the middle; radius;
 * light), by how much of it showed, fading out within FLARE_EDGE px of
 * the screen's edges. */
static void draw_flares(void) {
  static const float k_flares[][5] = FLARES;
  float sx, sy;
  if (!r_sun_screen(&sx, &sy)) return;
  float k = r_sun_visible();
  float edge = sx < FB_W - sx ? sx : FB_W - sx;
  if (sy < edge) edge = sy;
  if (FB_H - sy < edge) edge = FB_H - sy;
  if (edge <= 0.0f || k <= 0.0f) return;
  if (edge < FLARE_EDGE) k *= edge / FLARE_EDGE;
  const float dx = 0.5f * FB_W - sx, dy = 0.5f * FB_H - sy;
  for (unsigned i = 0; i < sizeof k_flares / sizeof k_flares[0]; i++) {
    const float *f = k_flares[i];
    const int r = (int)(f[2] * k), g = (int)(f[3] * k), b = (int)(f[4] * k);
    if (r <= 0 && g <= 0 && b <= 0) continue;
    r_flare(sx + dx * f[0], sy + dy * f[0], f[1],
            (color_t)((r << 11) | (g << 5) | b));
  }
}

/* Light shafts (level.h lvl_shaft_t) near enough (SHAFT_DIST) and in
 * view: a strip along each, turned to face the eye, in SHAFT_SEGS pieces
 * that fade toward the ground, a narrow core over a wide glow; fading
 * out when the eye comes within SHAFT_NEAR of it. */
static void draw_shafts(const level_t *lv, vec3_t eye) {
  static const float k_seg[SHAFT_SEGS + 1] = SHAFT_PROFILE;
  for (int i = 0; i < lv->n_shafts; i++) {
    const lvl_shaft_t *sh = &lv->shafts[i];
    const vec3_t a = v3(sh->x0, sh->y0, sh->z0), b = v3(sh->x1, sh->y1, sh->z1);
    const vec3_t ab = v3_sub(b, a);
    const float len = m_sqrtf(v3_dot(ab, ab));
    const vec3_t mid = v3_add(a, v3_scale(ab, 0.5f));
    if (!r_sphere_visible(mid, 0.5f * len + sh->half_w)) continue;
    /* the eye's distance from the shaft's axis (the segment) */
    float t = v3_dot(v3_sub(eye, a), ab) / (len * len);
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    const vec3_t off = v3_sub(eye, v3_add(a, v3_scale(ab, t)));
    const float dist = m_sqrtf(v3_dot(off, off));
    if (dist > SHAFT_DIST) continue;
    float k = dist < SHAFT_NEAR ? (dist - 1.0f) / (SHAFT_NEAR - 1.0f) : 1.0f;
    if (dist > 0.8f * SHAFT_DIST) k *= (SHAFT_DIST - dist) / (0.2f * SHAFT_DIST);
    if (k <= 0.0f) continue;
    vec3_t side = v3_cross(ab, v3_sub(eye, mid));
    if (v3_dot(side, side) < 1e-6f) continue;
    side = v3_normalize(side);
    for (int strip = 0; strip < 2; strip++) {
      const vec3_t w = v3_scale(side, strip ? sh->half_w * 0.45f : sh->half_w);
      for (int g = 0; g < SHAFT_SEGS; g++) {
        const float f0 = (float)g / SHAFT_SEGS, f1 = (float)(g + 1) / SHAFT_SEGS;
        const float kk = k * 0.5f * (k_seg[g] + k_seg[g + 1]) * 0.5f;
        const int r = (int)(kk * SHAFT_R), gg = (int)(kk * SHAFT_G),
                  bb = (int)(kk * SHAFT_B);
        if (r <= 0 && gg <= 0 && bb <= 0) continue;
        const color_t add = (color_t)((r << 11) | (gg << 5) | bb);
        const vec3_t p0 = v3_add(a, v3_scale(ab, f0)),
                     p1 = v3_add(a, v3_scale(ab, f1));
        const vec3_t q[4] = {v3_sub(p0, w), v3_add(p0, w), v3_add(p1, w),
                             v3_sub(p1, w)};
        r_draw_glow(q, 4, add);
      }
    }
  }
}

/* Decals near enough to see (DECAL_DIST, tuning.h) and facing the eye.
 * Drawn after the level: they lie on its surfaces. */
static void draw_decals(const level_t *lv, vec3_t eye, float fog_end) {
  /* Per face (DIR_N, E, S, W, DECAL_UP): normal, texture right, down. */
  static const vec3_t k_n[5] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0},
                                {0, 1, 0}};
  static const vec3_t k_u[5] = {{-1, 0, 0}, {0, 0, -1}, {1, 0, 0}, {0, 0, 1},
                                {1, 0, 0}};
  static const vec3_t k_v[5] = {{0, -1, 0}, {0, -1, 0}, {0, -1, 0},
                                {0, -1, 0}, {0, 0, 1}};
  const float far = DECAL_DIST < fog_end ? DECAL_DIST : fog_end;
  for (int i = 0; i < lv->n_decals; i++) {
    const lvl_decal_t *d = &lv->decals[i];
    const vec3_t n = k_n[d->face];
    const float dx = d->x - eye.x, dy = d->y - eye.y, dz = d->z - eye.z;
    float r = d->radius * DECAL_DIST_PER_M;
    if (r > far) r = far;
    if (dx * dx + dy * dy + dz * dz > r * r) continue;
    if (dx * n.x + dy * n.y + dz * n.z >= 0.0f) continue; /* behind */
    const vec3_t c = v3(d->x, d->y, d->z);
    if (!r_sphere_visible(c, d->radius)) continue;
    /* Right and down turned by the decal's rotation, scaled to half its
     * size. */
    const float rc = (float)d->rc * (1.0f / 16384.0f),
                rs = (float)d->rs * (1.0f / 16384.0f);
    const vec3_t u0 = k_u[d->face], v0 = k_v[d->face];
    const vec3_t u = v3_scale(v3_sub(v3_scale(u0, rc), v3_scale(v0, rs)),
                              (float)d->hw * 0.001f);
    const vec3_t v = v3_scale(v3_add(v3_scale(u0, rs), v3_scale(v0, rc)),
                              (float)d->hh * 0.001f);
    const vec3_t q[4] = {v3_sub(v3_sub(c, u), v), v3_sub(v3_add(c, u), v),
                         v3_add(v3_add(c, u), v), v3_add(v3_sub(c, u), v)};
    r_draw_decal(q, n, &k_decal_tex[d->tex], k_decal_pal[d->pal],
                 (float)d->bright * (1.0f / 255.0f));
  }
}

static color_t shade_factor(float k, float l);
static vec3_t to_sun(void);

/* The level's shadow decals (lvl_shadow_t: small casters' shadows on the
 * ground) within SHADOW_DECAL_DIST m (and the fog), as shade decals: each
 * texel's coverage k / 15 of the shadow's factor (shade_factor). */
static void draw_shadow_decals(const level_t *lv, vec3_t eye, float fog_end) {
  static color_t pal[16];
  if (!pal[0]) {
    for (int i = 0; i < 16; i++)
      pal[i] = shade_factor((float)i * (1.0f / 15.0f), to_sun().y);
  }
  const float far = SHADOW_DECAL_DIST < fog_end ? SHADOW_DECAL_DIST : fog_end;
  const vec3_t up = v3(0, 1, 0);
  for (int i = 0; i < lv->n_shadows; i++) {
    const lvl_shadow_t *d = &lv->shadows[i];
    const float dx = d->x - eye.x, dy = d->y - eye.y, dz = d->z - eye.z;
    const float r = far + d->radius;
    if (dx * dx + dy * dy + dz * dz > r * r || dy >= 0.0f) continue;
    const vec3_t c = v3(d->x, d->y, d->z);
    if (!r_sphere_visible(c, d->radius)) continue;
    const float rc = (float)d->rc * (1.0f / 16384.0f),
                rs = (float)d->rs * (1.0f / 16384.0f);
    /* texture right: east turned by (rc, rs); down: south turned */
    const vec3_t u = v3_scale(v3(rc, 0, -rs), (float)d->hw * 0.001f);
    const vec3_t v = v3_scale(v3(rs, 0, rc), (float)d->hh * 0.001f);
    const vec3_t q[4] = {v3_sub(v3_sub(c, u), v), v3_sub(v3_add(c, u), v),
                         v3_add(v3_add(c, u), v), v3_add(v3_sub(c, u), v)};
    const r_texture_t tex = {d->texels, d->wlog2, d->hlog2, 3};
    r_draw_decal(q, up, &tex, pal, 1.0f);
  }
}

/* Contact darkening (lvl_contact_t) near the eye: each run cut into
 * pieces (shorter near the eye), each a darken decal with the contact
 * gradient, dark at the wall. */
static void draw_contacts(const level_t *lv, vec3_t eye, float fog_end) {
  const float far = CONTACT_DIST < fog_end ? CONTACT_DIST : fog_end;
  const vec3_t up = v3(0, 1, 0);
  for (int i = 0; i < lv->n_contacts; i++) {
    const lvl_contact_t *c = &lv->contacts[i];
    const int dir = c->flags & 3;
    const bool soft = (c->flags & CONTACT_SOFT) != 0;
    const float x = (float)c->x * 0.01f, z = (float)c->z * 0.01f,
                y = (float)c->y * 0.01f, len = (float)c->len * 0.1f;
    if (eye.y <= y) continue; /* seen from below */
    const float w = soft ? 0.6f : 1.2f; /* gen-level.py CONTACT_W */
    /* along the wall (a), out from it (n) */
    const float ax = (dir == DIR_N || dir == DIR_S) ? 1.0f : 0.0f,
                az = 1.0f - ax;
    const float nx = dir == DIR_E ? 1.0f : dir == DIR_W ? -1.0f : 0.0f,
                nz = dir == DIR_S ? 1.0f : dir == DIR_N ? -1.0f : 0.0f;
    const vec3_t mid = v3(x + ax * len * 0.5f + nx * w * 0.5f, y,
                          z + az * len * 0.5f + nz * w * 0.5f);
    const float dx = mid.x - eye.x, dy = mid.y - eye.y, dz = mid.z - eye.z;
    const float dist = m_sqrtf(dx * dx + dy * dy + dz * dz);
    if (dist > far + len * 0.5f) continue;
    if (!r_sphere_visible(mid, len * 0.5f + w)) continue;
    float plen = dist * CONTACT_PIECE_PER_M;
    if (plen < CONTACT_PIECE_NEAR) plen = CONTACT_PIECE_NEAR;
    if (plen > CONTACT_PIECE_FAR) plen = CONTACT_PIECE_FAR;
    const int n = (int)(len / plen) + 1;
    const float step = len / (float)n;
    for (int k = 0; k < n; k++) {
      const float a0 = step * (float)k, a1 = a0 + step;
      const vec3_t q[4] = {
          v3(x + ax * a0, y, z + az * a0), v3(x + ax * a1, y, z + az * a1),
          v3(x + ax * a1 + nx * w, y, z + az * a1 + nz * w),
          v3(x + ax * a0 + nx * w, y, z + az * a0 + nz * w)};
      const vec3_t pm = v3((q[0].x + q[2].x) * 0.5f, y, (q[0].z + q[2].z) * 0.5f);
      if (!r_sphere_visible(pm, step * 0.5f + w)) continue;
      r_draw_decal(q, up, &k_decal_tex[DTEX_CONTACT],
                   k_decal_pal[soft ? DPAL_CONTACT_SOFT : DPAL_CONTACT], 1.0f);
    }
  }
}

/* The board and the rider's parts, in the board's riding frame (x right,
 * y up, z toward the tail). The rig (rig.c) poses the rider and offsets the
 * board (grabs); a flip trick turns the board on top of that
 * (tricks_board_pose); the body leans into carves and tucks up over a
 * flip. */
/* Bailing: the loose board on its own, and the rider (POSE_BAIL) rolled
 * over about the bail axis, pivoting about the hips, which come down to
 * lie on the ground as the roll reaches flat. */
#define BAIL_PIVOT_H 0.55f /* pivot above the contact point, upright */
#define BAIL_LIE_H 0.14f   /* ... and lying flat */
/* The rider's shadow this frame (rider_shadow_begin): each part and the
 * board cast when `cast`: on the plane y = at.y if `flat`, else on the
 * plane through `at` with normal `n`. */
static struct {
  bool cast, flat;
  vec3_t at, n;
  color_t k;
} s_rshadow;

/* r_draw, and its shadow. */
static void draw_casting(const mesh_t *m, const mat4_t *model) {
  r_draw(m, model);
  if (s_rshadow.cast &&
      (s_no_shadow_cap ||
       r_stats()->tris_queued <= RIDER_SHADOW_QUEUE_MAX * R_MAX_TRIS)) {
    if (s_rshadow.flat)
      r_draw_shadow(m, model, s_rshadow.at.y, s_rshadow.k);
    else
      r_draw_shadow_on(m, model, s_rshadow.n, s_rshadow.at, s_rshadow.k);
  }
}

/* The chosen rider's parts, posed (rig_build), in `frame`. */
static void draw_rider(const mat4_t *frame, const rig_out_t *pose) {
  const character_t *c = &k_characters[s.ch];
  for (int i = 0; i < RIG_PARTS; i++) {
    mat4_t m = m4_mul(frame, &pose->part[i]);
    draw_casting(c->part[i], &m);
  }
}

/* The sun's direction (unit, toward it). */
static vec3_t to_sun(void) {
  return v3_normalize(v3(-SUN_DIR_X, -SUN_DIR_Y, -SUN_DIR_Z));
}

/* How much of the sun reaches the rider at p: the share of points at
 * RIDER_SUN_H heights that see it past every collider (marched toward it
 * RIDER_SUN_STEP at a time, RIDER_SUN_DIST far). */
static float rider_sun(vec3_t p) {
  static const float k_h[3] = RIDER_SUN_H;
  const vec3_t L = to_sun();
  int lit = 0;
  for (int i = 0; i < 3; i++) {
    bool open = true;
    for (float d = RIDER_SUN_STEP; d <= RIDER_SUN_DIST && open; d += RIDER_SUN_STEP)
      open = !park_solid(v3_add(v3(p.x, p.y + k_h[i], p.z), v3_scale(L, d)), 0.0f);
    lit += open;
  }
  return (float)lit / 3.0f;
}

/* A shadow overlay's factor (mesh.h MESH_SHADE) for a surface lit by
 * the sun at l (n.L): what's lit as it is in shade, faded to none as k
 * goes to 0. */
static color_t shade_factor(float k, float l) {
  const float amb[3] = {SUN_AMB_R, SUN_AMB_G, SUN_AMB_B};
  const float sun[3] = {SUN_LIGHT_R, SUN_LIGHT_G, SUN_LIGHT_B};
  int ch[3];
  for (int c = 0; c < 3; c++) {
    const float a = SUN_AMBIENT * amb[c];
    const float f = a / (a + (1.0f - SUN_AMBIENT) * sun[c] * l);
    ch[c] = (int)((1.0f - (1.0f - f) * k) * 255.0f + 0.5f);
  }
  return RGB565(ch[0], ch[1], ch[2]);
}

/* The rider's shadow and light, before drawing them: in the sun, cast
 * onto the surface ridden (grounded), else the nearest one below that
 * isn't a wall, fading out with height (gone at RIDER_SHADOW_FADE_H): on
 * flat ground or a flat top exactly, on anything else (slopes,
 * transitions) onto its plane at the contact point; in shade, none and
 * the rider lit by the sky alone. */
static float lamp_share(const level_t *lv, vec3_t p);

static void rider_shadow_begin(const skater_t *sk) {
  s_rshadow.cast = false;
  const vec3_t pos = sk->pos;
  if (s.night) { /* lit by the lamps near; no sun, no shadow */
    r_set_light_vis(lamp_share(s.lv, v3(pos.x, pos.y + 0.9f, pos.z)));
    return;
  }
  const float vis = rider_sun(pos);
  r_set_light_vis(vis);
  if (vis <= 0.0f) return;
  park_hit_t best;
  bool found = false;
  if (sk->grounded && sk->surface != SURF_NONE)
    found = park_surface(sk->surface, pos, &best);
  if (!found) {
    park_hit_t hits[8];
    const int n = park_surfaces(v3(pos.x, pos.y + 0.05f, pos.z), hits, 8);
    for (int i = 0; i < n; i++)
      if (hits[i].dist >= -0.1f && hits[i].normal.y > RIDER_SHADOW_MIN_NY &&
          (!found || hits[i].dist < best.dist)) {
        best = hits[i];
        found = true;
      }
    if (found) best.dist -= 0.05f;
  } else {
    best.dist = 0.0f;
  }
  if (!found) return;
  const float height = best.dist;
  float k = 1.0f - (height > 0.0f ? height : 0.0f) / RIDER_SHADOW_FADE_H;
  if (k <= 0.0f) return;
  k *= vis;
  const surf_kind_t kind = park_surface_kind(best.id);
  const vec3_t L = to_sun();
  const float l = v3_dot(best.normal, L);
  if (l <= 0.05f) return; /* the surface faces away from the sun */
  if (kind != SURFK_TRANS && kind != SURFK_VERT) {
    /* Flat ground or a flat top exactly; planes (slopes, banks, hills)
     * onto their plane. */
    s_rshadow.cast = true;
    s_rshadow.flat = (kind == SURFK_GROUND || kind == SURFK_FLAT) &&
                     best.normal.y > 0.99f;
    s_rshadow.at = best.point;
    s_rshadow.n = best.normal;
    s_rshadow.k = shade_factor(k, s_rshadow.flat ? L.y : l);
    return;
  }
  /* Curved (a transition, vert): its tangent plane would leave the
   * surface within the shadow's length, so a blob there, where the
   * rider's middle (RIDER_BLOB_MID m up) casts on that plane, stretched
   * along the sun (to RIDER_BLOB_LONG at most). */
  const vec3_t nrm = best.normal;
  const vec3_t mid = v3_add(pos, v3_scale(sk->up, RIDER_BLOB_MID));
  const vec3_t c0 = v3_sub(mid, v3_scale(L, v3_dot(nrm, v3_sub(mid, best.point)) / l));
  park_hit_t on;
  if (!park_surface(best.id, c0, &on)) on.point = c0, on.normal = nrm;
  const vec3_t c = v3_add(on.point, v3_scale(on.normal, 0.01f));
  /* along: the sun's direction in the surface, across: square to it */
  vec3_t along = v3_sub(L, v3_scale(on.normal, v3_dot(L, on.normal)));
  if (v3_dot(along, along) < 1e-4f) along = v3_cross(on.normal, v3(1, 0, 0));
  along = v3_normalize(along);
  const vec3_t across = v3_cross(on.normal, along);
  float half_long = RIDER_BLOB_HALF / l;
  if (half_long > RIDER_BLOB_LONG) half_long = RIDER_BLOB_LONG;
  const vec3_t u = v3_scale(along, half_long),
               v = v3_scale(across, RIDER_BLOB_HALF);
  const vec3_t q[4] = {v3_sub(v3_sub(c, u), v), v3_sub(v3_add(c, u), v),
                       v3_add(v3_add(c, u), v), v3_add(v3_sub(c, u), v)};
  if (!r_sphere_visible(c, half_long * 1.42f)) return;
  color_t p[16];
  k *= RIDER_BLOB_K;
  for (int i = 0; i < 16; i++)
    p[i] = (color_t)(32 - (int)((float)(32 - (int)k_decal_pal[DPAL_BLOB][i]) * k + 0.5f));
  r_draw_decal(q, on.normal, &k_decal_tex[DTEX_BLOB], p, 1.0f);
}

static void rider_shadow_end(void) {
  s_rshadow.cast = false;
  r_set_light_vis(s.night ? 0.0f : 1.0f);
}

static rig_out_t s_pose; /* ~900 B: kept off Epsilon's shared stack */

static void draw_bail(const skater_t *sk, const rig_out_t *pose) {
  vec3_t bu = sk->board_up, bb = v3_scale(sk->board_fwd, -1.0f);
  mat4_t board = m4_from_basis(v3_cross(bu, bb), bu, bb,
                               v3_sub(sk->board_pos,
                                      v3_scale(bu, RIG_BOARD_PIVOT)));
  draw_casting(&mesh_board, &board);

  vec3_t up = sk->up, back = v3_scale(sk->fwd, -1.0f);
  vec3_t right = v3_cross(up, back), axis = sk->bail_axis;
  float th = sk->tumble, c = m_cosf(th);
  vec3_t r_right = v3_rotate(right, axis, th), r_up = v3_rotate(up, axis, th);
  vec3_t r_back = v3_rotate(back, axis, th);
  vec3_t pivot = v3_add(
      sk->pos,
      v3(0.0f, BAIL_LIE_H + (BAIL_PIVOT_H - BAIL_LIE_H) * (c < 0.0f ? -c : c),
         0.0f));
  mat4_t frame = m4_from_basis(r_right, r_up, r_back,
                               v3_sub(pivot, v3_scale(r_up, BAIL_PIVOT_H)));
  draw_rider(&frame, pose);
}

static void draw_skater(const skater_t *sk, const tricks_t *tr,
                        const rig_t *rig) {
  vec3_t up = sk->up, back = v3_scale(sk->fwd, -1.0f);
  vec3_t right = v3_cross(up, back);
  mat4_t frame = m4_from_basis(right, up, back, sk->pos);
  if (sk->body_flip != 0.0f && !skater_bailing(sk)) {
    /* A body flip: rider and board turn about the axle axis (+ = nose
     * up), pivoting BODY_FLIP_PIVOT above the board. */
    mat4_t m = m4_translate(v3(0.0f, BODY_FLIP_PIVOT, 0.0f));
    mat4_t r = m4_rotate_x(sk->body_flip);
    m = m4_mul(&m, &r);
    r = m4_translate(v3(0.0f, -BODY_FLIP_PIVOT, 0.0f));
    m = m4_mul(&m, &r);
    frame = m4_mul(&frame, &m);
  }
  rig_out_t *const pose = &s_pose;
  rig_build(rig, &k_characters[s.ch].body, pose);
  if (skater_bailing(sk)) {
    draw_bail(sk, pose);
    return;
  }
  board_pose_t p = tricks_board_pose(tr);
  mat4_t board = m4_mul(&frame, &pose->board);
  if (p.flip != 0.0f || p.spin != 0.0f || p.pitch != 0.0f ||
      p.lift != 0.0f) {
    /* T(pivot + lift) * pitch * spin * flip * T(-pivot) */
    mat4_t m = m4_translate(v3(0.0f, RIG_BOARD_PIVOT + p.lift, 0.0f));
    mat4_t r = m4_rotate_x(p.pitch);
    m = m4_mul(&m, &r);
    r = m4_rotate_y(2.0f * M_PI_F * p.spin);
    m = m4_mul(&m, &r);
    r = m4_rotate_z(2.0f * M_PI_F * p.flip);
    m = m4_mul(&m, &r);
    r = m4_translate(v3(0.0f, -RIG_BOARD_PIVOT, 0.0f));
    m = m4_mul(&m, &r);
    board = m4_mul(&board, &m);
  }
  draw_casting(&mesh_board, &board);
  mat4_t body = m4_rotate_z(sk->lean * LEAN_ANGLE);
  body = m4_mul(&frame, &body);
  if (p.tuck != 0.0f) {
    mat4_t t = m4_translate(v3(0.0f, p.tuck, 0.0f));
    body = m4_mul(&body, &t);
  }
  draw_rider(&body, pose);
}

/* Character select: the rider on a board, turning, standing at `at`. */
static void draw_preview(vec3_t at) {
  rig_build(&s.rig, &k_characters[s.ch].body, &s_pose);
  float a = (float)(s.ticks - s.ch_t0) * (PREVIEW_SPIN * TICK_DT);
  mat4_t frame = m4_translate(at);
  mat4_t r = m4_rotate_y(a);
  frame = m4_mul(&frame, &r);
  mat4_t board = m4_mul(&frame, &s_pose.board);
  r_draw(&mesh_board, &board);
  draw_rider(&frame, &s_pose);
}


/* ---------------------------------------------------------------- render */

/* Draw distance where the camera is: the zone it's in (blended over the
 * zone's `blend` m outside it, and above its `below`: that only down in
 * a hole), else the level's default. */
static void zone_fog(const level_t *lv, vec3_t eye, float *fog0,
                     float *fog1) {
  *fog0 = lv->fog0;
  *fog1 = lv->fog1;
  const bool in_hole = eye.y < 0.0f && park_in_hole(eye);
  for (int i = 0; i < lv->n_zones; i++) {
    const lvl_zone_t *z = &lv->zones[i];
    float dx = eye.x < z->x0 ? z->x0 - eye.x : eye.x > z->x1 ? eye.x - z->x1 : 0.0f;
    float dz = eye.z < z->z0 ? z->z0 - eye.z : eye.z > z->z1 ? eye.z - z->z1 : 0.0f;
    float d = dx > dz ? dx : dz;
    if (z->below < ZONE_ANY_Y) { /* down in a hole only (the rows
                                      * that go with it: pvs_row's deep) */
      if (!in_hole) continue;
      const float dy = eye.y - z->below;
      if (dy > d) d = dy;
    }
    if (d >= z->blend) continue;
    float t = d > 0.0f ? 1.0f - d / z->blend : 1.0f;
    *fog0 += (z->fog0 - *fog0) * t;
    *fog1 += (z->fog1 - *fog1) * t;
  }
}

/* The light on the rider at p (of the sun's): 1 above the ground and in
 * the pits; in a tunnel, the openings' (level.h lvl_glow_t) as the
 * tunnel's walls are baked (tools/gen-level.py under_light), held at
 * UNDER_RIDER_MIN or more so the rider stays readable. */
static float under_light(const level_t *lv, vec3_t p) {
  if (!park_underground(p)) return 1.0f;
  p.y += 0.8f; /* the body's middle */
  float k = s.night ? 0.5f * UNDER_AMB : UNDER_AMB;
  for (int i = 0; i < lv->n_glows; i++) {
    const lvl_glow_t *g = &lv->glows[i];
    const float dx = g->x - p.x, dy = g->y - p.y, dz = g->z - p.z;
    const float q = (dx * dx + dy * dy + dz * dz) / (g->range * g->range);
    k += (s.night ? g->night : g->day) / (1.0f + q);
  }
  return k < UNDER_RIDER_MIN ? UNDER_RIDER_MIN : k > 1.0f ? 1.0f : k;
}

/* Markers further than this aren't drawn: about a pixel across there (0.5
 * m), and they're not in the visibility tables, so they'd be queued (16
 * triangles each) through walls and from across the city. */
#define MARKER_DRAW_DIST 48.0f
static void draw_markers(const level_t *lv, vec3_t eye) {
  float spin = (float)s.ticks * (1.5f * TICK_DT);
  mat4_t rot = m4_rotate_y(spin);
  for (int i = 0; i < lv->n_challenges; i++) {
    const lvl_challenge_t *ch = &lv->challenges[i];
    if (s.chal.active >= 0 && s.chal.active != i) continue;
    const float dx = ch->mx - eye.x, dz = ch->mz - eye.z;
    if (dx * dx + dz * dz > MARKER_DRAW_DIST * MARKER_DRAW_DIST) continue;
    bool done = i < SAVE_CHALLENGES && (s.save.done >> i & 1u);
    mat4_t m = m4_translate(v3(ch->mx, ch->my, ch->mz));
    m = m4_mul(&m, &rot);
    r_draw(done ? &mesh_marker_done : &mesh_marker_open, &m);
  }
}

/* Signpost labels this frame: the nearest few signs in view, each written
 * over its board unless the scene in front of the anchor hides it
 * (decided in the band holding the anchor; bands run top to bottom). */
#define SIGN_LABEL_DIST 28.0f
#define MAX_SIGN_LABELS 4
static struct {
  const char *text;
  int x, y;  /* anchor: the label's top centre */
  float iw;
  int8_t shown; /* -1: not decided yet, 0: hidden, 1: drawn */
} s_labels[MAX_SIGN_LABELS];
static int s_n_labels;

static void find_sign_labels(const level_t *lv, vec3_t eye) {
  s_n_labels = 0;
  for (int i = 0; i < lv->n_signs && s_n_labels < MAX_SIGN_LABELS; i++) {
    const lvl_sign_t *sg = &lv->signs[i];
    float dx = sg->x - eye.x, dz = sg->z - eye.z;
    if (dx * dx + dz * dz > SIGN_LABEL_DIST * SIGN_LABEL_DIST) continue;
    float sx, sy, iw;
    if (!r_project(v3(sg->x, sg->y, sg->z), &sx, &sy, &iw)) continue;
    if (sx < 0.0f || sx >= (float)FB_W || sy < 0.0f || sy >= (float)FB_H)
      continue;
    s_labels[s_n_labels].text = sg->text;
    s_labels[s_n_labels].x = (int)sx;
    s_labels[s_n_labels].y = (int)sy;
    s_labels[s_n_labels].iw = iw;
    s_labels[s_n_labels].shown = -1;
    s_n_labels++;
  }
}

/* Asleep: where "ZZZ" goes this frame (over the rider's head), if in
 * view. */
static struct {
  bool on;
  int x, y;
} s_zzz;

static void find_zzz(const skater_t *sk) {
  float sx, sy, iw;
  s_zzz.on = skater_asleep(sk) &&
             r_project(v3_add(sk->pos, v3(0.0f, 2.0f, 0.0f)), &sx, &sy, &iw) &&
             sx >= 0.0f && sx < (float)FB_W && sy >= 0.0f && sy < (float)FB_H;
  if (s_zzz.on) {
    s_zzz.x = (int)sx;
    s_zzz.y = (int)sy;
  }
}

static void draw_sign_labels(const surface_t *sf) {
  for (int i = 0; i < s_n_labels; i++) {
    if (s_labels[i].shown < 0) {
      if (s_labels[i].y < sf->y0 || s_labels[i].y >= sf->y0 + sf->h) continue;
      s_labels[i].shown =
          !r_band_hidden(sf, s_labels[i].x, s_labels[i].y, s_labels[i].iw);
    }
    if (!s_labels[i].shown) continue;
    int w = text_width(s_labels[i].text);
    int x = s_labels[i].x - w / 2, y = s_labels[i].y - 7;
    if (x < 3) x = 3;
    if (x > FB_W - 3 - w) x = FB_W - 3 - w;
    fill_rect(sf, x - 2, y - 2, w + 4, TEXT_GLYPH_H + 4, RGB565(24, 64, 40));
    text_draw(sf, x, y, s_labels[i].text, RGB565(240, 240, 230));
  }
}

/* The night's camera light and sky (tuning.h NIGHT_*): moonlit ambient,
 * and lamp light from above for what's lit at run time (the rider,
 * props: their share of it is r_set_light_vis); a dark sky, no sun. */
static void night_camera(r_camera_t *cam) {
  cam->light_dir = v3(0.15f, -1.0f, 0.2f);
  cam->ambient = NIGHT_AMBIENT;
  const float amb[3] = {NIGHT_AMB_R, NIGHT_AMB_G, NIGHT_AMB_B};
  const float lamp[3] = {LAMP_R, LAMP_G, LAMP_B};
  for (int c = 0; c < 3; c++) {
    cam->amb_rgb[c] = amb[c];
    cam->sun_rgb[c] = lamp[c] * LAMP_K / (1.0f - NIGHT_AMBIENT);
  }
  cam->sky = RGB565_OF(NIGHT_SKY_HORIZON_RGB);
  cam->sky_top = RGB565_OF(NIGHT_SKY_TOP_RGB);
  cam->sun_disc = cam->sky_top;
  cam->sun_glow = cam->sky_top;
  cam->sun_disc_px = 0.0f;
  cam->sun_glow_px = 0.0f;
  cam->sun_haze = cam->sky;
  cam->sun_haze_k = 0.0f;
  cam->puddle_water = RGB565_OF(NIGHT_PUDDLE_WATER_RGB);
}

/* The street lamps' light at p (lvl_lamp_t: each in LAMP_RANGE, (1 -
 * (d / LAMP_RANGE)^2)^2), at most 1: how lit the rider is at night. */
static float lamp_share(const level_t *lv, vec3_t p) {
  float share = 0.0f;
  const float r2 = LAMP_RANGE * LAMP_RANGE;
  for (int i = 0; i < lv->n_lamps; i++) {
    const float dx = lv->lamps[i].x - p.x, dy = LAMP_H - p.y,
                dz = lv->lamps[i].z - p.z;
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 >= r2) continue;
    const float w = 1.0f - d2 / r2;
    share += w * w;
  }
  return share < 1.0f ? share : 1.0f;
}

void game_sun_camera(r_camera_t *cam) {
  cam->light_dir = v3(SUN_DIR_X, SUN_DIR_Y, SUN_DIR_Z); /* low, west */
  cam->ambient = SUN_AMBIENT;
  const float amb[3] = {SUN_AMB_R, SUN_AMB_G, SUN_AMB_B};
  const float sun[3] = {SUN_LIGHT_R, SUN_LIGHT_G, SUN_LIGHT_B};
  for (int c = 0; c < 3; c++) {
    cam->amb_rgb[c] = amb[c];
    cam->sun_rgb[c] = sun[c];
  }
  cam->sky = SKY;
  cam->sky_top = RGB565_OF(SKY_TOP_RGB);
  cam->sun_disc = RGB565_OF(SUN_DISC_RGB);
  cam->sun_glow = RGB565_OF(SUN_GLOW_RGB);
  cam->sun_disc_px = SUN_DISC_PX;
  cam->sun_glow_px = SUN_GLOW_PX;
  cam->sun_haze = RGB565_OF(SUN_HAZE_RGB);
  cam->sun_haze_k = SUN_HAZE_K;
  cam->puddle_water = RGB565_OF(PUDDLE_WATER_RGB);
}

static void render_scene(void) {
  r_camera_t cam = {0};
  bool skater = true;
  vec3_t preview_at = v3(0.0f, 0.0f, 0.0f);
  if (s.state == ST_CHARS) {
    /* In the skatepark, the rider in front, the park behind. */
    int sp_i = level_spawn(s.lv, PREVIEW_SPAWN);
    const lvl_spawn_t *sp = &s.lv->spawns[sp_i < 0 ? 0 : sp_i];
    const float yaw = sp->yaw + PREVIEW_ANGLE;
    preview_at = v3(sp->x, sp->y, sp->z);
    cam.eye = v3(sp->x - PREVIEW_DIST * m_sinf(yaw), sp->y + PREVIEW_EYE_H,
                 sp->z - PREVIEW_DIST * m_cosf(yaw));
    cam.target = v3(sp->x, sp->y + PREVIEW_LOOK_H, sp->z);
    skater = false;
  } else if (s.state == ST_FLY) {
    cam.eye = s.fly_eye;
    cam.target = s.fly_look;
  } else if (s.state == ST_TITLE ||
             (s.state == ST_MENU && s.menu != MENU_PAUSE &&
              s.menu != MENU_TRAVEL && s.list_parent == MENU_TITLE) ||
             (s.state == ST_CARD && s.card_back == ST_MENU &&
              s.list_parent == MENU_TITLE)) {
    /* Title: circling the first spawn. */
    const lvl_spawn_t *sp = &s.lv->spawns[0];
    float a = (float)s.ticks * (TITLE_ORBIT_RATE * TICK_DT);
    cam.target = v3(sp->x, sp->y + 1.5f, sp->z);
    cam.eye = v3(sp->x + TITLE_ORBIT_R * m_sinf(a), sp->y + TITLE_ORBIT_H,
                 sp->z + TITLE_ORBIT_R * m_cosf(a));
    skater = false;
  } else {
    cam.eye = s.cam.eye;
    cam.target = s.cam.focus;
    if (s.cam.up.y != 1.0f) cam.up = s.cam.up; /* rolled */
    if (s.state == ST_PLAY) { /* ALI STRIKE's impact shakes it */
      const vec3_t d = strike_shake(s.ticks);
      cam.eye = v3_add(cam.eye, d);
      cam.target = v3_add(cam.target, d);
    }
  }
  zone_fog(s.lv, cam.eye, &cam.fog_start, &cam.fog_end);
  cam.fog_start *= s.reach;
  cam.fog_end *= s.reach;
  cam.fovy_deg = CAM_FOVY_DEG;
  /* a skyline behind: the fog stops short and its end dithers out onto
   * it (the pattern moving with the camcorder's grain) */
  cam.fog_gap = s.lv->n_skylines ? SKY_FOG_GAP : 0.0f;
  cam.dither_phase =
      s.camcorder ? (uint8_t)((s.ticks / TICKS_PER_FRAME) * 7u & 15u) : 0;
  cam.near = CAM_NEAR;
  if (s.night) night_camera(&cam);
  else game_sun_camera(&cam);
  if (park_underground(cam.eye)) {
    /* in a tunnel: a short, dark fog (the sky shows only through the
     * mouths), no haze */
    cam.fog_start = UNDER_FOG_START * s.reach;
    cam.fog_end = UNDER_FOG_END * s.reach;
    cam.sky = s.night ? UNDER_FOG_NIGHT : UNDER_FOG_DAY;
    cam.sun_haze_k = 0.0f;
    cam.fog_gap = 0.0f;
  }
  cam.tex_far = s_textures ? TEX_FAR * s_tex_far_k * s.reach : 0.0f;
  cam.tex_lod_bias = s_lod_bias;
  cam.tex_dither = s_lod_dither;
  /* Shadow overlays: all the way at full reach, none from SHADOW_REACH0
   * of it down (a heavy scene sheds them first). */
  {
    float k = (s.reach - SHADOW_REACH0) / (1.0f - SHADOW_REACH0);
    cam.shade_far = SHADOW_DIST * (k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k);
    if (s.night) cam.shade_far = 0.0f; /* no sun: no shadows */
  }
  s_last_fog_end = cam.fog_end;
  r_begin(&cam);
  skyline_frame(s.lv, &cam, s.night);
  /* by day all is in the sun but what says otherwise; at night nothing
   * is lit by the lamps but what's near them */
  r_set_light_vis(s.night ? 0.0f : 1.0f);
  draw_level(s.lv, cam.eye, s.reach * s_lod_k, cam.shade_far);
  draw_contacts(s.lv, cam.eye, cam.fog_end);
  draw_decals(s.lv, cam.eye, cam.fog_end);
  if (!s.night) {
    draw_shadow_decals(s.lv, cam.eye, cam.fog_end);
    draw_shafts(s.lv, cam.eye);
    draw_flares();
  }
  s_n_labels = 0;
  s_zzz.on = false;
  if (s.state == ST_PLAY) {
    find_sign_labels(s.lv, cam.eye);
    find_zzz(&s.sk);
  }
  if (s.state != ST_CHARS) draw_markers(s.lv, cam.eye);
  if (skater) {
    strike_draw(&s_pose);
    rider_shadow_begin(&s.sk);
    /* in a tunnel: lit by its openings, nearly flat (UNDER_RIDER_SUN of
     * the sun's shading left), not by the sun */
    const float dim = under_light(s.lv, s.sk.pos);
    const float ka = dim * UNDER_RIDER_AMB, ks = dim * UNDER_RIDER_SUN;
    if (dim != 1.0f) r_scale_light(ka, ks);
    draw_skater(&s.sk, &s.tricks, &s.rig);
    if (dim != 1.0f) r_scale_light(1.0f / ka, 1.0f / ks);
    rider_shadow_end();
  }
  if (s.state == ST_CHARS) {
    if (s.night) r_set_light_vis(0.8f); /* the rider on show: lit */
    draw_preview(preview_at);
  }
}

/* Writes v as decimal into buf; returns the end. */
static char *put_uint(char *buf, uint32_t v) {
  char tmp[10];
  int n = 0;
  do {
    tmp[n++] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  while (n) *buf++ = tmp[--n];
  return buf;
}

static char *put_str(char *buf, const char *str) {
  while (*str) *buf++ = *str++;
  return buf;
}

/* us written as ms with one decimal. */
static char *put_ms(char *buf, uint32_t us) {
  uint32_t tenths = (us + 50) / 100; /* 0.1 ms units */
  buf = put_uint(buf, tenths / 10);
  *buf++ = '.';
  return put_uint(buf, tenths % 10);
}

/* Right-aligned in `width` characters. */
static char *put_uint_w(char *buf, uint32_t v, int width) {
  char tmp[12];
  char *e = put_uint(tmp, v);
  for (int n = (int)(e - tmp); n < width; n++) *buf++ = ' ';
  for (char *q = tmp; q < e; q++) *buf++ = *q;
  return buf;
}

static char *put_ms_w(char *buf, uint32_t us, int width) {
  char tmp[16];
  char *e = put_ms(tmp, us);
  for (int n = (int)(e - tmp); n < width; n++) *buf++ = ' ';
  for (char *q = tmp; q < e; q++) *buf++ = *q;
  return buf;
}

/* Debug readout, top left:
 *   FRAME 8.3 MS        updates + render + display push (average)
 *   REN 5.2 PUSH 3.1    the same split: everything but the push / the push
 *   UP 1 XF 4 RA 9      by stage (perf.h): update, transform/clip, raster,
 *   DE 0 FX 4 HU 0      decals, camcorder filter, HUD (ms, averages)
 *   SPD 6.2 M/S AIR     skater speed, GND (grounded) or AIR, FAKIE if
 *                       rolling tail first
 *   RE ON 6.2/8.0 +0.6  re-entry helper for the last air off a vertical
 *                       lip (OFF: aired out), speed / the auto-pump's top
 *                       speed, m/s the last re-entry landing pumped
 *   KEYS LK28 STK 8     keys held now: arrows L U D R, OK as K, number
 *                       keys as digits; the trick stick (0 = neutral). To
 *                       check the calculator reads several keys at once.
 *   173 TRI BAND 15     triangles drawn, band height in rows
 *   RAM 30/149 KB       static RAM / the app's RAM window (calculator only) */
static void draw_debug(const surface_t *sf) {
  enum { LINES = 9 };
  char text[LINES][32], *p;
  const uint32_t total = perf_avg_total(), push = perf_avg(PS_PUSH);
  p = put_str(text[0], "FRAME ");
  p = put_ms(p, total);
  p = put_str(p, " MS");
  *p = '\0';
  p = put_str(text[1], "REN ");
  p = put_ms(p, total > push ? total - push : 0);
  p = put_str(p, " PUSH ");
  p = put_ms(p, push);
  *p = '\0';
  for (int line = 0; line < 2; line++) {
    p = text[7 + line];
    for (int k = 0; k < 3; k++) {
      const int st = line * 3 + k;
      if (k) *p++ = ' ';
      p = put_str(p, k_perf_short[st]);
      *p++ = ' ';
      p = put_ms(p, perf_avg(st));
    }
    *p = '\0';
  }
  uint32_t tenths = (uint32_t)(skater_speed(&s.sk) * 10.0f + 0.5f);
  p = put_str(text[2], "SPD ");
  p = put_uint(p, tenths / 10);
  *p++ = '.';
  p = put_uint(p, tenths % 10);
  p = put_str(p, skater_bailing(&s.sk) ? " M/S BAIL"
                 : s.sk.grind >= 0     ? " M/S GRIND"
                 : s.sk.grounded       ? " M/S GND"
                                       : " M/S AIR");
  if (s.sk.fakie) p = put_str(p, " FAKIE");
  *p = '\0';
  p = put_str(text[3], s.sk.reentry ? "RE ON " : "RE OFF ");
  p = put_uint(p, tenths / 10);
  *p++ = '.';
  p = put_uint(p, tenths % 10);
  *p++ = '/';
  uint32_t top = (uint32_t)(PUMP_TOP_SPEED * 10.0f + 0.5f);
  p = put_uint(p, top / 10);
  *p++ = '.';
  p = put_uint(p, top % 10);
  float g = s.sk.pump_gain;
  uint32_t gain = (uint32_t)((g < 0.0f ? -g : g) * 10.0f + 0.5f);
  p = put_str(p, g < 0.0f ? " -" : " +");
  p = put_uint(p, gain / 10);
  *p++ = '.';
  p = put_uint(p, gain % 10);
  *p = '\0';
  p = put_str(text[4], "KEYS ");
  static const struct {
    buttons_t b;
    char c;
  } k_keys[] = {{BTN_LEFT, 'L'}, {BTN_UP, 'U'}, {BTN_DOWN, 'D'},
                {BTN_RIGHT, 'R'}, {BTN_OK, 'K'}};
  for (unsigned i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
    if (s.prev & k_keys[i].b) *p++ = k_keys[i].c;
  for (int d = 0; d <= 9; d++)
    if (s.prev & BTN_NUM(d)) *p++ = (char)('0' + d);
  p = put_str(p, " STK ");
  p = put_uint(p, s.tricks.flick.stick);
  *p = '\0';
  p = put_uint(text[5], r_stats()->tris_drawn);
  p = put_str(p, " TRI BAND ");
  p = put_uint(p, (uint32_t)s.band_h);
  if (s.reach < 1.0f) { /* adaptive draw distance pulled in */
    p = put_str(p, " DIST ");
    p = put_uint(p, (uint32_t)(s.reach * 100.0f + 0.5f));
    *p++ = '%';
  }
  *p = '\0';
  uint32_t ram_static, ram_window;
  platform_ram_info(&ram_static, &ram_window);
  int lines = 6;
  if (ram_window) {
    p = put_str(text[6], "RAM ");
    p = put_uint(p, (ram_static + 1023) / 1024);
    *p++ = '/';
    p = put_uint(p, ram_window / 1024);
    p = put_str(p, " KB");
    *p = '\0';
    lines = 7;
  }
  /* The stage lines go under the first two. */
  const char *order[LINES] = {text[0], text[1], text[7], text[8], text[2],
                              text[3], text[4], text[5], text[6]};
  lines += 2;

  int w = 0;
  for (int i = 0; i < lines; i++) {
    int wi = text_width(order[i]);
    if (wi > w) w = wi;
  }
  const int pitch = TEXT_GLYPH_H + 2;
  fill_rect(sf, 0, 0, w + 4, lines * pitch + 2, RGB565(16, 20, 28));
  static const color_t colors[LINES] = {
      RGB565(255, 255, 255), RGB565(200, 210, 230), RGB565(200, 210, 230),
      RGB565(200, 210, 230), RGB565(120, 220, 255), RGB565(255, 190, 120),
      RGB565(230, 170, 255), RGB565(255, 230, 120), RGB565(150, 230, 160)};
  for (int i = 0; i < lines; i++)
    text_draw(sf, 2, 2 + i * pitch, order[i], colors[i]);
}

/* Text with a dark drop shadow, readable over the park. */
static void shadow_text(const surface_t *sf, int x, int y, const char *str,
                        color_t color) {
  text_draw(sf, x + 1, y + 1, str, RGB565(16, 20, 28));
  text_draw(sf, x, y, str, color);
}

static void centred_text(const surface_t *sf, int y, const char *str,
                         color_t color) {
  shadow_text(sf, (FB_W - text_width(str)) / 2, y, str, color);
}

/* "NAME 1.2S": a held trick and for how long. */
static char *put_held(char *p, int id, float t) {
  uint32_t tenths = (uint32_t)(t * 10.0f);
  p = put_str(p, k_tricks[id].name);
  *p++ = ' ';
  p = put_uint(p, tenths / 10);
  *p++ = '.';
  p = put_uint(p, tenths % 10);
  return put_str(p, "S");
}

/* Balance meter (grinds, manuals), low in the middle: a bar with a centre
 * mark and a marker at the balance, green near the centre, amber, then
 * red toward the ends. */
#define METER_W 61
#define METER_Y (FB_H - 14)
static void draw_meter(const surface_t *sf, float x) {
  const int x0 = (FB_W - METER_W) / 2;
  fill_rect(sf, x0 - 1, METER_Y - 1, METER_W + 2, 5, RGB565(16, 20, 28));
  fill_rect(sf, x0, METER_Y, METER_W, 3, RGB565(90, 96, 110));
  fill_rect(sf, x0 + METER_W / 2, METER_Y - 2, 1, 7, RGB565(230, 230, 230));
  float ax = x < 0.0f ? -x : x;
  color_t c = ax < 0.5f   ? RGB565(120, 240, 140)
              : ax < 0.8f ? RGB565(255, 210, 90)
                          : RGB565(255, 110, 100);
  int mx = x0 + METER_W / 2 + (int)(x * (float)(METER_W / 2) +
                                    (x < 0.0f ? -0.5f : 0.5f));
  fill_rect(sf, mx - 1, METER_Y - 3, 3, 9, RGB565(16, 20, 28));
  fill_rect(sf, mx, METER_Y - 2, 1, 7, c);
}

/* Trick HUD: total score top right (once there is one), and below the
 * middle of the sky the combo in progress (or just finished):
 *   KICKFLIP + 50-50          its tricks, in order (FAKIE if it started
 *                             fakie)
 *   400 X2                    while it's open: their sum x their number
 *   50-50 1.2S                a grab, grind or manual being held, and for
 *                             how long (with the balance meter for the
 *                             last two, at the bottom)
 *   CLEAN +800                finished: quality and points (SKETCHY
 *                             halves)
 *   BAIL                      lost to a bail: no points */
#define HUD_POPUP_Y 30
static void draw_hud(const surface_t *sf) {
  const tricks_t *tr = &s.tricks;
  const skater_t *sk = &s.sk;
  char buf[96], *p;
  if (tr->total) {
    p = put_str(buf, "SCORE ");
    p = put_uint(p, tr->total);
    *p = '\0';
    shadow_text(sf, FB_W - text_width(buf) - 3, 2, buf,
                RGB565(255, 255, 255));
  }
  if (sk->grind >= 0 || (sk->manual && sk->grounded)) draw_meter(sf, sk->bal.x);
  if (sk->pump_popup_t > 0.0f) /* a well-timed pump, under the combo */
    centred_text(sf, HUD_POPUP_Y + 26,
                 sk->pump_q >= PUMP_PERFECT_Q ? "PERFECT PUMP" : "PUMP!",
                 RGB565(120, 220, 255));
  bool live = tr->combo_open && tr->combo_n;
  if (!live && tr->popup_t <= 0.0f) return;
  bool bail = !live && tr->last_quality == LAND_BAD;
  int y = HUD_POPUP_Y;

  if (tr->combo_n) {
    /* The names, joined; if too wide, only the newest ones that fit. */
    const int max_w = FB_W - 8;
    int first = 0;
    for (;;) {
      p = buf;
      if (tr->combo_fakie) p = put_str(p, "FAKIE ");
      if (first) p = put_str(p, "... ");
      for (int i = first; i < tr->combo_n; i++) {
        if (i > first) p = put_str(p, " + ");
        p = put_str(p, k_tricks[tr->combo[i]].name);
      }
      *p = '\0';
      if (text_width(buf) <= max_w || first == tr->combo_n - 1) break;
      first++;
    }
    centred_text(sf, y, buf, bail ? RGB565(170, 170, 170)
                                  : RGB565(255, 255, 255));
    y += 8;
  }

  if (live) {
    p = put_uint(buf, (uint32_t)(tricks_combo_base(tr) + 0.5f));
    p = put_str(p, " X");
    p = put_uint(p, (uint32_t)tr->combo_n);
    *p = '\0';
    centred_text(sf, y, buf, RGB565(255, 230, 120));
    p = NULL;
    if (tr->grabbing && tr->grab_slot >= 0)
      p = put_held(buf, tr->grab_id, tr->grab_t);
    else if (tr->ride_id >= 0)
      p = put_held(buf, tr->ride_id, tr->ride_t);
    if (p) {
      *p = '\0';
      centred_text(sf, y + 8, buf, RGB565(120, 220, 255));
    }
    return;
  }
  if (bail) {
    centred_text(sf, y, "BAIL", RGB565(255, 110, 100));
    return;
  }
  static const char *const k_quality[] = {"CLEAN +", "SKETCHY +", ""};
  static const color_t k_quality_color[] = {
      RGB565(120, 240, 140), RGB565(255, 210, 90), RGB565(255, 110, 100)};
  p = put_str(buf, k_quality[tr->last_quality]);
  p = put_uint(p, tr->last_award);
  *p = '\0';
  centred_text(sf, y, buf, k_quality_color[tr->last_quality]);
}


/* ------------------------------------------------------ menus and cards */

#define UI_BG RGB565(16, 20, 28)
#define UI_EDGE RGB565(90, 100, 120)
#define UI_TEXT RGB565(235, 235, 235)
#define UI_DIM RGB565(150, 156, 170)
#define UI_HI RGB565(255, 210, 80)
#define UI_GOOD RGB565(120, 240, 140)
#define UI_BAD RGB565(255, 110, 100)

static void panel(const surface_t *sf, int x, int y, int w, int h) {
  fill_rect(sf, x - 1, y - 1, w + 2, h + 2, UI_EDGE);
  fill_rect(sf, x, y, w, h, UI_BG);
}

/* "1:05" */
static char *put_clock(char *p, uint32_t sec) {
  p = put_uint(p, sec / 60);
  *p++ = ':';
  *p++ = (char)('0' + sec % 60 / 10);
  *p++ = (char)('0' + sec % 10);
  return p;
}

/* A menu: a title, then the items (the chosen one marked), in a panel. At
 * most MENU_ROWS show; the list scrolls with the cursor. */
#define MENU_ROWS 11
static void draw_menu(const surface_t *sf) {
  const char *items[SAVE_CHALLENGES];
  int acts[SAVE_CHALLENGES];
  int n = menu_items(items, acts, SAVE_CHALLENGES);
  static const char *const k_titles[] = {"", "PAUSED", "CHALLENGES",
                                         "TRAVEL TO"};
  const char *title = k_titles[s.menu];
  bool list = s.menu == MENU_CHALLENGES;
  int w = text_width(title);
  for (int i = 0; i < n; i++) {
    int wi = text_width(items[i]) + 8 + (list ? 8 : 0);
    if (wi > w) w = wi;
  }
  w += 12;
  int rows = n < MENU_ROWS ? n : MENU_ROWS;
  int first = s.cursor - rows + 1 > 0 ? s.cursor - rows + 1 : 0;
  int h = (title[0] ? 10 : 0) + rows * 8 + 6 + (list ? 16 : 0);
  int x = (FB_W - w) / 2;
  int y = s.menu == MENU_TITLE ? 55 : (FB_H - h) / 2; /* clear of the save line */
  panel(sf, x, y, w, h);
  int ty = y + 4;
  if (title[0]) {
    text_draw(sf, x + (w - text_width(title)) / 2, ty, title, UI_HI);
    ty += 10;
  }
  for (int r = 0; r < rows; r++) {
    int i = first + r;
    bool sel = i == s.cursor;
    if (sel) text_draw(sf, x + 4, ty, ">", UI_HI);
    if (list) {
      bool done = i < SAVE_CHALLENGES && (s.save.done >> i & 1u);
      text_draw(sf, x + 10, ty, done ? "+" : "-", done ? UI_GOOD : UI_DIM);
      text_draw(sf, x + 18, ty, items[i], sel ? UI_HI : UI_TEXT);
    } else {
      text_draw(sf, x + 10, ty, items[i], sel ? UI_HI : UI_TEXT);
    }
    ty += 8;
  }
  if (list && n) {
    /* The chosen challenge: its area, and the best result if done. */
    const lvl_challenge_t *ch = &s.lv->challenges[s.cursor];
    char buf[64], *p = put_str(buf, s.lv->areas[ch->area].name);
    *p = '\0';
    text_draw(sf, x + 6, ty + 2, buf, UI_DIM);
    bool done = s.cursor < SAVE_CHALLENGES && (s.save.done >> s.cursor & 1u);
    p = put_str(buf, done ? "DONE" : "NOT DONE YET");
    if (done && s.save.best[s.cursor]) {
      p = put_str(p, " BEST ");
      p = put_uint(p, s.save.best[s.cursor]);
      p = put_str(p, ch->kind == CH_SCORE || ch->kind == CH_COMBO ? "" : "S LEFT");
    }
    *p = '\0';
    text_draw(sf, x + 6, ty + 10, buf, done ? UI_GOOD : UI_DIM);
  }
}

/* Lines of a card: `color[i]` for each; split on '|' for intros. */
#define CARD_LINES 14
typedef struct {
  char text[CARD_LINES][48];
  color_t color[CARD_LINES];
  int n;
} card_text_t;

static void card_line(card_text_t *c, const char *str, color_t color) {
  if (c->n >= CARD_LINES) return;
  char *p = c->text[c->n];
  int k = 0;
  while (str[k] && str[k] != '|' && k < 47) p[k] = str[k], k++;
  p[k] = '\0';
  c->color[c->n++] = color;
}

static void card_lines(card_text_t *c, const char *str, color_t color) {
  for (;;) {
    card_line(c, str, color);
    while (*str && *str != '|') str++;
    if (!*str) break;
    str++;
  }
}

/* The fly-through's report, in pages (LEFT / RIGHT): the summary; time
 * by stage, averaged over the whole flight and over PERF_WIN frames round
 * the worst one; the PERF_TOP worst frames by stage. Whole ms per frame
 * (the calculator's clock), tenths for averages. */
static void fly_card(card_text_t *c, char *buf) {
  const perf_fly_t *f = perf_fly();
  char *p;
  const uint32_t n = f->frames ? f->frames : 1;
  switch (s.fly_page) {
    case 0: {
      uint32_t ram_static, ram_window;
      card_line(c, "FLY-THROUGH DONE", UI_HI);
      card_line(c, "", UI_TEXT);
      p = put_str(buf, "WORST ");
      p = put_ms(p, f->n_top ? f->top[0].total : 0);
      p = put_str(p, " MS AT FRAME ");
      p = put_uint(p, f->n_top ? f->top[0].frame : 0);
      *p = '\0';
      card_line(c, buf, UI_TEXT);
      p = put_str(buf, "AVERAGE ");
      p = put_ms(p, f->sum_total / n);
      p = put_str(p, " MS, ");
      p = put_uint(p, f->frames);
      p = put_str(p, " FRAMES");
      *p = '\0';
      card_line(c, buf, UI_TEXT);
      p = put_str(buf, "MOST TRIANGLES ");
      p = put_uint(p, f->max_tris);
      *p = '\0';
      card_line(c, buf, UI_TEXT);
      p = put_str(buf, "DRAW DISTANCE DOWN TO ");
      p = put_uint(p, (uint32_t)(s.fly_min_reach * 100.0f + 0.5f));
      *p++ = '%';
      *p = '\0';
      card_line(c, buf, UI_TEXT);
      platform_ram_info(&ram_static, &ram_window);
      p = put_str(buf, "RAM ");
      p = put_uint(p, (ram_static + 1023) / 1024);
      *p++ = '/';
      p = put_uint(p, ram_window / 1024);
      p = put_str(p, " KB");
      *p = '\0';
      card_line(c, buf, UI_TEXT);
      break;
    }
    case 1: {
      card_line(c, "TIME BY STAGE, MS", UI_HI);
      p = put_str(buf, "           ALL  FRAMES ");
      p = put_uint(p, f->win_first);
      *p++ = '-';
      p = put_uint(p, f->win_n ? f->win_first + f->win_n - 1 : f->win_first);
      *p = '\0';
      card_line(c, buf, UI_DIM);
      const uint32_t wn = f->win_n ? f->win_n : 1;
      for (int st = 0; st < PS_N; st++) {
        p = put_str(buf, k_perf_long[st]);
        for (int k = (int)(p - buf); k < 9; k++) *p++ = ' ';
        p = put_ms_w(p, f->sum[st] / n, 6);
        p = put_ms_w(p, f->win_sum[st] / wn, 8);
        p = put_str(p, "     ");
        *p = '\0';
        card_line(c, buf, UI_TEXT);
      }
      p = put_str(buf, "FRAME    ");
      p = put_ms_w(p, f->sum_total / n, 6);
      p = put_ms_w(p, f->win_total / wn, 8);
      p = put_str(p, "     ");
      *p = '\0';
      card_line(c, buf, UI_HI);
      break;
    }
    default: {
      card_line(c, "WORST FRAMES, MS", UI_HI);
      p = put_str(buf, "FRAME TOT");
      for (int st = 0; st < PS_N; st++) {
        *p++ = ' ';
        p = put_str(p, k_perf_short[st]);
      }
      *p = '\0';
      card_line(c, buf, UI_DIM);
      for (int i = 0; i < f->n_top; i++) {
        const perf_rec_t *r = &f->top[i];
        p = put_uint_w(buf, r->frame, 5);
        p = put_uint_w(p, (r->total + 500) / 1000, 4);
        for (int st = 0; st < PS_N; st++)
          p = put_uint_w(p, (r->st[st] + 500u) / 1000u, 3);
        *p = '\0';
        card_line(c, buf, UI_TEXT);
      }
      break;
    }
  }
  card_line(c, "", UI_TEXT);
  p = put_str(buf, "< > PAGE ");
  p = put_uint(p, (uint32_t)s.fly_page + 1);
  *p++ = '/';
  p = put_uint(p, FLY_PAGES);
  p = put_str(p, "   OK DONE");
  *p = '\0';
  card_line(c, buf, UI_GOOD);
}

static void draw_card(const surface_t *sf) {
  static card_text_t c;
  char buf[48], *p;
  c.n = 0;
  const lvl_challenge_t *ch =
      s.card == CARD_FLY ? NULL : &s.lv->challenges[s.card_ch];
  switch (s.card) {
    case CARD_INTRO:
      card_line(&c, "CHALLENGE", UI_DIM);
      card_line(&c, ch->name, UI_HI);
      card_line(&c, "", UI_TEXT);
      card_lines(&c, ch->intro, UI_TEXT);
      p = put_str(buf, "TIME ");
      p = put_clock(p, ch->time_s);
      *p = '\0';
      card_line(&c, buf, UI_DIM);
      card_line(&c, "", UI_TEXT);
      card_line(&c, "OK START   BACK CANCEL", UI_GOOD);
      break;
    case CARD_FAILED:
      card_line(&c, ch->clean && s.chal.time_left > 0.0f ? "BAILED" : "TIME UP",
                UI_BAD);
      card_line(&c, ch->name, UI_HI);
      card_line(&c, "", UI_TEXT);
      card_line(&c, "OK RETRY   BACK SKATE ON", UI_GOOD);
      break;
    case CARD_FLY:
      fly_card(&c, buf);
      break;
  }
  int w = 0;
  for (int i = 0; i < c.n; i++) {
    int wi = text_width(c.text[i]);
    if (wi > w) w = wi;
  }
  w += 12;
  int h = c.n * 8 + 6;
  int x = (FB_W - w) / 2, y = (FB_H - h) / 2;
  panel(sf, x, y, w, h);
  for (int i = 0; i < c.n; i++)
    text_draw(sf, x + (w - text_width(c.text[i])) / 2, y + 4 + i * 8,
              c.text[i], c.color[i]);
}

static void draw_title(const surface_t *sf) {
  /* The name, big, over the city. */
  static const char *const name = "SKATE";
  const int scale = 5;
  int w = text_width(name) * scale;
  int x = (FB_W - w) / 2, y = 14;
  text_draw_scaled(sf, x + 2, y + 2, name, UI_BG, scale);
  text_draw_scaled(sf, x, y, name, UI_HI, scale);
  centred_text(sf, y + 5 * scale + 5, "A SKATEBOARDING GAME", UI_TEXT);
  centred_text(sf, FB_H - 9,
               s.save_locked ? "NEWER VERSION'S SAVE: NOT CHANGED"
                             : platform_save_where(),
               UI_DIM);
  draw_menu(sf);
}

/* A "Z" n pixels square, top left at (x, y) (bigger and clearer than
 * the 3x5 font's, which reads as a 2). */
static void draw_z(const surface_t *sf, int x, int y, int n, color_t c) {
  fill_rect(sf, x, y, n, 1, c);
  fill_rect(sf, x, y + n - 1, n, 1, c);
  for (int i = 1; i < n - 1; i++) fill_rect(sf, x + n - 1 - i, y + i, 1, 1, c);
}

/* Asleep: "ZZZ" drifting up over the rider, growing, and how to wake. */
static void draw_sleep(const surface_t *sf) {
  if (s_zzz.on) {
    const int k = (int)(s.ticks / 12u % 3u); /* they climb a step at a time */
    for (int i = 0; i < 3; i++) {
      const int j = (i + k) % 3, n = 4 + j;
      const int x = s_zzz.x - 5 + j * 5, y = s_zzz.y - j * 7;
      draw_z(sf, x + 1, y + 1, n, UI_BG);
      draw_z(sf, x, y, n, RGB565(240, 240, 255));
    }
  }
  centred_text(sf, FB_H - 20, "ASLEEP! MASH OK TO WAKE UP", UI_HI);
}

/* CRASHOUT: a banner right across the screen. */
static void draw_crashout(const surface_t *sf) {
  static const char *const word = "CRASHOUT";
  const int scale = 4;
  int w = text_width(word) * scale, h = 5 * scale;
  int y = 8; /* at the top, clear of the rider (the middle) */
  fill_rect(sf, 0, y - 5, FB_W, h + 10, RGB565(20, 12, 14));
  fill_rect(sf, 0, y - 5, FB_W, 1, RGB565(230, 40, 30));
  fill_rect(sf, 0, y + h + 4, FB_W, 1, RGB565(230, 40, 30));
  int x = (FB_W - w) / 2 + (s.ticks / 2u % 2u ? 1 : -1); /* shaking */
  text_draw_scaled(sf, x + 2, y + 2, word, RGB565(90, 10, 10), scale);
  text_draw_scaled(sf, x, y, word, RGB565(255, 60, 40), scale);
}

/* ALI STRIKE: the words big across the top, flashing, on a banner. */
static void draw_ali_strike(const surface_t *sf) {
  static const char *const word = "ALI STRIKE";
  const int scale = 3;
  const int w = text_width(word) * scale, h = 5 * scale, y = 12;
  static const color_t flash[4] = {RGB565(255, 230, 60), RGB565(255, 80, 40),
                                   RGB565(255, 255, 255), RGB565(255, 80, 40)};
  const color_t c = flash[s.ticks / 4u % 4u];
  fill_rect(sf, 0, y - 4, FB_W, h + 8, RGB565(16, 20, 28));
  fill_rect(sf, 0, y - 4, FB_W, 1, c);
  fill_rect(sf, 0, y + h + 3, FB_W, 1, c);
  const int x = (FB_W - w) / 2;
  text_draw_scaled(sf, x + 2, y + 2, word, RGB565(110, 20, 20), scale);
  text_draw_scaled(sf, x, y, word, c, scale);
}

/* AURA: the word, big, glowing, across the top (its colour pulses). */
static void draw_aura(const surface_t *sf) {
  static const char *const word = "AURA";
  const int scale = 6;
  const int w = text_width(word) * scale, x = (FB_W - w) / 2, y = 10;
  static const color_t glow[4] = {RGB565(190, 120, 255), RGB565(230, 160, 255),
                                  RGB565(255, 220, 120), RGB565(230, 160, 255)};
  const color_t c = glow[s.ticks / 8u % 4u];
  for (int d = 0; d < 4; d++) /* a soft outline: the glow */
    text_draw_scaled(sf, x + (d & 1 ? 2 : -2), y + (d & 2 ? 2 : -2), word,
                     RGB565(70, 30, 110), scale);
  text_draw_scaled(sf, x, y, word, c, scale);
}

/* Character select: the name big at the top with arrows either side,
 * which one of how many, its quirk (or QUIRKS OFF), the keys. */
static void draw_chars(const surface_t *sf) {
  const character_t *c = &k_characters[s.ch];
  centred_text(sf, 4, "CHOOSE YOUR SKATER", UI_TEXT);
  const int scale = 3;
  int w = text_width(c->name) * scale;
  int x = (FB_W - w) / 2, y = 13;
  text_draw_scaled(sf, x + 1, y + 1, c->name, UI_BG, scale);
  text_draw_scaled(sf, x, y, c->name, UI_HI, scale);
  shadow_text(sf, 6, y + 5, "<", UI_HI);
  shadow_text(sf, FB_W - 6 - text_width(">"), y + 5, ">", UI_HI);
  char buf[32], *p = put_uint(buf, (uint32_t)s.ch + 1);
  *p++ = '/';
  p = put_uint(p, CHARACTER_COUNT);
  *p = '\0';
  centred_text(sf, y + 5 * scale + 3, buf, UI_DIM);
  if (s.quirks)
    centred_text(sf, FB_H - 29, c->quirk, UI_BAD);
  centred_text(sf, FB_H - 19,
               s.quirks ? "UP/DOWN: QUIRKS ON" : "UP/DOWN: QUIRKS OFF",
               s.quirks ? UI_TEXT : UI_DIM);
  centred_text(sf, FB_H - 9, "LEFT/RIGHT  OK: CHOOSE  BACK: CANCEL", UI_DIM);
}

/* Challenge in progress: name, clock and progress, top left. */
static void draw_challenge_hud(const surface_t *sf) {
  const lvl_challenge_t *ch = &s.lv->challenges[s.chal.active];
  char buf[48], *p;
  p = put_clock(buf, (uint32_t)(s.chal.time_left + 0.999f));
  *p++ = ' ';
  p = put_str(p, ch->name);
  *p = '\0';
  color_t clock = s.chal.time_left < 10.0f ? UI_BAD : UI_TEXT;
  shadow_text(sf, 3, 2, buf, clock);
  p = NULL;
  if (ch->kind == CH_SCORE) {
    p = put_uint(buf, s.chal.result);
    *p++ = '/';
    p = put_uint(p, ch->target);
  } else if (ch->kind == CH_COMBO) {
    p = put_str(buf, "BEST ");
    p = put_uint(p, s.chal.result);
    *p++ = '/';
    p = put_uint(p, ch->target);
  }
  if (p) {
    *p = '\0';
    shadow_text(sf, 3, 9, buf, UI_HI);
  }
}

/* "CHALLENGE COMPLETE!" over the play, for BANNER_TIME. */
static void draw_banner(const surface_t *sf) {
  const lvl_challenge_t *ch = &s.lv->challenges[s.banner_ch];
  char buf[48], *p = put_uint(buf, s.banner_result);
  p = put_str(p, ch->kind == CH_SCORE || ch->kind == CH_COMBO ? " POINTS"
                                                              : " S TO SPARE");
  *p = '\0';
  int w = text_width("CHALLENGE COMPLETE!");
  if (text_width(ch->name) > w) w = text_width(ch->name);
  w += 12;
  int x = (FB_W - w) / 2, y = FB_H - 36;
  panel(sf, x, y, w, 28);
  text_draw(sf, x + (w - text_width("CHALLENGE COMPLETE!")) / 2, y + 4,
            "CHALLENGE COMPLETE!", UI_GOOD);
  text_draw(sf, x + (w - text_width(ch->name)) / 2, y + 12, ch->name, UI_HI);
  text_draw(sf, x + (w - text_width(buf)) / 2, y + 20, buf, UI_TEXT);
}

/* In a challenge marker (free skate): its name and how to start it, top
 * left. */
static void draw_marker_banner(const surface_t *sf) {
  static const char *const how = "STOP HERE OR PAUSE TO START";
  const char *name = s.lv->challenges[s.marker_in].name;
  int w = text_width(how);
  if (text_width(name) > w) w = text_width(name);
  panel(sf, 3, 3, w + 6, 16);
  text_draw(sf, 6, 5, name, UI_HI);
  text_draw(sf, 6, 12, how, UI_TEXT);
}

static void draw_gap_popup(const surface_t *sf) {
  if (s.chal.gap_popup_t <= 0.0f || s.chal.last_gap < 0) return;
  const char *name = s.lv->gaps[s.chal.last_gap].name;
  char buf[48], *p = put_str(buf, name);
  /* "BIG JUMP GAP!", but "MEGA GAP!", not "MEGA GAP GAP!" */
  int len = (int)(p - buf);
  bool has_gap = len >= 3 && p[-3] == 'G' && p[-2] == 'A' && p[-1] == 'P';
  p = put_str(p, has_gap ? "!" : " GAP!");
  *p = '\0';
  centred_text(sf, HUD_POPUP_Y - 9, buf, UI_GOOD);
}

/* Camcorder HUD: a blinking red dot and REC bottom left (STBY while
 * paused), the tape's timecode H:MM:SS:FF bottom right (frames at 30). */
static void draw_rec(const surface_t *sf) {
  const int y = FB_H - 9;
  if (s.state == ST_PLAY) {
    if (s.rec_ticks % TICK_HZ < TICK_HZ / 2) {
      fill_rect(sf, 4, y, 5, 5, RGB565(16, 20, 28));
      fill_rect(sf, 3, y - 1, 5, 5, RGB565(240, 40, 30));
    }
    shadow_text(sf, 11, y, "REC", RGB565(255, 255, 255));
  } else {
    shadow_text(sf, 3, y, "STBY", RGB565(255, 255, 255));
  }
  const uint32_t sec = s.rec_ticks / TICK_HZ;
  const uint32_t parts[3] = {sec / 60 % 60, sec % 60,
                             s.rec_ticks % TICK_HZ * 30u / TICK_HZ};
  char buf[16], *p = put_uint(buf, sec / 3600);
  for (int i = 0; i < 3; i++) {
    *p++ = ':';
    *p++ = (char)('0' + parts[i] / 10);
    *p++ = (char)('0' + parts[i] % 10);
  }
  *p = '\0';
  shadow_text(sf, FB_W - text_width(buf) - 3, y, buf, RGB565(255, 255, 255));
}

/* Each finished band: the camcorder filter (if on), overlay, then straight
 * to the display. */
/* The overlays' mask (surface_t.mask) for the band being emitted. */
static uint8_t s_band_mask[R_BAND_H_MAX * SURF_MASK_W];

static void emit_band(const surface_t *band_in, void *ctx) {
  (void)ctx;
  surface_t sf = *band_in;
  const surface_t *band = &sf;
  uint32_t t0 = platform_perf_micros();
  if (s.camcorder) {
    /* Overlays are drawn over the unfiltered scene and marked, so the
     * filter (fused into the scale-up, present.c) leaves them crisp. */
    memset(s_band_mask, 0, (size_t)sf.h * SURF_MASK_W);
    sf.mask = s_band_mask;
    camfx_prepare(band);
  }
  uint32_t t1 = platform_perf_micros();
  perf_add(PS_POST, t1 - t0);
  switch (s.state) {
    case ST_TITLE:
      draw_title(band);
      break;
    case ST_MENU:
      if (s.list_parent == MENU_TITLE && s.menu == MENU_CHALLENGES) {
        draw_menu(band);
      } else {
        draw_hud(band);
        draw_menu(band);
      }
      break;
    case ST_CARD:
      draw_card(band);
      break;
    case ST_FLY:
      if (s.fly_done) draw_card(band);
      break;
    case ST_CHARS:
      draw_chars(band);
      break;
    case ST_PLAY:
      draw_sign_labels(band);
      draw_hud(band);
      if (s.chal.active >= 0) draw_challenge_hud(band);
      if (s.marker_in >= 0 && s.chal.active < 0 && s.banner_t <= 0.0f &&
          s.lift < 0)
        draw_marker_banner(band);
      draw_gap_popup(band);
      if (s.banner_t > 0.0f) draw_banner(band);
      if (s.lift >= 0)
        centred_text(band, FB_H - 20,
                     s.lv->lifts[s.lift].teleport ? "TELEPORTING..." : "GOING UP...",
                     UI_HI);
      if (skater_asleep(&s.sk)) draw_sleep(band);
      if (skater_aura(&s.sk)) draw_aura(band);
      if (skater_bailing(&s.sk) && s.sk.bail_reason == BAIL_CRASHOUT)
        draw_crashout(band);
      if (strike_state()->hud_t > 0.0f) draw_ali_strike(band);
      if (strike_state()->gap_popup_t > 0.0f)
        centred_text(band, HUD_POPUP_Y - 17, "ALI GAP! +500", UI_GOOD);
      break;
  }
  /* REC in play, STBY in the pause menu and the menus under it. */
  if (s.camcorder &&
      (s.state == ST_PLAY ||
       (s.state == ST_MENU &&
        (s.menu == MENU_PAUSE || s.menu == MENU_TRAVEL ||
         (s.menu == MENU_CHALLENGES && s.list_parent == MENU_PAUSE)))))
    draw_rec(band);
  if (s.debug) draw_debug(band);
  perf_add(PS_HUD, platform_perf_micros() - t1);
  present_band(band, s.camcorder);
}

/* Adaptive draw distance (tuning.h ADAPT_*), from the last frame's time. */
static void adapt_reach(void) {
  const uint32_t us = s.frame_us_override >= 0 ? (uint32_t)s.frame_us_override
                                               : perf_last_total();
  if (us > ADAPT_SLOW_US) {
    s.reach -= ADAPT_DOWN * s.reach; /* a share of it: LOD fades are by
                                        share of size */
    if (s.reach < ADAPT_MIN) s.reach = ADAPT_MIN;
  } else if (us < ADAPT_FAST_US && s.reach < 1.0f) {
    s.reach += ADAPT_UP;
    if (s.reach > 1.0f) s.reach = 1.0f;
  }
}

/* A teleport's glitch now, 0..1: rising over the warp, dying after. */
static float teleport_glitch(void) {
  if (s.lift >= 0 && s.lv->lifts[s.lift].teleport)
    return s.lift_y / TELEPORT_WARP;
  if (s.tele_after >= 0.0f) return 1.0f - s.tele_after / TELEPORT_AFTER;
  return 0.0f;
}

void game_render(void) {
  if (s.state == ST_FLY && s.fly_done) s.card = CARD_FLY;
  adapt_reach();
  if (s.state == ST_FLY && !s.fly_done && s.reach < s.fly_min_reach)
    s.fly_min_reach = s.reach;
  if (!s.frame_open) s.perf_start = platform_perf_micros();
  uint32_t t0 = platform_perf_micros();
  render_scene();
  perf_add(PS_SCENE, platform_perf_micros() - t0);
  present_frame();
  if (s.camcorder) {
    camfx_frame(s.ticks);
    if (s.state == ST_PLAY) camfx_glitch(strike_glitch());
    if (s.state == ST_PLAY) camfx_glitch(teleport_glitch());
  }
  s_lod_last_queued = (uint16_t)r_stats()->tris_queued;
  r_render(s.band_h, emit_band, NULL);
  perf_add(PS_RASTER, r_stats()->us_raster);
  perf_add(PS_DECALS, r_stats()->us_decals);
  /* This frame's updates + render + push. The readout, drawn during the
   * push, shows the average of past frames. */
  perf_end_frame(platform_perf_micros() - s.perf_start);
  s.frame_open = false;
  if (s.state == ST_FLY && !s.fly_done) perf_fly_frame(r_stats()->tris_queued);
}
