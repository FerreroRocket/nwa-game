# Spillway valley and storm drain: plan and status

Kept up to date at the end of every phase (and committed with it). Detail
per step is in NOTES.md ("Spillway valley ..." sections).

## The original request (2026-12-07, word for word)

> Read NOTES.md. Redo the spillway and sewer tunnels. The current spillway basin doesn't work: it's a giant quarter pipe with two bent ramps that ride badly, an odd pipe in the middle, random boxes, and glitchy black lines shooting into the sky. Remove the basin completely. First find and fix the cause of the black lines (likely degenerate or badly clipped triangles, or broken decal/light-shaft geometry) and add a test that would catch it.
>
> What I want instead: a downhill run, not a trough you cant do much in.
>
> Location: on one of the unused sides of the city (not next to the skatepark). The city's streets should run right up to the valley's rim, so you can skate over from the city and drop straight into the valley's sloped sides at several points along its edge.
>
> The valley (spillway): a long concrete channel that slopes downhill all the way, like a dry storm-water spillway in a valley. Its cross-section is a wide U: a flat-ish floor with sloped, curved sides that you can carve up and down. Along its length:
>
> the sides vary: gentle banks in some stretches, steeper near-vertical transitions in others;
> the channel bends left and right, rather than running straight;
> some steeper drops: concrete steps/spill ledges you can gap or roll down, short steep chutes;
> obstacles along the way that suit a fast downhill line: kickers, boxes and ledges on the floor, rails along drain edges and walkways, small gaps over channels;
> it ends at the bottom with a run-out, then a lift or road back up to the city.
>
> The tunnels: a large storm-drain entrance in the plaza (a grated opening or culvert mouth you can roll into). The tunnel runs downhill under the city with bends and some steeper sections, has the loop partway along, carvable full-pipe stretches, and comes out into the upper end of the valley, so the plaza → tunnel → valley → bottom is one continuous run. Dim inside, lit from the openings.
>
> Feel: it should play like a downhill run, fast and flowing, picking lines and hitting features on the way down, not a big bowl at the bottom.
>
> Before building anything: make a top-down map PNG and a side-profile PNG (height along the route) of the valley and the tunnel route, showing the entry points from the city, the bends, the steep sections, the features and the way back up. Show them to me and wait for approval. If the current colliders can't do curved, banked channels that bend (the hills are axis-aligned), propose how to support them (e.g. lofted transitions along a curved path, or rotated segments) in the plan.
>
> Then build in phases: (1) the tunnel from the plaza to the valley top; (2) the valley's shape and slopes with nothing on it, ridden by a scripted rider top to bottom with no bails or snags; (3) the features; (4) dressing and lighting. Commit after each, and check screenshots yourself. Report frame time per stage, RAM, flash and the triangle queue peak. Move the existing loop challenge into the tunnel, and replace the basin challenges with valley ones (e.g. top to bottom without bailing, a score run down the valley).

Later requests that changed the plan (summarised; their effect is under
Decisions): concrete paths and mega-ramp gaps for the drop-ins, a grass
gap, the drain entrance behind a broken barrier, a five-lane gated
spillway, 2.5 MiB of usable flash (2026-12-07); gaps before the channel
with landings leading into it; a flat-deck double drop; a road down the
drain yard's side and a cut-through 30 m west; a steeper kicker instead of
the second mega gap; curved (brachistochrone-like) run-ins; a big
half-round bowl at the end; the bowl's teleport back to the drain yard
(approved as plan v6, 2026-12-08). Since: remove the loop from the tunnel;
no right-angled head pool (straight out of the tunnel into the channel);
pave the hill's first 30 m; a visible teleport pad; the bell-mouth
visible from inside; no falling through over the tunnel; a car park on
the valley's top; lift pads up the towers.

## The approved plan (v6, 2026-12-08)

Top-down map: [plan-map-v6.png](spillway/plan-map-v6.png)

![Top-down map, plan v6](spillway/plan-map-v6.png)

Side profile (height along the route, estimated speed):
[plan-profile-v6.png](spillway/plan-profile-v6.png)

![Side profile, plan v6](spillway/plan-profile-v6.png)

(Made by the scripts in `captures/valley-plan/`, not in git: route.py
holds the geometry, ballistics.py the drop-in speeds. The built level
differs where noted under Decisions.)

## Phases

| Phase | What | Status |
|---|---|---|
| 0 | Remove the basin; find and fix the black lines, with a test; the plan pictures, approved | done (60fa799, b2ddaac; plan v6 fa942df) |
| 1 | The tunnel: drain yard funnel -> storm drain -> the valley's top | done (8ee4ca0) |
| 2 | The valley's shape and slopes, nothing on it, ridden top to bottom by a scripted rider | done (ee1b5b0, b9eb9dc, eae2f15) |
| 3 | The features: teleport, drop-ins D1-D5, car park and lift pads, the channel's features (spill steps' rails, V5 kickers/boxes/ledges, the gated spillway, drain gaps), valley challenges | in progress (57cc9f7, 29a2eda, 128934e) |
| 4 | Dressing and lighting: walls' look, lamps, the skyline, LOD, zones, the rim road | to do |

Phase 3 in detail:

| Item | Status |
|---|---|
| Bowl teleport back to the drain yard (yellow pad) | done |
| D1 MELLOW (path on the hill) | done |
| D2 HILL GAP (6 m tower) | done |
| Fall-through on the ground over the shallow drain | fixed (128934e) |
| Car park on the valley's top | built, not yet checked in screenshots |
| D3 SKY GAP, D4 GIANT GAP, D5 DOUBLE DROP | built and ridden in tests, not yet checked in screenshots |
| Yellow lift pads up D2-D5 | built |
| Triangle queue back under its limit (now 1092 of 1056) | to do |
| Goldens re-recorded and viewed; `make all` | to do |
| Channel features (step rails, kickers, boxes, ledges, gated spillway, drain gaps) | to do |
| Valley challenges (top to bottom without bailing, a score run, the gaps) | to do |
| A bench fly path down the valley | to do |

## Decisions so far, and why

- **The black lines** were rail posts: 10 cm boxes running from y 0 down to
  rails 13-14 m below in the basin pit. Posts now stand on what's under
  them; a converter test catches it. The basin is gone.
- **Location**: south of the plaza (an unused side, away from the
  skatepark); the drain starts in a drain yard behind a broken barrier,
  not in a road (owner).
- **Curved channels** needed a new collider: a *sweep* (a cross-section
  carried along a plan path of straights and arcs): tube (the drain),
  channel (the valley), strip (ramps at any angle: the drop-ins). The
  old colliders are axis-aligned.
- **The loop was removed** from the tunnel (owner, 2026-12-08), so there
  is no loop challenge to move; the tunnel has DRAIN RUN and OVER THE TOP
  (carve over the full pipe) instead.
- **No head pool**: its box walls met the channel at right angles (looked
  wrong, riders fell through at the joins, owner). The bell-mouth opens
  in a headwall straight into the channel, which flares to the valley's
  section over 20 m. The hill's first 30 m are paved, so airs out of the
  flare land on concrete (owner).
- **Hills are 35 deg** (the plan had 22-26): at 22 the hill reached over
  the tunnel and showed it. This changed the drop-ins:
  - D2: the plan's 36 deg landing ramp would stand ~8 m over a hill
    falling 37 deg along its line, its foot in the way out of the tunnel;
    the plan's 20 deg kicker lands 47 deg off the hill (a bail). Built
    with an 8 deg kicker landing on the paved hill (27 deg off: clean).
  - D3/D4: from 14 m and 18 m towers a kicked lip throws the rider over
    the whole hill onto the flat floor. Built with flat lips, lines
    diagonal down the valley (a longer, gentler hill under them),
    landing on concrete strips laid on the hill, on into the channel:
    D3 ~25 m gap, D4 ~32 m.
  - D5: its plan spot is where the valley bends into the walled chute;
    moved between D2 and D1 (valley s 24). 2 m deck, gap 1 onto a strip
    on the hill that kicks up level, gap 2 onto a strip into the channel.
- **Physics fixes** found on the way: dropping in off a strip's 75 deg
  roll-in (STRIP_DROP_IN_G); a landing counted when the tick crossed into
  a steep transition (LAND_CROSS_DEPTH: riders fell through the channel);
  a tube's wall no longer grabs riders on the ground over it.
- **Car park** on the valley's top (owner): asphalt with painted bays
  (decals: no RAM for a new texture), so the ramps stand out.
- **Lift pads** behind each tower and D5's deck carry the rider up.
- **Budgets**: RAM is at its limit (~200 B free), so nothing new may take
  RAM; flash budget raised to 2304 KiB (owner: ~2.5 MiB usable); the
  rim road is deferred for want of triangle-queue room.

## Acceptance checks

Every phase: `make all` passes (both builds, budgets, unit tests, replays
deterministic, goldens equal); new or changed goldens viewed; screenshots
of the new parts checked by eye; report frame time per stage (estimated
N0120), RAM, flash and the triangle queue peak; NOTES.md and this file
updated; committed.

- **Phase 0**: no basin in the city; no black lines (the converter test
  for posts standing on what's under them); plan pictures approved.
- **Phase 1**: the drain is ridden yard -> valley top with 1/2/3 s pushes
  and no bails (test_storm_drain); every chunk round an eye in the tunnel
  is in its visibility row; dim inside, lit from its mouths and grates;
  DRAIN RUN and OVER THE TOP proven by tests.
- **Phase 2**: a scripted rider rides drain yard -> bowl without a bail or
  a snag (test_valley; replay `valley`); the bell-mouth is drawn from
  inside it; no seams to fall through.
- **Phase 3**: each drop-in is ridden from its top into the channel with
  no bail (test_drop_ins, every strip); each lift pad reaches its top;
  the ground over the drain holds (test_ground_over_drain); each feature
  is ridden by a test or replay; the valley challenges are proven by
  tests; the play test's queue peak is within its limit (1056).
- **Phase 4**: the valley's look and lighting checked in screenshots by
  day and night; the bench flies down the valley within 33 ms worst; LOD
  changes don't dither visibly; queue peak within its limit.
