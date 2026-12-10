# Level format

`tools/gen-level.py` turns every `levels/*.lvl` into `game/level_data.c`
(static const data in flash; `make` reruns it when a level changes; the
output is committed). Converter tests: `tools/test_gen_level.py`.

One item per line: `kind key=value ...`. Values with spaces go in double
quotes; `#` starts a comment. Metres; x east, z south (north = -z), y up.
Lists are comma-separated. A rectangle is `rect=x0,z0,x1,z1` or
`at=cx,cz size=sx,sz`. Directions: `n e s w`. Unknown kinds or keys are
errors.

| kind | keys | what |
|------|------|------|
| `level` | `name bounds=x0,z0,x1,z1 fog=start,end lod=1 cell=8 chunk=16 ground=mat` | first line. The world ends at `bounds`: a soft invisible wall (stops you, no bounce, never a bail); put real scenery in front of it. `ground=none` draws no floor. `lod=0`: everything always at full detail (the lab). |
| `box` | rect, `top base=0 mat grind= walls= draw=1` | solid with a flat top. `grind=nesw`/`all`: grindable top edges. `walls=`: sides that block (default all). Where a slope's top edge lies on a side at the box's top height, that stretch is no wall (you ride up onto it); the generator does this. |
| `slope` | rect, `y=low,high up=dir mat grind= walls=` | planar wedge rising toward `up`: banks, kickers, hubbas (`grind=` edges follow the slope). |
| `qp` | rect, `face=dir r= h=r base=0 mat deckmat walls= sides=1 sag=0.03 rise=0` | quarter pipe whose riding surface faces `face`; foot on that edge of the rect, deck behind. `h<r`: part of the arc (a kicker); `h>r`: adds vert. Its coping is a lip segment. `rise=`: on a slope, its base rising that much from the x0/z0 end to the other (pair it with a `slope` for the flat between two walls). `sag=`: a coarser mesh (max gap to the true arc). |
| `loft` | rect, `face=dir r=r0,r1 h=h0,h1 base=0 rise=0 step=2 mat deckmat sides` | lofted quarter pipe: like `qp`, but its radius and height go from r0/h0 at the x0/z0 end to r1/h1 at the other (shallow bank to near-vert); `rise=`: its base rising that much along it (negative: down into a pit, e.g. banks that grow out of the ground as a channel sinks); `step=`: metres between its cross-sections (more: fewer triangles, for gentle changes). Ridden any way up (the board stays on while the curve holds it). |
| `pipe` | `a=x,y,z b=x,y,z r= r1=r floor= sides=10 caps= outside=0 grates= mat capmat` | the inside of a pipe (cylinder, or a cone to `r1`) along a..b (any axis); `floor=`: a flat floor that far below the axis; `caps=a`/`b`/`ab`: closed ends; `outside=1`: draw its outside too. Ridden any way up; its 1 m shell is solid. A pipe wholly under the ground is a **tunnel** (below). `grates=`: tunnels only, distances along it (m) of a grate in the roof letting light in. |
| `sweep` | `kind=tube at=x,y,z head=x,z r= floor= sides=10 mat` | a cross-section carried along a path in plan (COL_SWEEP), its path and changes given by the `leg` lines after it. `kind=tube`: a tube (a tunnel when it's wholly under the ground: as a pipe's, its open ends are mouths on pit sides) starting with its invert (bottom) at `at`, heading `head`, radius `r`; `floor=`: its axis' height over a flat floor (none if `>= r`). Its bends are true curves (one collider a leg). `kind=channel floor= r= h= berm= hill= mat hillmat=grass bermmat=parkconcrete pave=0`: an open concrete channel cut into the ground (a hole: no ground over it), `at` on its floor's middle: `floor` its floor's half-width, `r` the sides' transition radius, `h` their height (vert above `r`), `berm` a flat at the coping, `hill` the slope (degrees) from the berm's edge up to the ground, or `wall` (a retaining wall). Each takes `a` or `a,b` (left, right of the heading); a leg's values are reached at its end, eased in over it. `pave`: its first so many m have the hills in the channel's concrete. Ridden as one long snake run. `kind=strip w= base=0 slope=0 walls=both batter=0 mat=ramp sidemat=`: a ramp at any angle in plan (a drop-in's roll-in, kicker, landing, a path down a hill): a flat top `w` m either side of the path, `at` on its start's middle, solid down to `base` (y); `slope`: its start's slope (degrees, + up); `walls`: which ends are walls to the rider (none, start, end, both; both ends are drawn closed); `batter`: its sides lean out that many m a metre down (an embankment along a hillside, lit, not a black wall); `sidemat`: its sides' material, if not `mat`'s (grass: the embankment as the hill's). Its far versions drop the sides under 1.6 m. |
| `leg` | `len=` or `R= turn=`, `grade=0 r= floor= grates=` | a piece of the last sweep's path: `len` m straight, or an arc of radius `R` turning `turn` degrees (+ left); `grade`: its fall per m (a change of grade is eased over 2.5 m each side); `r`, `floor`: the tube's at the leg's end (from the last leg's: a cone; a floor carries on unless the radius changes); `grates=`: m along the leg of a grate in the roof. A channel's legs take its section's keys, and `steps=` (m along the leg) with `drop=0.5`: ledges where the whole section drops. A strip's legs take `shape=line` (on at its slope, or to `y=` at its end), `shape=arc slope=` (its slope turning evenly to `slope` degrees over `len`), `shape=cycloid y=` (a roll-in: from 75 degrees down to level at `y`; its length is its own), and `base=`, `w=` (reached at its end). Ease tight bends in (shorter arcs of a larger radius either side): a rider going straight into a sharp bend climbs the outside wall past vertical. |
| `loop` | `at=x,y,z fwd=dir side=dir r= width=2.5 offset= stripe=yellow` | a vertical loop: `at` the floor under its bottom on the way in, entered heading `fwd`; `stripe=`: its edges' material; the band drifts `offset` toward `side` on the way round, so the way out runs beside the way in. Ridden any way up. |
| `corner` | `at=cx,cz r0= r= h= quad=ne/se/sw/nw/all base deck=1 mat sag=0.03` | bowl corner: the transition swept round a vertical axis, flat inside radius `r0`, with a deck out to the square. |
| `stairs` | rect, `top bottom=0 steps= down=dir mat` | treads stepping down toward `down` (`bottom=`: on a pit's floor, say). |
| `rail` | `name a=x,y,z b=x,y,z width=0.1 solid=0 posts=2 mat` | grind rail (may slope; `y` is its top). `solid=1` (level rails only) also blocks. `name` for challenges. |
| `bench` | rect, `top=0.45 grind= mat` | solid bench, grindable edges. |
| `building` | rect, `h floors= mat` | tall solid box with window bands. |
| `floor` | rect, `mat mat2= checker= big=` | ground paint (1 m grid; later floors win; checker of `mat`/`mat2`). Not drawn under solids. `big=64`: where a 64 m tile (from the floor's corner, clipped to it) is all one material, one ground tile (else its quarters, down to two chunks; what's left: greedy rectangles within that two-chunk grid) (fewer chunks over open land: smaller visibility tables). |
| `road` | `path=x,z,x,z,... width=10 r=0 edge=0 mat=road edgemat=sidewalk` | ground paint along a path, its corners rounded with radius `r`, square ends, an `edge` m border either side; in file order with the floors. |
| `pit` | rect, `floor= mat walls=0` | a hole in the ground (no ground inside) with a floor `floor` m down (negative). Its rim must be covered by bowl decks or transitions (sunken bowls: put their `base` at the floor), or `walls=1`: solid sides (1 m boxes outside the rim, from below the floor up to the ground), left open where a tunnel's mouth is; or `walls=` side letters (`nes`): walls on those sides only, the others open onto a channel. |
| `lamp`, `tree` | `at=x,z` (`tree`: `base size`; `lamp`: `base=0 h= range= aim=`) | street lamp / tree; the pole or trunk is solid (a thin box up to the lamp or the crown's top). Trees are one shared mesh per size, placed as instances. A lamp stands on `base` (y); with `h=` it's a mast that tall (a three-sided pole, a hooded light panel; its far versions drop the hood, then the pole), its light just under the head; `range`: how far its light reaches (default `LAMP_RANGE`); `aim=x,z`: a floodlight, lighting only what's in front of it (the bake: the hill behind a mast stays dark). |
| `bush` | `at=x,z base=0 size=1` | low bush (shared mesh), solid to its top (1 m: too tall to ollie). |
| `sign` | `at=x,z base=0 to=PLAZA/PARK/MEGA dir=n/e/s/w` | signpost: an arrow board pointing `dir`, coloured by destination (shared mesh); the game writes `to` over it within 28 m. Its post is solid. |
| `graffiti` | `tex at=x,y,z face=n/e/s/w` | graffiti baked into a wall: `tex` is a painted variant of a wall texture (`tools/gen-textures.py` GRAFFITI, e.g. `panels_tag`, `bldgbrick_throw`); it covers one cell of the wall texture's grid (the variant's size: 2-5 m), the cell holding `at`, on the `face` of a wall with that texture (an error if there's none). The wall is cut round the cell, so the variant lines up with the plain wall; it takes the wall's lighting and shade. Put `at` low: the art's dirt and splash are at the cell's bottom, meant for the ground. Textured within `TEX_FAR` like any surface. |
| `decal` | `tex at=x,y,z face=n/e/s/w/up size=w,h rot=0 pal=` | a textured quad on a surface: posters, stains, cracks, wax, tags. `tex`: a texture in `tools/gen-decals.py`; `face`: the way the surface faces (`up`: a flat top, texture right = east), or `normal=x,y,z` instead for any other surface (a curved wall, a sloped floor: right is level, down along the surface; small enough to lie flat on it); `at`: its centre on the surface; `rot`: degrees counter-clockwise as seen from in front; `pal`: another palette (paint textures only; darken ones multiply what's under them; `puddle_a`, `puddle_b` mirror the sky and the sun: flat ground only). The converter checks it lies on a solid face (centre and corners); its brightness is baked from the occlusion there. Drawn within ~24 m. |
| `shaft` | `at=x,y,z w=3` | a light shaft: low sun through a gap, from its top `at` along the sun to the ground, `w` m wide; drawn as added light, within 70 m, fading out near the eye. The converter checks its top and middle are in sunlight (an error if not): put it in a gap between buildings, shade either side. |
| `checker`, `prop` | `n size` / `mesh at=x,y,z yaw` | the lab only: instances of `game/meshes.c` meshes. |
| `spawn` | `name at=x,y,z yaw=deg` | 0 = facing north; first spawn = start. |
| `area` | `id name spawn` | travel menu entry. |
| `gap` | `name from=rect to=rect hidden=0` | take off in `from`, land in `to`. List specific gaps first. `hidden=1`: a zone for challenges, no popup. |
| `challenge` | `name area type spawn at=x,y,z intro="a|b" time=120` + `target=` (score, combo), `trick=` (+ `gap=`), `gap=`, `rail=` | types: `score`, `trick` (`KICKFLIP`, ... or `ANY_GRAB`, `ANY_FLIP`), `grind` (end to end), `combo`, `gap`, `reach` (get into the gap's `to` rect, any way), `carve` (ride a pipe or loop upside down, within 30° of its top, in the gap's `to` rect). `clean=1`: any bail fails it (the card says BAILED). `at` is the marker. |
| `zone` | rect, `fog=start,end blend=10 below=` | draw distance while the camera is inside (and, with `below=Y`, below Y m; blended over `blend` m outside and above). |
| `skyline` | `at=x,z y=2 near=80` | a 360° panorama of the distant scene baked from (x, y, z): what's at least `near` m away (and the backdrop). Drawn behind everything as part of the sky, the nearest ones blended by distance; real geometry fades into it at the fog's end. Put a few round the map (where you ride; the tower tops). |
| `backdrop` | `dist=d0,d1 h=h0,h1 seed=1 mat=grass` | hills round the world, `d0`..`d1` m from the middle, `h0`..`h1` m high: only in the skylines, the far layer. One per level. |
| `lift` | rect, `spawn teleport=0` | stop on it to be carried up to `spawn`; `teleport=1`: put there after a moment's warp instead (any distance, any height). |
| `fly` | `eye=x,y,z look=x,y,z` | the benchmark's fly path, in order. |

Materials: see `MATS` in `tools/gen-level.py`.

**Textures.** Every material has a texture for its tops and one for its
sides (`MAT_TEX` in `tools/gen-level.py`; art in `tools/gen-textures.py`),
so each kind gets one through its default material (box concrete, stairs
granite, qp ramp panels, corner park concrete, rail painted metal, bench
planks, building walls by `mat`, ...). Any item that takes `mat` also
takes `tex=NAME` (tops) and `sidetex=NAME` (sides), `none` for flat.
Surfaces get planar texture coordinates (the plane of the normal's largest
axis, anchored at the world origin, so neighbours line up) and a shade
level from their baked colour. Grimy variants (`concrete_grime`, ...)
replace the clean texture where a surface is occluded or worn, and on a
quarter of the rest. Textured within `TEX_FAR` (tuning.h, 16 m), flat
beyond; simplified (LOD) pieces are always flat. On walls, u runs to the right
as seen from in front (so graffiti reads the right way round). Each
texture has mip levels; the renderer picks one per row from the texel
density (`TEX_LOD_BIAS`).

Colours are baked by the converter (no keys): ambient occlusion from the
colliders and the ground (darker at wall bases, in corners, under ledges),
a slight random tint per surface, and wear on grind edges and ramp bottoms.
Walls get a vertex row at 0.5 m and grind edges one 0.2 m in on the top, so
these sit in thin strips; those strips keep per-corner colours (Gouraud),
every other polygon gets one colour. Tuning: `AO_*`, `TINT*`, `WEAR*`,
`DETAIL` at the top of `tools/gen-level.py`. Ground tiles are left as
they are.

Sunlight and shadows are baked too, from the sun in `game/tuning.h`
(`SUN_*`): everything casts (boxes, buildings, slopes, stairs, quarter
pipes, bowls, pits, and the props: trees, bushes, signs, lamps, rails,
benches). On the ground, a small caster's shadow (at most
`SHADOW_DECAL_MAX` long and wide) is a shadow decal: one textured quad
with its exact outline, drawn within `SHADOW_DECAL_DIST` whatever the
draw distance; big casters' shadows on the ground, and shadows on big
surfaces, are overlay meshes drawn near the camera (`SHADOW_DIST`, shed
first when frames are heavy); the rest is in the vertex colours. Shared
props (trees, bushes, signs) get their share of the sun per instance.
Tuning: `SHADOW_*` in `tools/gen-level.py`.

Chunk visibility is precomputed too (`chunk_pvs`, solved by
`tools/pvs.c`): per 8 m camera cell, which render chunks drawn boxes,
buildings and slopes hide completely from every eye under the cell's
ceiling, and again for eyes up to 10 m above it (big airs, the
fly-through). Nothing to set; it only culls, never changes the image.

**Level of detail.** The converter makes each object (building, ramp,
box, prop, ground tile) three ways: full (level 0), simplified (level 1:
the far mesh, flat colour, fewer triangles; a ground tile one quad) and a
box or silhouette (level 2: an object's bounding box in its area-weighted
colours, props without poles or trunks); level 3 is not drawn. Objects
are grouped per chunk by size class (`LOD_CLASS`), and the game picks a
group's level from its projected size on screen, not a fixed distance
(`LOD_PX_*` in tuning.h): big buildings stay detailed far off, small props
drop early and go below `LOD_PX_CULL` px. Within `LOD_NEAR_FULL` m it's
always level 0. Each switch, appearance and disappearance cross-fades over
a band of sizes (`LOD_FADE`) with a 4x4 ordered dither, the two levels in
complementary pixels (no blending), moving with the camcorder's grain.

**Tunnels.** A `pipe` wholly below the ground (its top under y = 0) is a
storm drain: inside it there's no ground (the game and the converter
treat a point in a tunnel as open even under y = 0, and only the tunnels'
shells as solid there, not what stands on the ground above). Tunnels
**join** end to end: two pipes' open ends at the same point, lined up
(one axis, the same radius there and the same `sides`; else an error),
are one tunnel; a cone between two radii makes it widen or narrow. Every
other open end must be a **mouth**: on a side of a `pit`, its axis square
to that side, running away from the pit, wholly under the ground and not
below the pit's floor (errors otherwise). A pipe standing in a pit (both ends over it) is not a tunnel, however deep. A ramp or banks into the pit
(a `slope`, `qp` or `loft` with `rise=` down to the floor, its foot on
the mouth's bottom) make the way in; the pit's faces they hide aren't
drawn, and nothing may stand at ground level over a pit (an error). The pit's side gets a window there
and a headwall round the opening. Tunnels are cut into pieces of about
12 m (`UNDER_PIECE`), each its own render chunk (and a simpler version,
one row along it, far off); a grate must not straddle two (an error:
move it). Their colour is baked from the
openings, not the sun: a little light everywhere (`UNDER_AMB`) plus each
mouth's and grate's falling off with distance (`UNDER_MOUTH`,
`UNDER_GRATE`), by day and by night; walls get water stains and a tide
line, the roof is darker, and a dark water strip runs along the floor.
In the game the rider is lit by the same light (`under_light`, at least
`UNDER_RIDER_MIN`, nearly flat) and the fog is short and dark
(`UNDER_FOG_*`). Textured surfaces go no darker than the textures'
lowest shade (`R_TEX_SHADE0`).

Visibility: tunnel chunks get their own rows (`pvs_under`, per cell that
a tunnel runs through), solved by the converter: from inside a tunnel
you see that tunnel and, out of its mouths, what the pit sees in the
cone through the mouth; from above the ground a tunnel is seen only
through its mouth, as deep as a straight line through the mouth gets
(through joined pipes too). Cells over a pit with a mouth get a row of
their own for an eye down in the pit (`pvs_pit`), which can see further
down the tunnel than one above the ground.
