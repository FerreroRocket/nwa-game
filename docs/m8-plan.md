# Milestone 8 plan: air control and leaving transitions

## Controls after this milestone

| Where | Key | Does |
|-------|-----|------|
| Ground | OK | push (flat ground only, as before) |
| Ground | UP | nothing (manual pumping is gone) |
| Lip air, not grabbing | UP held at takeoff or in the first `AIR_OUT_WINDOW` s | re-entry off: a push toward the deck, board turns flat, lands on the deck / ground behind |
| Air, not grabbing | LEFT/RIGHT | body spin (as before); counted as FS/BS 180/360/540 |
| Air, grabbing | UP / DOWN (press) | frontflip / backflip, rotating at `BODY_FLIP_RATE` 9 rad/s (body + board, about the board's axle axis; first built about the long axis, corrected after feedback); LEFT/RIGHT still spin |

## Physics (skater.c)

- **Auto-pump.** On a *re-entry landing* (an air that left a vertical lip
  with the helper on, landing on a transition/vert surface, not a bail):
  1. *Held energy*: `E = v^2/2 + g y`. A reference `E_ref` is set at
     the last re-entry landing (after its pump) or at a drop-in, and
     lasts `PUMP_REF_TIME`. While it lasts, riding tops the speed up to
     `E_ref` (no friction losses; braking or a landing elsewhere ends
     it), and the next landing gives back anything still lost, so passes
     don't die out on big ramps (friction scales with ramp size; this
     makes behaviour the same everywhere). (First tried: compensating
     only at the landing; a pass that fell short of the lip never got
     there.)
  2. *Gain*: speed x (1 + b). With a trick in the air:
     `b = q * (PUMP_GAIN + PUMP_SCORE_GAIN * min(score / PUMP_SCORE_FULL, 1))`,
     q = 1 clean, 0.5 sketchy. No trick: `b = -PUMP_PLAIN_LOSS`.
  3. Capped at `PUMP_TOP_SPEED` (never cuts a faster landing; the plain
     loss still applies). Debug: the m/s added (`+0.6`).
  `in.pump`, `PUMP_ACCEL`, `PUMP_DROP_GAIN`, `PUMP_BIG_*` go.
- **Getting started**: push on flats; `DROP_IN_MAX_SPEED` 5 -> 9 m/s so a
  full-speed roll-in from a bowl deck drops in (big bowl: needed to air).
  The arch pipe's lift spawn moves onto its north wall's deck (its start
  deck was at floor level: no drop-in).
- **Re-entry helper** stays the default (`park_lip_assist`/`_guide`).
  `in.air_out` within the window clears `lip_id`, pushes toward the deck
  (minus the wall normal, horizontal) just enough to come down
  `AIR_OUT_DIST` past the coping, and eases the board flat
  (`AIR_OUT_LAG`) so it lands on the deck.
- **Spins**: `air_spin` accumulates yaw about the board's up from input
  and the lip auto-turn.
- **Body flips**: `body_flip` angle eased to `body_flip_to` (+-2 pi per
  flip) at `BODY_FLIP_RATE`; physics `up`/`fwd` stay the unflipped
  frame (camera, flow, lip guide untouched). Landing tests the flipped up.
- **Landing quality**: CLEAN needs tilt <= 30 deg and yaw <= 30 deg
  (was 20 / 60), board caught, flip finished, grab released. SKETCHY up
  to 45 deg tilt / 60 deg yaw, or a flip finished within 30 deg; beyond:
  bail (new `BAIL_FLIP` for an under-rotated flip).

## Tricks (tricks.c)

- New kinds: `KIND_SPIN` (FS/BS 180/360/540, entry grows as it passes
  each 180 minus 30 deg), `KIND_BODYFLIP` (FRONTFLIP, BACKFLIP).
- `in.air_score`: points of this air's tricks (for the pump), `in.flip`,
  `in.air_out` (UP held, not grabbing).

## Readout / HUD

- New readout line: `RE ON|OFF 6.2/8.0 +0.6` (re-entry helper for the
  last lip air, speed / top speed, the last auto-pump's m/s).

## Tests

- Unit: bowl pass with no input comes back in; UP airs out onto the
  deck; repeated good airs build speed to the cap; no tricks slowly lose
  speed; grab + DOWN backflip landed clean; under-rotated flip bails;
  spin naming (180 regular/fakie, 360); old pump tests replaced (big
  bowl and arch pipe sessions with tricks instead of UP).
- Replays (city, new `start city:SPAWN`): `bowl_airout`, `vert_air`
  (half pipe), `spin360` (small jump), `backflip` (big jump), `flip_bail`.
- Budgets: no new big state (a few floats); bench unchanged.
