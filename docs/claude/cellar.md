# Tom's Cellar (mellagui-cellar)

**No level is built into the program any more** (see "The game is a file" at the end): what the stage notes below say about `k_cellar`, `k_levels`, `cl_map_cellar`,
`cl_map_load`, the generators and the three levels is history.

A first person game of its own: a cellar where Tom the cat fights mechanical mice. Sector engine (the user chose it over a grid raycaster and the
Blocks voxels, 2026-12-23). App id `mellagui.cellar`, launcher entry `Tom's Cellar = [mouse] mellagui-cellar` (icon `icon-mouse`).

Stages, each playable: **1 engine and walking one level (done)**; **2 doors, lifts, keys (done)**; 3 one weapon and one enemy (done); 4 more weapons, enemies, items, HUD (done);
5 levels, music, difficulty (done); 6 optional level editor (done).

## Stage 1: the engine

* `client/cellar.[ch]`: the map (sectors = simple polygons with floor, ceiling, light, textures; an edge two sectors share is a portal, found by
  `map_build`), the built-in level (`k_cellar`), the cat's movement (radius 0.28, height 0.9, eyes 0.75, step 0.4, jump about 0.6). No window, no clock.
  * Authoring: a corner of one sector on the edge of another must be in both point lists; no holes (cut a room round a pillar); no corner at (0, 0).
    `build/cellar-test` checks all of that.
* `client/cellarview.[ch]`: a ray a column walked through the portals, floor and ceiling per pixel, textures made in code (mip levels), y-shear for
  looking up and down, up to 8 threads. 9.8 ms a frame at 960x600 on the dev machine (`--bench`). No sprites yet and no depth buffer kept for them.
* `client/mellagui-cellar.c`: the window. Mouse look by pointer lock, WASD, Space, Shift, arrows, Tab = map, F3 = fps, Esc = pause, Ctrl+Q.
  `--size`, `--render`, `--threads`; `$MELLAGUI_CELLAR_DUMP` for the tests.
* Tests: `build/cellar-test` (also `--shot FILE.ppm WxH [x= y= yaw= pitch=]`, `--bench WxH [N]`), `TestCellar`.
* Never tried: a real mouse (sensitivity 0.0025 rad/px is taken from Blocks), a real screen, the feel of the speeds and the jump.

## Stage 2: doors, a lift, keys

* A game keeps a COPY of `cl_map_cellar()`; doors (ceiling on the floor until opened, shut again after 4 s, never on the cat), the lift (goes after the
  cat has stood on it 0.7 s, comes down 5 s after it is left at the top) and the keys are state in it: `cl_world_step`, `cl_use` (key E).
* The way through the level: wine door (no key) -> the red door there is locked; coal door needs the brass key -> crawl hole, boiler room, lift,
  ledge: brass key -> coal heap: red key -> red door -> the exit sector (`CL_EXIT`, "Out of the cellar" card). `check_way_out` plays it.
* Keys are the first sprites: `cellarview.c` remembers per column what is open at which depth (`struct clip`) and `key_draw` clips to it. Enemies of
  stage 3 can use the same.
* No sounds yet.

## Stage 3: the popgun and the wind-up mice

* The gun: corks from a popgun in Tom's paws (left button or Ctrl, held = again; `CL_RELOAD` 0.45 s, no ammunition count yet). A cork flies (16 m/s);
  a mouse within about 7 degrees of the middle of the view is aimed at, up and down too (`cl_fire`).
* The mice: 10 of them (`cl_map_cellar`), `CL_MOUSE_HP` 3 corks, bite `CL_BITE` 8 of 100 health after rearing up 0.4 s. They stand until they see
  the cat (8 m) or are hit, then come; out of sight they head through the sectors to the cat's (`way_to`), give up after 6 s or at a shut door.
  They do not use the lift; a door does not shut on one. Health 0: the "Tom is down" card, "Again".
* `cl_sees` / `trace`: a straight line through the portals, used for the mice's sight, the aim and the corks.
* `client/cellarart.[ch]`: the mouse pictures (front, side, back, biting, broken; painted by code at start) and the gun drawn over the picture.
  The fore paws are round-ended "limbs" run together and painted per pixel with shading, fur, tabby rings, cream toes and hooked claws
  (`fur_paint` / `paw` in cellarart.c).
  `cellarview.c` `things_draw` draws keys, mice and corks far to near, clipped per column.
* `build/cellar-test`: `check_fight`; `--shot` also takes `gun`, `mouse=N,x,y`, `bite=N`, `broken=N`. The door tests run with `mice = 0`.
* 5.8 ms a frame at 960x600 (`--bench`, 4 threads).
* Never tried: how hard the fight is for a person (speeds, damage, the mice's number and places are guesses), shooting with a real mouse.

## Stage 4: weapons, enemies, things, the panel

Replaces the "mice" of stage 3 by "foes" (`struct cl_foe`, `cl_foe_kinds`), corks by "shots" (`struct cl_shot`: cork, champagne, nut).

* Weapons (`CL_W_*`, keys 1-4, wheel): claws (2 damage, always), popgun (1 cork, 1 damage), laser (instant, 1 damage every 0.2 s, its own battery that refills: no items used), champagne (1 bottle,
  bursts: up to 8 to everything within 1.7 m it can see, the cat too). Out of ammunition the window takes another weapon.
* Enemies: mouse (hp 3, bite 8), rat (hp 9, bite 16, slower, bigger), thrower (hp 4, stops 1.3-7 m away and throws a nut, 10 damage, dodgeable).
  14 in the level. The claws do not report `CL_EV_BROKE`.
* The ghost (`CL_F_GHOST`): see-through, floats, no bite; while it touches the cat 1 % of the life goes every second (the same at every skill). 6 hp, the weapons take it like the others. One in each built-in level; the editor's Enemy tool has it.
* Things (`CL_IT_*`, `take`): keys, a fish +10, a bottle of milk +25, corks +12, bottles +3, the laser and the champagne; left lying when there is no use for them.
* Panel (`paint_hud`, `PANEL_H` 68): health, ammunition, weapon slots, the cat's face (`cl_draw_face`), keys, enemies left. The gun stands on it.
* `--shot` takes `gun=N`. 487 checks in `build/cellar-test`.
* Never tried: the balance (all numbers are guesses), the wheel with a real mouse.

## Stage 5: levels, how hard, music

* Three levels (`k_levels` in cellar.c: The Cellar, The Wine Vaults, The Boiler Works), `cl_map_load(m, level, skill)`. Levels 2 and 3 are made of
  rectangles (`ROOM`): `corners_add` puts the corners of the neighbours into an edge, so rooms need only touch.
* Carried to the next level (`cl_player_enter`): health (at least half), weapons, ammunition; not the keys. Dying or Restart goes back to how the
  level was entered.
* Kitten / Cat / Tiger: damage half / all / half as much again, pace 0.85 / 1 / 1.2, and which enemies are there (`foe_at.from`). Cat is what
  stage 4 played like.
* Music and sounds: `client/hopsound.c`, the mixer of Nine Lives, with `HS_CEL1..3` and `HS_C_*` added. M / N switch them.
* `$XDG_CONFIG_HOME/mellagui/cellar.conf`: skill, music, sounds, the level reached and what was carried into it.
* `build/cellar-test`: `check_levels`, `check_level_2`, `check_level_3` (each played to the exit, nobody in it); `--shot level=N`. TestCellar sets
  `MELLAGUI_HOP_PLAYER=none` and its own `XDG_CONFIG_HOME`.
* Never tried: the tunes and sounds were never listened to; the balance of levels 2 and 3 and of Kitten / Tiger.

## Stage 6: the level editor

* `client/cellaredit.[ch]` (no window): `struct cl_design` (cellar.h: rectangles `cl_room`, things, enemies, the start), the text file
  (`cellar-level 1`, lines `start` / `room` / `item` / `foe`; every value range checked), `ce_check` (can it be played and finished).
  `cl_map_design` in cellar.c makes the map from it.
* `client/cellaredit_ui.[ch]`: the editor in the game's window (card button "Editor", or `--edit [FILE]`). All buttons are on the "Tools" card: a
  floating card (its own window where there are card windows, else drawn in the window; not modal, carried by its title, Tab hides it) with icon
  buttons (`cl_editor_icon` in cellarart.c): Select / Room / Door / Lift / Stairs / Thing / Enemy / Start / Erase (Lift: a lift 1.2 m up from the
  floor beside it; Stairs: drag from the bottom to the top, `ce_stairs` in cellaredit.c makes the step rooms); New / Prev / Next / Save / Undo / Redo / Play /
  Back; under them what the tool offers (things, enemies with the game's pictures) or the selected room's floor, height, light, style, kind, key,
  lift top. Button words are dark or white by the fill (the theme's accent can be light); the game's cards do the same.
  Grid 0.5 m, rooms may touch but not overlap. Saved by itself on Play, Back, another level and quitting; a file that cannot be read is never
  written over. Own levels: `$XDG_DATA_HOME/mellagui/cellar/level-N.lvl`.
* A level of one's own moves no campaign progress; its card has "Editor" and "Restart".
* Door started on a slanted wall (`ce_slant_door`): from that wall straight across to the next one, any slant, as wide as dragged (1.5 m for a
  click); else a rectangle. Corners off the grid: `corners_add` and the overlap check measure distance from the line, the file has %.9g.
* The space is 0.5 .. `CE_FAR` (120 m); a level opened is moved to its middle (`ce_centre`); beyond the edge the plan is red. Zoom: wheel, + - 0
  and the card's buttons.
* Tests: `check_editor` in `build/cellar-test`, `TestCellar.test_the_editor_keeps_and_plays_a_level`.
* Rooms are polygons (`cl_room`: up to 12 corners): drag a corner or a wall, right click a wall for a new corner or a corner to remove it, Shift drags
  the corners other rooms have at the same spot along. File: `room` for a rectangle, `poly ... n x y ...` for any other; `name NAME`.
* Name... and Delete level (pressed twice) are in the panel when no room is chosen; Ctrl+Y / Ctrl+Shift+Z do again.
* Not done: renaming by the file name (levels stay level-N.lvl). Never tried: a real mouse on the corners.

## Keys and the mouse (cellarkeys.[ch])

The card "Controls" (button on the start / pause card, the rail, or F2): two keys per action, click a place and press the new key (Esc: never mind; Delete on the
chosen place: none). A key already in use is taken from its old action. Esc, F1 to F6 and Ctrl+Q stay fixed; so does the editor's keyboard. Also the
mouse's speed (1..30, 10 as before) and inverted up/down. Kept in `$XDG_CONFIG_HOME/mellagui/cellar-keys.conf`, apart from cellar.conf. The start card's
help text names the chosen keys. Keys are evdev codes, so the place on the keyboard, not the letter of the layout; the names shown are US.

## The third person view

V (act `view`, on the Controls card) switches; kept as `third` in cellar-keys.conf. `cl_chase` (cellar.c) puts the camera up to 2.1 m behind the cat,
pulled in by walls, doors, steps and ceilings; under 0.7 m the view is first person. Tom from behind is `cl_cat_art` (cellarart.c), drawn by cellarview
as one more thing (`cl_camera.me`). His arms are painted before his back, so they are in front of him and no claws show; the tail hangs down. Shots and aiming still start at the cat's eyes. Never tried: a long game in this view.

## Storeys (the yard and the houses), stage 1: the engine
An edge may lead to up to `CL_OVER` sectors one over another (`next[edge][q]`, -1 ends). `cl_sector_z(x, y, z)` picks the sector by height (`cl_sector_at` is only for
one-storey places). The renderer (`look`) recurses into every opening; sprites are hidden by a depth buffer. A balcony is an upper sector open to the yard, a window a thin
sector with a raised floor and a lowered ceiling. Items and enemies have `z` (0 in all levels so far). Stage 2 (done): level 4 "The Yard" (`k_yard`, all rectangles; a house wall is a sector that exists only over the roof, a window / door /
balcony adds a storey to it), sky (`CL_TEX_SKY` ceiling: daylight does not dim, a solid wall is 2.4 m with sky over it), `--level N`. Stage 3 (done): the editor's storeys (`CE_STOREYS`, PgUp / PgDn, `ce_on_storey` / `ce_room_on` / `ce_room_z`), rooms may lie over each other; tools Yard, House
(`ce_house`), Window and Door on a house wall (`ce_opening`), Balcony (`ce_balcony`), Stairs inside a house (`ce_house_stairs`); `cut` takes a rectangle out of
rectangular rooms. Item and enemy lines of the level file may end with their height. Doors slide apart to the sides (renderer only: the game still opens them by
`ceil`). Start is on the ground storey only.

The three cellar levels also end above ground (`surface` in `cellar.c`, added when a level is loaded): the old way out leads up eight steps to a 14 m yard with a shed
(logs / plaster / brick), a fish and corks or milk, mice, a thrower, a ghost (Cat and up), a rat (Tiger), and a gate that is the way out. The tests climb out (`climb_out`).

Depth and size: the editor's storeys are `CE_LOW` (-3, Cellar 3 at -9 m) .. `CE_HIGH` (25 = the roof), a house has up to `CE_HOUSE` (25) floors and leaves what is under
the ground alone; stairs from a cellar into a yard are an open hatch. The plan is `CE_FAR` 250 m, the sky 84 m (`CL_SKY_H`; yards of older level files, 14 or 24 m, are stretched to it when read).
`CL_OVER` 40 sectors can lie behind one edge (a window on every floor). In a lift, floors over 9 are two digits pressed one after
another while the doors shut (`check_tall`; the lift's buttons on the screen with more than ten floors were not looked at).

Level 5, The Tall House (`tower` in `cellar.c`): five floors, the cat starts on the top one (`start_z`); a middle wall with one door per floor and the flights by
turns on its two sides; the gate's brass key lies on the third floor.
Each floor is a hall and four rooms with furniture (`furnish`, `room_of`): blocks cut out of the room's rectangle, their sides in `cl_sector.skin`.

Level 6, The Village (`village` in `cellar.c`): open land (`CL_TEX_OPEN`: no wall, the ground goes on to the drawn forest and mountains), a river with a bridge and a
lake (`CL_TEX_WATER`: the cat wades and loses `CL_WATER_HARM` of its life every full second in it, added up over visits; enemies and helpers stay out), a barn, a two floor house and a mill. A building's door (`CL_KEY_CLEAR + g`) opens when the enemies of the group before are
gone (`cl_left`), and the way out counts only when none of any group is left.

Now four levels: 1 The Cellar (the three cellars in a row, `shifted`, then up into a house; `cl_map.parts` - on the way into the next one the keys are dropped and
the doors behind stay unlocked), 2 The Yard, 3 The Tall House, 4 The Village. No yard after a cellar, no fences. Pitched roofs are stepped rooms (`roof`), the
village's buildings have cellars, and `cl_map.deco` are trees (the trunk stops whoever walks) and bushes. Older numbers above (levels 1-6) are of before.

Roofs are now sloping floors (`cl_sector.slope`, `eave_y`, `sloped` in `cellarview.c`), not steps. Windows are 0.5 .. 2.0 m and nobody gets through a sill
(`CL_TEX_SILL`). Furniture has legs (`piece.under`: a second sector below the top), rugs, and candles, jugs and pot plants (`cl_deco`).

The automatic (`CL_W_AUTO`, key 5, `CL_IT_AUTO`): about ten corks a second from the popgun's supply while the trigger is held, straying a little; one lies in every level.
The minigun (`CL_W_MINI`, key 6, `CL_IT_MINI`): a shot every other step from the same corks (up to 300); its six barrels turn with the shots. One in every level.
After the last level of the game come one's own (`level-1.lvl`, `level-2.lvl` ... in one's folder, those that pass `ce_check`), with what the cat carries; `own = N` in cellar.conf is where one is. A level played from the editor offers the next one too. Every card has the Editor button.
Helpers (`cl_pals`, `struct cl_pal`): two computer cats, Smoke and Pepper, keep by Tom and fight enemies that are awake and within 9 m of him (claws, a cork every 1.3 s); nothing hurts them; H switches them (`helpers` in cellar.conf). A level loaded by the engine has none; the game adds them.
Houses from outside (`cellarview.c`): a window sector gets a frame, bars by its width and glass (dark when no room is behind: `looks_in`); a face under a roof gets a stone footing, a fascia board and, when tall, a beam between floors; a front door a frame. The village's windows are a table per house (`struct win`), the mill and barn have their own eave and rise, sheds (`lean_to`) and brick chimneys break the box.

## The helpers' own life, and hitting them

Standing, a helper blinks, turns its head, treads on the spot, and turns its face to Tom now and then (`struct cl_pal`: `step`, `head`,
`blink`, `clock`, set in `pal_step`; `cl_pal_art` has a picture for each). A cork or a beam of Tom's that hits one, his claws (when no
enemy is in reach) or his champagne sends it running (`pal_scare`, `flee`), and after 2.2 s it is `gone` (`CL_EV_PAL_0` / `_1`, a message).
It is back with the next level, or when the helpers are switched off and on (H). The helpers' own corks (`cl_shot.pal`) do them no harm.

## The world (what the game is now)

The game starts in one world (`CL_WORLD`, `world()` in cellar.c): the four levels above, laid out by `lay()` / `plants()` as before and put
on one ground (`k_place`; the cellars go down by `HOME`, so their house stands on the grass), with grass and dirt roads between (`ground`).
No exits, no gates, no locked building doors; keys are shared (a brass key opens any brass door). Six buildings (`cl_site_name`, the foes'
`group` 1 .. `CL_SITES`; who stands outdoors in the village is in none) are cleared in any order, and the game is won when all are clean
(`cl_sites_clean`). The HUD says `CLEAN n/6`, the plan (Tab) names the buildings. A cleared one is saved at once (`clean = MASK` in
cellar.conf) with what the cat carries: Restart and the next start go on from there (at the village start, `cl_clear_sites`). After the
world come one's own levels. `--level 1..4` still plays one of the parts as before (the tests do). About 1500 sectors, 110 enemies:
`CL_SECTORS` 4096, `CL_FOES` / `CL_ITEMS` 160; each sector has a box (`bx0` ..) that `cl_sector_z` and `beside` reject by. One sky height
everywhere (two different ones draw the step between as a wall in the air). At 1280x720 on four threads a frame is about 16 ms.

The mill has a floor upstairs (z 3, the flight along its east wall), its eave at 5.9 like the village house's.

Rooms and lifts of the world (`fit_out`): `k_walls` cuts a wall with a doorway into a big room (`carve` takes the rectangle out of the rooms
indoors), `k_lifts` puts a lift in a corner of the tall house (five floors), the mill (cellar to upstairs) and the village house. Such a
lift has stops (`cl_sector.stop`, 3 m) and waits for a button: standing on it, the floors are shown (`paint_lift`, `cl_lift_floors`) and
the number keys choose (`cl_lift_to`; 0 the cellar; the wheel still changes weapons); E takes the next floor, E from a floor calls it. The single levels (`--level`) are as they were.

A lift with stops is a cabin: its ceiling goes with its floor (`cab`), so where it is not there is only wall. On every floor it has doors
(a `CL_DOOR` with `CL_KEY_LIFT`, `cl_sector.lift` names the cabin) that open only while the cabin stands there and the cat is by them; E on
them calls it. Brass round the doors and a lamp over them (green: here). It waits `LIFT_DOORS` for them to shut before it moves.

Flights in the buildings: 16 steps a storey (`STEP_RISE` 0.1875, `STEP_DEEP` 0.25). The red door at the foot of the cellar house's stairs is
unlocked in the world (the cellars are come into from their old way out, and every red key lies behind it); `check_world` walks the world
with the doors locked, taking the keys as it reaches them.

The helpers' picture: painted at `CL_PAL_ZOOM` (4) times Tom's size, when asked for (`cl_pal_art`, about 2 ms, again only when the look
changes). `cl_pal.gait` / `stride` / `turn` ease the walk and the head (`pal_ease`); `step` / `head` stay the whole-number states the tests read.
A helper is a cat of rods in space (`cat_round`), painted at the angle it is seen at; `cl_pal.face` follows `o.yaw` at 5 rad/s. Tom from
behind shows no weapon (held in both paws in front); bare clawed his paws strike in turn (`CL_CAT_ACT`, `CL_CAT_ACT2`).

Doors open one of three ways (`enum cl_door`, `cl_sector.how`): swinging on hinges (the leaf is drawn free, `leaves_find`; it always goes out
of the house, see below; it is solid: `cl_leaf` for bodies, corks, sight and the picture), sliding apart in two leaves, or rising. A room keeps it in `top` (0: `doors_ready` picks:
outside doors swing, locked ones rise, the rest and lifts slide). The editor's button under the key sets it. The file format is unchanged.

## The rail and the help

A rail of buttons at the left (`wlrail.h`, `rail_build` / `rail_action`; the window has a 52 px inset): play / pause, Restart (F5) and New game
(F6; both want a second press within 3 s once a game is begun), editor (F4), view, map, helpers, music, sounds; Controls (F2) and ? (F1) at the
bottom. The pointer is locked while playing, so then each button shows its key instead of its picture; paused they are clicked. In the editor only
"back to the game" (F4) and ?. The cards have no Quit, Editor or Restart (the window, Ctrl+Q and the rail have them); a lost or finished game's
card keeps "Again". The help: nine pages (`CELLAR_HELP`, `wlhelp.h`); a changed feature needs its line there.

## Swinging doors and flights

A swinging door opens one way only, out of the house (`hang()`: the face with the sky over it), hinged
on the left as seen from outside (`cl_hung`). Its leaf is `CL_LEAF_THICK` thick (two faces and the
free edge, `leaves_find`); it is solid. A cat in the leaf's quarter circle while it opens steps back (`in_sweep`, `STEP_BACK`), and the leaf
waits for that up to `DOOR_WAITS`; while the cat is in it the door does not shut. Flights in the buildings are not solid blocks: under a step
high enough for the cat (the flight itself is two rises thick, `STEP_THICK`) there is a room of its own (`under()`; not the house flight of the first level, which has rock on both sides).

## Inside a house, in the editor

Room, Door and Lift drawn inside a house (or any plain rectangle) are cut out of its floor (`ce_inside`). A thin door drawn across a room (0.5 m,
longer than 2.1 m) is a wall with a 1.5 m door. A lift there takes all the storeys above and below; a lift whose Top is whole storeys above its
floor is a cabin (`cabin_lift`, `cabin_make`): walls round it, a door on each floor on its most open side. `ce_check` names a lock that has no key.


### Water in the editor

The Water tool draws a river or a lake: a room of style `CL_ST_WATER`, its floor at `CL_WATER_Z` (-0.25, so it does not show on the cellar storey below), only the
cat goes in (`passable`; `ce_check` lets the way lead through it) and it costs it `CL_WATER_HARM` a second. `ce_ground` puts both Yard and Water: what of the outdoors is under the rectangle gives way, so water runs through
a yard and a yard drawn across water is a bridge. The Style button skips Water (a flat floor is not water). `ce_check` says when the Exit touches no floor and
selects it. Inside a house `to_walls` takes an edge drawn within half a metre of a wall to the wall (the inside is 0.3 off
the grid). A wall without a door inside a house has no tool: draw a thin Room across and take it away with Erase.

### The landscape editor

A new level (`ce_meadow`) is a 60 m meadow (nine pieces of `CL_ST_LAND`) with trees, an Exit and a mouse. `CL_ST_LAND`, `_ROAD` and `_WATER` have
`CL_TEX_OPEN` for a wall: at their edges the land goes on to the drawn forest and mountains. `CL_ST_FENCE` is ground raised to `CL_FENCE_Z`. `_GARDEN` and
`_PATH` are the older fenced yards, kept for old files. `ce_ground` cuts the ground under what is drawn and `merge_ground` joins the pieces again (not past
24 m: a piece has at most `CL_EDGES` corners). Trees and bushes are `cl_design.deco` ("deco x y kind" in the file), a house's pitched roof `cl_design.roof`
("roof x0 y0 x1 y1 eave"): `cl_map_design` turns the pieces at the eaves into two slopes. `ce_exit` puts the way out with one click (out of doors a stone gate: the Exit, two 0.25 m posts and a lintel from
`GATE_Z`; `ce_gate_delete`), `ce_to_land` is what
Erase does to a path, water or fence. The card's tools are in three tabs (`k_group`).

The Wall tool (`ce_wall`): in a house a strip of floor gives way (solid, `to_walls` takes its ends to the walls; a Door drawn into a gap of it is a doorway);
out of doors ground of style `CL_ST_WALL` standing at `CL_WALL_Z`, which Erase turns back to land.

## Windows of any size

A window is a room of kind `CL_WINDOW` in a design (a plain sector with `CL_TEX_SILL` in the map). Width 0.5 .. 6 m, sill 0 .. 2.2 m above
the storey's floor, height 0.5 m up to `CE_WIN_TOP` (2.7 m) less the sill (`ce_window_fit`). `ce_opening` puts one in a house wall,
`ce_window_set` resizes it or slides it along that wall (false, nothing changed: the wall is too short or something else is there). In the
editor the Window tool's card has Width / Sill / Height for the next window; a placed or clicked window is chosen and the same rows size
it (Light, style = the frame's colour, Delete), dragging it slides it. Level files from before (plain rooms 1.5 or 0.85 high) are read as
windows. Tested: `check_windows` in `tests/cellar_test.c`; in the editor by mouse (headless), the look of other sizes in the game not yet.

## A cellar, and deleting a house

The Cellar tool (Building; `ce_cellar`): a drag of 4.5 x 2 m or more makes a brick room a storey under the ground (on a cellar storey:
on that storey) with its flight of stairs (`ce_house_stairs`), coming up into a house's floor or through a hatch in the meadow; the
editor then shows Cellar 1. A house is known by its north and south walls (`ce_house_at`). `ce_house_delete` takes all of it above the
ground, with balconies and roof; the land comes back, a cellar under it stays (without its stairs). In the editor: Erase on a house's
floor or wall (a door, window or lift by itself), or "Delete house" on the card of a chosen room of it. A house of which a north or south
wall piece is gone is not known any more. Tested: `check_cellar_tool`; both by mouse (headless); the dug cellar was not looked at in game.

## Rounded corners and lines drawn by hand

Rounded corners (`d->round[]`: a spot, a storey, a radius; `ce_round_shape`, `ce_round_apply`): of water, paths and rooms of their own, and of
a house's outside corners (below). In the editor, Select and click a corner: the card has Radius (steps of 0.5 m, 0 = sharp). The convex and the concave kind both
work; what is cut off becomes what is outside the bend (rock round a cellar room).

A house's corner (`house_round_shape`, `house_round_apply`): one for all floors (kept as storey 0), 0.5 .. 8 m and at most half the house's
shorter side. The corner's square is cut out of the house and put back as floors clipped to the wall's inner face, the wall itself as
`CE_ARC` pieces and ground outside. A pitched roof follows the arc (`roof` in cellar.c clips any convex room at the ridge); a door, window, lift or balcony in the square limits the radius, and `ce_opening`
refuses a new one there. A lift or an inner door put there later leaves the corner sharp. Tested: `check_round_house`; pictures from
outside and inside; the corner and Radius by mouse headless. Not tried by playing, nor with inner walls or stairs in the corner.

Lines drawn by hand (`d->stroke[]`: points a metre apart, a width, or a lake's shore): rivers, lakes, paths. The Water and Path cards have
the mode (by hand / lake / rectangle) and Width. `ce_stroke_apply` cuts them into the open ground on a 1 m grid with slanted pieces; a
path (by hand or a rectangle, `check_bridge`) goes over water; houses, fences and walls are left. Land is tiled at 8 m round them (`CL_EDGES`). Erase on one removes it. Both are
applied by `cl_map_design` and by the second pass of `ce_check` (a few hundred ms with long rivers, so the editor's status line is
cached). Tested: `check_round`, `check_strokes`; by mouse headless, and one picture from inside.

## The game is a file: level-0.lvl

* `data/cellar/level-0.lvl` is the game (the world with its six buildings). `make install` puts it in `$(DATADIR)/mellagui/cellar/`. The editor's and the game's
  `ced_own_load` look for level 0 in `~/.local/share/mellagui/cellar/` and then where the program's `../data/cellar/` or `../share/mellagui/cellar/` is; a
  missing own copy is made from the shipped one (`give_level0`, never over an existing file, so a newer shipped level does not reach one who has a copy).
* Levels 1.. are the player's own; `own` = the level number (0 the game).
* File lines beyond the older ones: `start x y yaw [z]`; `look wall floor ceil key` before a room line makes it a RAW room (its own textures; the key then is
  the engine's: lift stop spacing, roof low edge in cm, door key); `piece kind dir a b wall z` (furniture, `CL_P_*`, `CL_DIR_*` = the way it faces);
  `site x y name` (a building to clean); `foe x y type from z group` (group = the site's number from 1); `deco x y kind z`.
* A level with sites is won when every site is clean (no Exit needed); without sites by the Exit.
* Furniture is applied at build time (`furniture` / `furnished` in cellar.c cut the room into parts; the parts keep the room's place in the list, a room
  before the roof over it). `ce_piece_place` turns a piece to the nearest wall within 2.5 m and shortens it to fit.
* Editor: Pieces (`CL_P_*`): bed, two tables, sofa, cabinet, bookshelf, stove, crates, chair, floor lamp, barrel, fireplace, bathtub, toilet,
  cooker (`furnish` in cellar.c builds each of blocks).
* Things > **Furnish** (the card shows the pieces with their pictures; click a floor: near a wall (half its depth + 0.35 m) it stands
  against it, else free where clicked, facing `ced.face`; R turns one (`ce_piece_turn`) or the next one; Select drags it, Erase removes it), Things > **Clean** (drag
  round the enemies of a building; the card lists the buildings with `x`; the Enemy card then also chooses the building). A building's name is "Building N"
  when made in the editor; other names come from the file.
* Not done: the raw rooms of level 0 (chimneys, lean-tos, their roofs) can be moved and erased room by room but not made with a tool; "delete house" is made
  for the editor's own houses and was not tried on the six of level 0; renaming a building.
* Tests: `tests/cellar/{cellar,yard,tower,village}.lvl` are the former built-in levels as fixtures for `build/cellar-test`; `check_furnish`. TestCellar gives
  every run its own `XDG_DATA_HOME`.

## Sloping banks

* `banks()` in cellarview.c paints a river's or a lake's shore as a slope `BANK_W` (0.8 m) out into the water, grass into wet earth into water. **Painting only:**
  the map is still a flat bed `CL_WATER_Z` with a step up, and the paws-in-water damage starts at the land's edge. `look()` records the shores a column
  crosses; a near bank that is turned from the eye gets its land edge worn to earth instead.

## Path materials and bridges

* A path's style says what it is laid with (`CL_IS_ROAD`: earth `CL_ST_ROAD`, cobbles, gravel, sand, stone, brick, planks); strokes and rectangle paths
  take it, the Path tool's card button cycles it. Under a bridge a drawn path does not cut the water.
* Bridges (`d->bridge[]`, file line `bridge x0 y0 x1 y1 width style`; Land > **Bridge**: drag from bank to bank; Width and material on the card; Erase
  removes one). `ce_bridge_apply` (after the drawn lines) cuts the ground under the outline and puts raw rooms there: ramps of 7 small steps over 3.6 m to
  a deck at 0.8 m, a rail 0.55 m over the deck on each side; over water a second room under the slab keeps the water (open underneath, the cat
  cannot get under). `clip` and `weld` must treat two corners as one at the same distance (2 mm), or the map gets walls up to the sky.
  Tested: `check_high_bridge`; pictures; drawn by mouse headless. Not tried by playing.
* A path over water gets a bridge by itself (`ce_path_bridges`, on the copy that is built, not kept in the file): a drawn path, or a path's
  rectangle over drawn water, that goes from land into water and out again; as wide as the path, of its material. The editor's plan shows it.
* The same for a path's rectangle that was cut into a river of rooms (water on both its sides, as in the first level): under it water again.
* The ramps are drawn as slopes (`cl_room.slope_x` / `slope_y` on the raw pieces) while the cat walks them in small level steps. A water's bank is
  never painted over what stands in front of the river (`look` in cellarview.c bounds it at every step that is not water to water).
* Areas of polygons (`poly_area`, `map_build`'s turn) are taken from the first corner: with the map's coordinates the plain shoelace sum lost
  small pieces, which showed as walls up to the sky.

## Turned and carried houses

Select, a click in a house: two yellow handles over its north side. The round arrow turns the house (5 degrees a step, Shift: 1), the four arrows carry it
(0.5 m a step). Undo takes either back.

* The design keeps a house straight; `turn x y angle` in the file (`CE_TURNS` 16, `struct cl_turn_at`: the middle of the house, radians) says how it stands.
* Building (`cl_map_design`): `ce_turns_take` lifts each turned house (its balconies, cellar, furniture, things, enemies, roof) into a design of its own
  and leaves land; `ce_turns_cut` cuts the turned shape out of the ground; the house's sectors are made as ever and then turned (`turn_specs`, `turn_weld`).
  A roof's floor slopes along x too (`cl_sector.slope_x`).
* It turns only onto land and water, and not at all if its cellar reaches out from under it. Carried, its straight footprint too must be on land.
* The editor shows it turned; a press inside maps the pointer back into the straight house, so rooms, things and furniture are edited as before.
* The floor textures do not turn with the house. Not tried by playing on a real screen.

## The editor's help

The Tools card has a "? Help" button (`CED_HELP`). While the help is up the Tools card is not drawn (`ced.covered`): both would use the one card
window, which then jumped between them every frame.

F1 or "?" in the editor opens pages of its own (`client/cellaredithelp.h`, `wlhelp.h`, `a->ed_help`); in the game they open the game's. A feature of the
editor needs its line in those pages.
