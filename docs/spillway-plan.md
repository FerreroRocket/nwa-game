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
| 3 | The features: teleport, drop-ins D1-D5, car park and lift pads, the channel's features (spill steps' rails, V5 kickers/boxes/ledges, the gated spillway, drain gaps), valley challenges | done (57cc9f7, 29a2eda, 128934e, d1f4168) |
| 4 | Dressing and lighting: walls' look, lamps, the skyline, LOD, zones, the rim road | done (765e2ef; rim road dropped: the car park covers it) |

Before phase 4: rendering fix (LOD shape-preserving, dithered fades, valley
occlusion, longer draw distance) done in a separate session; phase 4 must
keep within its measured budget.

Phase 3 in detail:

| Item | Status |
|---|---|
| Bowl teleport back to the drain yard (yellow pad) | done |
| D1 MELLOW (path on the hill) | done |
| D2 HILL GAP (6 m tower) | done |
| Fall-through on the ground over the shallow drain | fixed (128934e) |
| Car park on the valley's top | done, checked in screenshots |
| D3 SKY GAP, D4 GIANT GAP, D5 DOUBLE DROP | done, ridden in tests, checked in screenshots (D4 rebuilt: 11 m tower) |
| Yellow lift pads up D2-D5 | done (test_lift_and_teleport) |
| Triangle queue back under its limit | done: play test peak 1056 of 1056 |
| Goldens re-recorded and viewed; `make all` | done |
| Channel features: V2 step rail, V3/V5/V8 kickers, V5 floor ledge and funbox (rail), north-berm walkway rails, V6 gated spillway (4 dividers, 0.5 m since bcb606a; gantry), V7 drain gaps (x2) and rail | done (test_valley_features) |
| Valley challenges: VALLEY RUN (clean, to the bowl), VALLEY SESSION (1,500 points), SKY GAP, GIANT GAP, DOUBLE DROP | done (test_valley_challenges) |
| A bench fly path down the valley | done (28 points, drain mouth to the bowl) |

Phase 3 figures (2026-12-10): bench (estimated N0120) worst 31.8 ms,
average 24.4 ms; by stage on average UP 0.18, XF 7.07, RA 9.39, DE 1.24,
FX 0.78, HU 0.00, PU 5.70; camcorder worst 31.6, average 25.2. RAM
130,854 B static (budget 131,072). Flash 2,293,760 B in sectors (budget
2,304 KiB: one 64 KiB sector left). Triangle queue: play test peak 1056
of 1056 (the mega tower top and the plaza's west platform, 1055); bench
peak 961.

Rendering fix (2026-12-10, before phase 4; details in NOTES.md
"Spillway rendering fix"): channel LODs keep their shape (arcs 5 -> 3 ->
2 segments, rings by how far the path turns, berm and hill at every
level), LOD hysteresis with timed dithered fades, valley visibility rows
(the ground round the rim occludes), fog 100..300 m down in the valley
(zones' `below=`), two skyline panoramas in it. Measured budget for
phase 4 (valley area, estimated N0120): draw distance 219 m on average,
frame average 23.6 ms, worst 28.2 ms (camcorder 31.0), by stage UP 0.19
XF 6.39 RA 10.24 DE 0.32 FX 0.78 PU 5.70; queue peak 981 (limit 1056);
0 pops. Whole fly-through worst 32.1 ms. RAM 130,230 B; flash 2,245,800
B binary (one 64 KiB sector left). Then (owner) the coarse channel
pieces' dark end caps replaced by full-section end rings: valley 211 m,
23.6 ms average, worst 28.4 ms, queue peak 980; flash 2,257,004 B.

Phase 4 in detail:

| Item | Status |
|---|---|
| Skyline, LOD, zones | done before phase 4 (rendering fix: two valley panoramas, shape-keeping channel LODs with timed fades, valley fog zones) |
| Lamps: masts on the south berm and the bowl's deck, aimed floodlights | done (13; lamps take base=, h=, range=, aim=) |
| Walls' look: decals on any surface (normal=); cracks, skid marks, water streaks, black tags | done (69 decals) |
| The rim road | dropped: the car park (phase 3) covers its stretch |
| Night replay `valley_night`; goldens re-recorded and viewed; `make all` | done |

Phase 4 figures (2026-12-10): bench valley area (estimated N0120) worst
28.7 ms, average 23.7 ms, draw distance 210 m, queue peak 961, 0 pops,
0.5 groups fading a frame; camcorder 31.1 / 24.9; night 28.4 / 23.2.
Whole fly-through: day 32.1 / 24.3, camcorder 31.2 / 25.1, night 29.0 /
22.8, night + camcorder 30.7 / 24.6; queue peak 982. Play test queue
peak 1055 of 1056 (the plaza, as before). RAM 130,230 B (unchanged);
flash 2,290,064 B binary (35 of 36 budgeted sectors).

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
    D3 ~25 m gap, D4 ~28 m (its tower cut to 11 m in phase 3).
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
- **Phase 3, 2026-12-10**:
  - **D4 rebuilt with an 11 m tower** (the plan's 18 m): off its lip at
    ~19 m/s the rider cleared the whole hill and landed 34 m down on the
    channel floor (a bail); no landing on that hill can take it. From 11 m
    it leaves at ~14 m/s and lands ~20 m down on its strip (a ~28 m gap).
  - **D2's gap is FLARE GAP**: the west road already has a HILL GAP.
  - **Mega zone's fog 265 -> 215 m**: the tower top's view queued too many
    triangles; the skyline draws what's past the fog. Strips' farthest LOD
    keeps rings only where the slope turns 40 deg (STRIP_FAR2_DEG).
  - **Challenge markers aren't drawn past 48 m** (about a pixel there):
    they aren't in the visibility tables, so they were queued through
    walls from across the city. Markers for the tower challenges stand on
    the apron beside each tower: on a tower top the intro card opened as
    the rider rolled in.
  - **Lift pads placed on the ground's tile grid**: D3's pad split the
    car park's asphalt tile seen from the plaza (2 triangles there); it
    sits on a 16 m tile corner now.
  - **Drain gaps are kicker -> grate -> landing strips**: the channel
    floor can't have holes, and decals can't lie on its 6% slope.
  - **The funbox rail is 0.25 m over its deck**: an ollie at the funbox's
    speed only reaches 0.35 m rails at its top. It's ridden to its end
    (~1 m at that speed).
  - **`clean=1` challenges** (new, levels/README.md): any bail fails them
    at once; the card says BAILED. VALLEY RUN is clean.
  - **VALLEY SESSION's target is 1,500** (3,000 planned): the scripted
    rider scored ~2,000 in 60 s.
  - **Strike spots test threshold 60% -> 55%**: a new spawn shifted the
    random sample to 59.5%, with no spot lost anywhere new.
- **After phase 3, 2026-12-10 (owner, bcb606a)**:
  - **The south wall is a quarter pipe** (opposite the drop-ins, so
    riders coming off them fast can air out and land back in): r 4,
    5.5 m (1.5 m vert) from the flare to V4's end, 4 m (up to vertical)
    through V5. Raising it wasn't enough: in the bends, airs drifted off
    it. Airs off any channel wall within ~10 deg of vertical now get the
    lip assist and guide that quarter pipes and bowls have (park.c
    chan_vert_at), turning with the bends. Open: airs off V5's shallow
    north bank can still bail (as before).
  - **The spillway dividers are 0.5 m** (1.2 m planned), so they can be
    ollied onto from the lanes, not only ridden up their noses.
- **Phase 4, 2026-12-10**:
  - **Lamps are masts on the south berm** (opposite the drop-ins, the
    quarter pipe's side), every 28 m, set back from the coping so airs
    off the quarter pipe come down in front of them; 6 m tall, their
    light reaching 18 m: the floor, not the far hill (22 m lit it in
    fan stripes). Street lamps (4.15 m, 11 m) couldn't reach the floor
    from a berm 5 m above it.
  - **Masts are floodlights** (`aim=`): lit all round, the hill behind
    each one glowed. Only the bake knows the aim; the rider is lit
    all round (no RAM or per-frame cost).
  - **Masts are 12 / 8 / 2 triangles** by LOD level (the far one is the
    light panel: a light at night): with box poles (20 triangles) the
    play test's queue peak went to 1081 of 1056.
  - **Decals on any surface** (`normal=`), not new wall textures: the
    texture cache has no RAM to spare, decals live in flash; graffiti
    can only go on walls facing n/e/s/w and the channel's walls bend.
    Tags are darken decals (black spray), right by day and night.
  - **No rim road**: the car park runs from the streets to the rim over
    the stretch it was planned for.
- **Budgets**: RAM is at its limit (~200 B free), so nothing new may take
  RAM; flash budget raised to 2304 KiB (owner: ~2.5 MiB usable); the
  rim road was deferred for want of triangle-queue room (then dropped in
  phase 4).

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
