# WorldCraft2

A world editor for the October 1999 Asheron's Call world, written in C (Win32 and OpenGL, no other
libraries). It reads the game's own `cell.dat` and `portal.dat`, shows the land the way the game draws
it, and lets you change the land, the placed objects, the creature spawns and the sky.

Download a release, or build it with `editor\build.cmd` (it needs Visual Studio's C++ tools); the build
writes `WorldCraft2.exe` into the folder above `editor`. It uses `compat-client\cell.dat` and `portal.dat`
if they are there (as in the AC1Mod folder), or the same two files beside the program, and otherwise asks
for your game folder once.

## Signing in

WorldCraft2 asks two things before it opens.

* **Which world** to work on. The list is in `editor\worlds.ini`, written on the first start with two
  entries: the game files on their own, and a LAN world whose database login is expected at
  `local-server\database-admin.ini` (it only appears if that file exists). Add a server by copying the LAN
  section: its MariaDB options file, client program, port and database name. The world decides which
  database the placed objects and spawn cells come from, and which one an update may write. `live=1` marks a
  world other people play on: it asks before opening and twice before writing. `update=0` keeps its database
  read-only (Export still writes the SQL).
* **A user name and password.** There are two kinds of user:
  * an **admin** does everything, including updating the game and its server database;
  * a **side editor** edits, saves and exports, but cannot update or restore the game. An admin applies
    their work with File, Merge another saved world.

  The first start creates the admin (a password of at least 8 characters). The admin adds side editors with
  File, Add a side editor (a PIN of at least 4 characters). The name is in the title bar and in every backup.
  Only salted, slow hashes are kept, in `editor\account.ini`; delete that file to start again.

"Keep this computer activated" leaves `editor\activation.dat`, tied to the computer and Windows user, so
only the world is asked until File, Deactivate this computer (or Other user at sign-in). Five wrong tries close the program. This is a
lock on the editor's door, not protection against someone who can already change files on the disk. The test
modes (`--selftest`, `--shot`, `--smoke`) do not sign in, and they refuse to update or restore anything but a
scratch copy of the game with its own scratch database.

## What it shows

* **The land.** All 65,025 landblocks, with the game's real ground textures, the same blend masks the game
  uses where one ground type meets another (corner and side masks), cobblestone roads, and the detail
  textures. The way each cell is cut into two triangles follows the game's own rule.
* **Scenery.** The trees, rocks and plants that the client makes up from each corner's ground type and
  scenery slot. WorldCraft2 runs the same recipe as the client (the same random numbers, displacement,
  size, turn, slope rule), so the forest is the one you see in the game. Painting a different scenery slot
  changes it. Two details are approximations: the road test (a distance rule, not the client's exact
  shapes) and which cells count as holding a building (the bounds of each building).
* **Placed things.** Static objects and buildings from the landblock records, and, when the chosen world's
  database is running, the server's placed objects and its creature spawn cells (180,760 of them in the
  release data). The database is written only by Update game world and Restore.
* **The sky.** The game's day keyframes for each of its 11 weather groups: sun, ambient light, fog and
  colors. The viewport lights the world from them.

Models are drawn with the game's own textures and palettes, with leaves and grates cut out as in the
game. Animation, particle effects (smoke, spell glows) and the insides of buildings are not drawn.

## Working

Right mouse button and `W A S D` fly, the wheel zooms, `Alt` and the left button orbit, `F` frames what is
selected. `Q W E R` choose select, move, turn and scale. `F1` or `Ctrl+P` opens a palette of every action,
and the console (`` ` ``) runs the same commands, so anything can be scripted (`run name` runs
`editor\scripts\name`). `F4` shows four panes, `F5` walks on the land, `F9` takes a screenshot. The
tabs on the right hold the outliner, properties, an asset browser with 3D thumbnails, the land tools
and ground types (with their real textures), the sky, view options, the world (saving and updating), checks and history,
a map, and the list of what the editor does.

`WorldCraft2.exe --shot out.bmp 1920 1080 --do "goto 32544 34640; panel 3"` draws one frame offscreen and
exits. `WorldCraft2.exe --selftest` checks the editor's data layer against the real files.

## Create your own world

File, Create your own world (or the button on the World tab), for an admin. You choose:

* a **name**;
* the **width and length** of the land, from 2 to 250 landblocks (192 m each);
* the **land** (rolling hills, flat, island, mountains) and its **ground** (grassland, lush forest, desert,
  snow). Another shape tries a different one;
* **where new players start**, by clicking the map. They appear there whichever starting town they pick when
  they make a character;
* the **server** it belongs to: a new server of its own on this computer (a game port; the server uses the
  next one too), closed or open to your network, or no server yet (game files only).

The world gets a folder of its own under `%LOCALAPPDATA%\WorldCraft2\worlds`: a copy of your game with the
new `cell.dat` (deep sea everywhere else, none of the old objects) and `portal.dat` (the start), a copy of the
server in `local-server` with its settings, and a MariaDB of its own holding the creature, item and spell
definitions of your LAN world (which is only read) with nothing placed. Your other worlds are not changed.
A world with a server takes about 500 MB.

It appears in the list at sign-in. Its World tab has **Start server**, **Stop**, **Play** (a new account name
makes a new account), **Others on my network can join**, **Move the start** and **Open its folder**. Update
game world changes that world's own files, server and database, and its saves, exports and backups stay in
its folder. Friends on your network need a copy of the world's `client` folder (the game with this world's
land) and connect to your computer's address on the game port; Windows asks to allow the server the first
time. To delete a world, stop its server, delete its folder and its section in `editor\worlds.ini`.

The server needs `local-server` (the server kit of the AC1 Mod folder). The in-game map is a painted picture
in the game files, so it still shows the original continent.

## Saving, exporting and updating the game world

Your edits live in the editor, apart from the game, until you ask otherwise.

* **Save world** (`Ctrl+S`) keeps every edit, layer and bookmark in one file under `editor\out\projects`.
  It does not change the game. Autosave keeps a copy every few minutes and offers it back after a crash.
* **Export world files** writes a modified `cell.dat`, a `portal.dat` if you changed the sky, a SQL file
  (and the SQL that undoes it), `markers.csv` and a README to `editor\out\export`. It does not change the game.
* **Update game world** (`Ctrl+U`, or the World tab) puts your edits into the game: its `cell.dat` and
  `portal.dat`, and the database of the world you signed in to. It:
  * refuses to run while the game is open, or if the game files changed since WorldCraft2 read them;
  * asks you to confirm, naming the world and saying what will change;
  * writes the new files aside, reads them back and checks every record: the edited ones hold exactly what
    was written and every other one is byte for byte as before. A file that fails is thrown away;
  * applies the database part first, as one transaction, so it is applied whole or not at all;
  * backs up every file it replaces, and the SQL that undoes the database part, to `editor\backups`;
  * restarts WorldCraft2 on the updated world. Anything it left out stays in `editor\out\export`.
* **Restore** (World tab, `restore N`) takes an update back: the files return byte for byte and the
  database changes are undone. Database changes can only be taken back while signed in to the world they
  were made on.

Except in a made world, the game's files are shared by every server you play, so terrain you edit shows on
all of them, including ones whose server does not have your changes. A server needs a restart to see changed
objects.

An early version damaged `cell.dat` when it saved placed objects (its directory pages cover several small
blocks). That is fixed; `WorldCraft2.exe --selftest` now rewrites hundreds of records in copies of both
archives and checks every one, and WorldCraft2 says so at start if a file it reads is damaged. The land of a
new world has been checked inside the game; objects placed with the editor have not yet been, so try a small
change first.

## Files WorldCraft2 writes

Everything is under `editor\` unless you press Update game world: `out\projects`, `out\export`,
`out\heightmaps`, `out\maps`, `out\shots`, `out\versions`, `out\session` (autosave), `backups`,
`prefabs`, `shortcuts.ini`, `worlds.ini`, `account.ini`, `activation.dat`, `game.ini`, `editor.log`. Made
worlds are under `%LOCALAPPDATA%\WorldCraft2\worlds`.

## What the 150 requested features come to

150 features were asked for. 53 are done, 36 partly, 8 are done in the form
the 1999 game allows (the note says how), 11 are editor annotations that the game does nothing with
(markers, exported to `markers.csv`), and 42 do not exist in the 1999 game at all (no lightmaps, no
navigation mesh, no post-processing, and so on), so they are not faked.

### Terrain and landscape (1-25)

| # | Feature | Status | What it is here |
|---|---|---|---|
| 1 | Heightmap sculpting (raise, lower, smooth, flatten) | Done | Raise, Lower, Smooth and Flatten brushes with radius, strength and falloff. The game stores each corner's height as one of 256 table steps, so heights snap to those steps. |
| 2 | Cliff and terrace generation | Partly | The Terrace tool steps ground into plateaus and the Mesa stamp raises cliffs. There is no automatic cliff generator. |
| 3 | Hydraulic and thermal erosion simulation | Partly | A thermal erosion brush, and an Erode button per landblock, slide steep ground downhill. There is no hydraulic (water flow) simulation. |
| 4 | Multi-layer terrain material painting | Mapped | The game gives each terrain corner one ground type (27 of them), a road bit and a scenery slot, not stacked layers. Paint, Road and Scene slot tools set exactly those, and the view blends them with the game's own corner, side and road masks. |
| 5 | Slope and height auto-texturing rules | Done | Auto texture, at the cursor or over a landblock: steep ground becomes rock, high flat ground snow, low ground sand, the rest a mix of grasses by noise. The view shows the result with the real ground textures. |
| 6 | Terrain hole / cave carving | Not applicable | cell.dat terrain has no hole mask. Caves and dungeons are separate interior cells that this editor does not author. |
| 7 | Terrain tessellation and level-of-detail (LOD) controls | Partly | Ground within a set distance is drawn with every texture and blend, farther land at a quarter of the detail in the textures' average color, and a view mode colors the two. The game's own detail levels are fixed and not editable. |
| 8 | Foliage and grass instancing brushes | Mapped | The game grows trees, rocks and plants itself from each corner's scenery slot, using a fixed pseudo-random recipe. WorldCraft2 runs that same recipe so you see the same forest, and the Scene slot tool changes it. The Scatter brush places real objects on top. |
| 9 | Wind sway parameters for foliage | Not applicable | The 1999 renderer has no wind. |
| 10 | Procedural tree and rock placement rules | Partly | Scatter and Spline place from a palette of assets with density, turn and size jitter and slope alignment. There is no rule graph. |
| 11 | Biome painting and blending | Partly | Soft-edged ground painting and Auto texture blend ground types. There are no named biome presets. |
| 12 | Water plane and river spline placement | Partly | Water is a ground type (WaterRunning, WaterShallowSea, WaterDeepSea and so on), painted with the Paint tool. There is no river spline tool. |
| 13 | Shoreline foam and depth-based shader controls | Not applicable | No shoreline shader exists in the 1999 game. |
| 14 | Sub-surface and underwater fog zones | Not applicable | Fog is global and set per weather keyframe. There are no underwater zones. |
| 15 | Decal projection onto terrain and meshes | Not applicable | The game has no decal system. |
| 16 | Terrain stamps and height brushes | Done | Seven stamps (hill, crater, mesa, ridge, dunes, volcano, pit) with radius and height, plus the height brushes. |
| 17 | World partition / grid streaming tiles | Mapped | The world already is a 255 x 255 grid of landblocks that the client streams. The editor shows the grid and works per landblock. There is nothing to configure. |
| 18 | Terrain collision mesh generation | Not applicable | The game derives ground collision from the terrain itself. There is no separate mesh to generate. |
| 19 | Heightmap import and export (RAW, PNG, EXR) | Partly | RAW 16-bit export and import, PNG 16-bit export, and BMP import. There is no EXR. |
| 20 | Vertex color painting on meshes and terrain | Not applicable | The game has no vertex colors. The color of the land comes from the ground type. |
| 21 | Rock cluster scattering with random scale/rotation | Done | The Scatter brush places clusters with random turn and size from the palette, and avoids overlapping. |
| 22 | Path and road flattening along splines | Done | The Spline tool in Road mode flattens the land along the path and paints the road bit across the width, with a smooth edge. |
| 23 | Snow, moss, or sand accumulation by normal angle | Done | Auto texture picks snow by height on flat ground, sand at low ground, rock by steepness, lush grass by noise. |
| 24 | Terrain hole masks for tunnels and basements | Not applicable | Same as 6: terrain has no hole mask in the 1999 data. |
| 25 | Minimap and top-down height preview | Done | A world map with hillshading you can click to fly anywhere, a minimap in the viewport, a height shading mode, and map and heightmap export. |

### Architecture, props and placement (26-50)

| # | Feature | Status | What it is here |
|---|---|---|---|
| 26 | Snap-to-grid with customizable increments | Done | Grid snapping with any step (default 2 m) for moves, a turn step and a scale step. |
| 27 | Snap-to-surface and normal alignment | Done | Snap to the ground while moving, Drop to ground, and Follow the slope to tilt objects to the land. |
| 28 | Snap-to-socket / modular connector snapping | Partly | Socket snapping pulls a moved object onto the origin, top or corner of a nearby object (within 3 m). There are no authored connector points. |
| 29 | Transform gizmos (translate, rotate, scale) | Done | Move, Rotate and Scale gizmos with axis and plane handles. The game does not store a scale for placed objects, so scale is a preview and is flagged when exporting. |
| 30 | Local, world, and parent coordinate spaces | Done | World, Local and Parent spaces (Parent uses the linked parent object). |
| 31 | Pivot point editing and temporary pivot placement | Partly | Pivot at the center of the selection, the first object, or the 3D cursor. A pivot cannot be dragged freely. |
| 32 | Random scale, rotation, and yaw jitter on placement | Done | Turn jitter and size jitter when placing or scattering, and a Jitter command for position, turn and size of a selection. |
| 33 | Brush-based prop scattering | Done | The Scatter brush, with palette, density, radius and jitter. |
| 34 | Spline-based repeating meshes (fences, walls, rails) | Done | The Spline tool repeats the chosen asset (or the palette) along a path at a set spacing, turned to follow it. |
| 35 | Procedural building or wall generators | Partly | Duplicate along a line, grid or circle, and Spline walls build rings and fences from existing pieces. A real building has interior cells that this editor cannot author. |
| 36 | Prefab / blueprint nesting and overrides | Partly | Save the selection as a prefab file and place it anywhere. There is no nesting or per-instance override. |
| 37 | Layer and outliner hierarchy grouping | Done | Layers (show, lock, color, select) and an Outliner with search, and groups. |
| 38 | Selection filters by type, tag, or material | Partly | Filter by kind and layer, and search by name or tag. There is no material filter. |
| 39 | Box, lasso, and paint selection tools | Done | Box select, Alt-lasso, and a paint-select brush, with Shift to add and Ctrl to toggle. |
| 40 | Group, lock, hide, and isolate object states | Done | Group, Ungroup, Lock, Unlock, Hide, Isolate and Show all. |
| 41 | Duplicate along line, grid, or circle | Done | Duplicate along a line (east or north), a grid, or a circle. |
| 42 | Mirror and symmetry placement tools | Partly | Mirror the selection east-west or north-south across its pivot. There is no live symmetry mode. |
| 43 | Drop-to-floor / ground alignment shortcut | Done | Drop to ground (End). |
| 44 | Collision hull and convex decomposition setup | Not applicable | Collision comes from the model in portal.dat and cannot be edited. The View tab can draw each model's bounding box. |
| 45 | Per-instance material or tint overrides | Not applicable | A placement record holds a model, a position and a turn only. There are no material or tint fields. |
| 46 | Custom asset metadata and tags | Partly | Any object can carry a tag, which is searchable and saved in the project. Tags are exported only for markers (in markers.csv). |
| 47 | Asset browser with search, filters, and thumbnails | Done | Browse the models used in the world, the server's object classes (with live 3D thumbnails) and prefabs, with search. |
| 48 | Drag-and-drop asset instantiation from browser | Done | Drag a model or class from the Assets list into the viewport to place it. |
| 49 | Replace selected actors with another asset | Done | Replace selection swaps the model or class of the selected objects. |
| 50 | Batch transform and property editing | Done | Edit position, turn, scale, layer and tag of a whole selection at once, and move, drop, jitter or snap it together. |

### Lighting, atmosphere and post-processing (51-75)

| # | Feature | Status | What it is here |
|---|---|---|---|
| 51 | Directional sun/moon light with time-of-day angle control | Done | The Sky tab edits the sun's heading, height and strength for each keyframe of a weather, and a time-of-day slider moves the sun in the viewport. The game has no moon light. |
| 52 | Sky atmosphere and volumetric cloud layers | Not applicable | The sky is a painted dome chosen by the weather. The viewport shows an approximation from the keyframe colors. |
| 53 | Exponential height fog and volumetric fog boxes | Mapped | The game has linear fog with a start, an end and a color per keyframe. All three are editable and shown in the viewport. |
| 54 | Point, spot, and rect area lights | Not applicable | The 1999 game has no placeable lights. |
| 55 | IES light profile assignment | Not applicable | No IES profiles in the 1999 game. |
| 56 | Shadow bias, penumbra, and cascade distance tuning | Not applicable | No shadow settings exist in the game. |
| 57 | Baked lightmap generation and texel density view | Not applicable | The game has no lightmaps. |
| 58 | Real-time global illumination (GI) settings | Not applicable | The game has no global illumination. |
| 59 | Reflection capture probes (box and sphere) | Not applicable | The game has no reflection probes. |
| 60 | Lightmap importance volumes | Not applicable | The game has no lightmaps, so no importance volumes. |
| 61 | Post-process volumes (bloom, color grading, vignette) | Not applicable | The game has no post-processing. Graphics add-ons can do it outside the game files. |
| 62 | Exposure compensation and auto-exposure bounds | Partly | An exposure slider brightens the editor viewport only. It is not saved or exported. |
| 63 | Depth of field focal distance and aperture controls | Not applicable | No depth of field in the game. |
| 64 | Motion blur and chromatic aberration toggles | Not applicable | No motion blur or chromatic aberration in the game. |
| 65 | Lookup table (LUT) color grading assignment | Not applicable | No color grading LUTs in the game. |
| 66 | Emissive material bloom and lighting contribution | Not applicable | The game has no bloom. |
| 67 | Daylight cycle keyframing or curve editing | Done | Edit the game's own day keyframes (start time, sun, ambient, fog, colors), scrub the time, or run the day. Exporting writes them into a copy of portal.dat. |
| 68 | Weather presets (rain, fog, storm, clear) | Done | The region's 11 weather groups are selectable and every keyframe of each is editable. |
| 69 | Wind direction and gust strength zones | Not applicable | No wind in the game. |
| 70 | Light channel / layer masking per object | Not applicable | No light channels in the game. |
| 71 | Static vs. stationary vs. movable light mobility | Not applicable | No light mobility in the game. |
| 72 | Shadow-casting toggles per mesh or light | Not applicable | No shadows are cast by placed objects in the game. |
| 73 | Ambient occlusion intensity and radius controls | Not applicable | No ambient occlusion in the game. |
| 74 | Lens flare and god-ray parameters | Not applicable | No lens flare or god rays in the game. |
| 75 | Lighting build error and overlap diagnostics | Not applicable | There is no lighting build to diagnose. |

### Navigation, AI and gameplay logic (76-100)

| # | Feature | Status | What it is here |
|---|---|---|---|
| 76 | NavMesh generation and rebuilding | Not applicable | The 1999 game has no navigation mesh. Creatures move over the terrain and cells directly. |
| 77 | NavMesh modifier volumes (walkable, blocked, cost) | Annotation | An Obstacle marker volume can be placed and is exported to markers.csv. The game does nothing with it. |
| 78 | NavLink / jump-down / ladder connection points | Not applicable | No navigation links exist in the game. |
| 79 | AI patrol spline and waypoint paths | Annotation | Patrol point markers can be placed and are exported to markers.csv. The game has no patrol system to read them. |
| 80 | Spawn points for players, enemies, and vehicles | Done | Creature spawns are drawn per 24 m cell from the server's own encounter table, and can be added, removed and exported as SQL. Player start and vehicles are not part of the world data. |
| 81 | Trigger volumes (box, sphere, capsule, custom shape) | Annotation | Trigger volume markers (spheres) are exported to markers.csv. The game has no volume triggers. |
| 82 | Level streaming volumes and load/unload triggers | Not applicable | The client already streams landblocks around the player. There are no streaming volumes. |
| 83 | Audio volumes and reverb zone overrides | Annotation | Audio volume markers are exported to markers.csv. Real sound sources can be placed as server object classes. |
| 84 | Sound emitter placement with attenuation falloff | Mapped | Sound emitters are server object classes that can be placed from the Classes list. Falloff is part of the class, not the placement. |
| 85 | Interactive object states (doors, switches, levers) | Partly | Doors, switches and levers are server object classes that can be placed, moved and removed. Their states are server properties that this editor does not edit. |
| 86 | Event / sequence timeline triggers in-world | Not applicable | The game has no in-world timelines. |
| 87 | Checkpoint and respawn anchor placement | Mapped | Respawn anchors are lifestones, which are server object classes that can be placed from the Classes list. |
| 88 | Loot / pickup spawner tables | Annotation | Loot spawner markers go to markers.csv. Real loot generators are server object classes that can be placed. |
| 89 | Destructible prop fracture and health settings | Not applicable | The 1999 game has no destructible props. |
| 90 | Physics constraint and motor placement | Not applicable | No physics constraints in the game. |
| 91 | Gravity override volumes (zero-G, low-G, directional) | Annotation | Gravity volume markers are exported to markers.csv. The game does nothing with them. |
| 92 | Kill / out-of-bounds volumes | Annotation | Kill volume markers are exported to markers.csv. The game does nothing with them. |
| 93 | Camera rail and fixed-camera volume placement | Annotation | Camera rail points are exported to markers.csv. The game has no camera rails. |
| 94 | Cutscene actor markers and camera anchors | Annotation | Cutscene markers are exported to markers.csv. The game has no cutscenes. |
| 95 | Gameplay tag assignment on world entities | Partly | Any object can carry a tag. Tags are exported only for markers. |
| 96 | Variable overrides per placed instance | Partly | Markers carry a radius and a tag. The game's placement records have no per-instance variables. |
| 97 | Dependency graphs or node links between actors | Partly | Placed objects can be linked to a parent object (the server's real link table), edited in Props and exported as SQL. There is no node graph view. |
| 98 | Quest / objective marker placement | Annotation | Quest marker pins are exported to markers.csv. The game has no quest markers in the world. |
| 99 | Cover point and tactical vantage markers | Annotation | Cover point markers are exported to markers.csv. The game has no cover system. |
| 100 | Dynamic obstacle carving in NavMesh | Not applicable | There is no navigation mesh to carve. |

### Viewport, cameras and navigation (101-125)

| # | Feature | Status | What it is here |
|---|---|---|---|
| 101 | Free-fly WASD + mouse look camera | Done | Hold the right mouse button and use W A S D to fly, Q and E for down and up, Shift to go fast, and the wheel to change speed. |
| 102 | Orbit around selection (Alt + drag) | Done | Alt and left drag orbits around the point under the mouse. |
| 103 | Focus / frame selected object shortcut | Done | F frames the selection (or the point under the mouse). |
| 104 | Bookmarked camera viewpoints (Ctrl + number) | Done | Ctrl+1 to Ctrl+9 set a bookmark, Alt+1 to Alt+9 jump to it, or use the View tab. |
| 105 | Orthographic views (top, front, side, bottom) | Partly | Top, front and side views. There is no bottom view. |
| 106 | Multi-pane viewport layouts | Done | Four panes (perspective, top, front, side) with F4. |
| 107 | Camera field-of-view (FOV) and speed sliders | Done | Field of view and fly speed sliders in the View tab. |
| 108 | Wireframe, unlit, lit, and buffer visualization modes | Done | Lit, unlit, wireframe, and buffer views: height, ground type, slope, scenery slot, roads. |
| 109 | Collision, NavMesh, and bounds overlay toggles | Partly | Bounding box overlay only. The game has no navigation mesh and collision cannot be shown separately. |
| 110 | Light complexity and shader complexity heatmaps | Mapped | An object density per landblock heatmap stands in for complexity. The game has no shaders to measure. |
| 111 | Overdraw and quad-overdraw visualization modes | Done | An Overdraw view mode that adds up how many layers are drawn at each pixel. |
| 112 | LOD color-coding view mode | Done | A Detail levels mode that colors full and reduced detail landblocks. |
| 113 | Ruler / distance measurement tool | Done | The Ruler tool measures distance in meters, cells and landblocks, and the height difference. |
| 114 | Protractor / angle measurement tool | Done | The Angle tool measures the angle between three points. |
| 115 | Grid visibility and axis indicator toggles | Done | Landblock grid, cell grid and axis indicator toggles. |
| 116 | Safe-frame / aspect-ratio overlay guides | Done | Safe frames for 16:9, 4:3 (the game's), square and 21:9. |
| 117 | High-resolution screenshot capture | Done | F9 saves the view as a bitmap. The command line version WorldCraft2.exe --shot out.bmp 3840 2160 renders any size up to 4096. |
| 118 | Play-In-Editor (PIE) instant test launch | Partly | Play mode walks you over the terrain inside the editor with F5. It does not start the game. |
| 119 | Possess / eject camera during PIE testing | Partly | F5 or Esc ejects from Play mode back to the free camera. |
| 120 | Simulate physics / AI without player possession | Not applicable | The editor does not simulate physics or creatures. The game server does that. |
| 121 | Multiplayer client window spawning in PIE | Not applicable | Run the real game client against the LAN server to test multiplayer. The editor does not spawn clients. |
| 122 | Live property tweaking while running PIE | Partly | Edits stay live while walking in Play mode, but nothing in the editor reacts to objects (no collision with them). |
| 123 | Keep PIE actor changes option | Mapped | There is no separate play copy. Every edit is kept. |
| 124 | Frame rate, draw call, and memory HUD stats | Partly | Frames per second, render time, triangles, landblocks and objects drawn. There are no draw call or memory counters. |
| 125 | Console command bar inside the editor | Done | The console (`) runs every command, scripts, goto, set, find, bind and help. |

### Workflow, collaboration and optimization (126-150)

| # | Feature | Status | What it is here |
|---|---|---|---|
| 126 | Undo and redo history stack | Done | 200 steps of undo and redo, with a clickable history. Sky edits are not part of undo. |
| 127 | Auto-save and crash recovery snapshots | Done | Autosave every few minutes and recovery after a crash, offered on the next start. |
| 128 | Source control integration (check-out, lock, diff, submit) | Partly | Projects are plain files, and Save a numbered version keeps a history in editor\out\versions. Use git on that folder for real source control. |
| 129 | Per-actor or per-layer file checkout (for multi-user editing) | Partly | Objects and whole layers can be locked. There is no multi-user checkout. |
| 130 | Level merge / conflict resolution tools | Partly | Merge another project in. Where both changed the same thing, the merged project wins and a count is reported. |
| 131 | World bounds and playable area limits | Done | The world is fixed at 255 x 255 landblocks. The check flags anything placed outside it. |
| 132 | Occlusion culling baking and visibility volumes | Not applicable | The game has no occlusion culling. |
| 133 | HLOD (Hierarchical Level of Detail) cluster generation | Not applicable | The game has no HLOD. |
| 134 | Instance merging / static batching tools | Partly | Remove duplicates deletes objects stacked at the same place. The game has no instancing. |
| 135 | Texture streaming pool size and budget checks | Not applicable | The game has no texture streaming pool. |
| 136 | Missing reference and broken link finder | Done | The check finds models that cannot be read, classes missing from the database, and links to parents that are gone. |
| 137 | Unused asset / orphaned actor detector | Partly | The check counts server classes that nothing places. It does not list unused models. |
| 138 | World validation / lint rules (naming, budgets, collisions) | Done | The check lists buried, floating, duplicate, out of range and scaled objects. |
| 139 | Scene / level template creation | Partly | Prefabs and console scripts stand in for templates. There are no level templates. |
| 140 | Sub-level / additive level loading | Partly | Layers can be shown and hidden like sub-levels. The game's world is one level. |
| 141 | Custom editor tool / brush scripting support | Partly | Console scripts (run name) and custom shortcuts. There is no brush scripting. |
| 142 | Python or editor utility script execution | Partly | Plain text scripts of console commands in editor\scripts. The editor is C, so there is no Python. |
| 143 | Hot-reload for scripts, shaders, and materials | Partly | Empty the model cache to re-read models. There are no shaders or materials to reload. |
| 144 | Minimap / world overview navigation widget | Done | The minimap in the corner of the viewport and the Map tab. |
| 145 | Comment / note pins placed directly in the world | Done | Comment pin markers can be placed anywhere, with names, shown in the viewport and exported to markers.csv. |
| 146 | Color-coded folder and actor labels | Done | Every layer has a color shown in the outliner and on markers. |
| 147 | Export / bake level to runtime package | Done | Export writes a modified cell.dat, portal.dat (if the sky changed), a SQL file for the server's database, markers.csv and a README, into editor\out\export without touching the game. Update game world applies it, with backups and a Restore. |
| 148 | Coordinate readout (X, Y, Z position, rotation, scale) | Done | Cursor position in meters, in game coordinates (like 42.1N, 33.6E), landblock and cell, plus the selection's position, turn and scale in Props. |
| 149 | Quick search / command palette for actions and actors | Done | F1 or Ctrl+P opens a palette of every action, and Find selects objects by name. |
| 150 | Customizable keyboard shortcuts and layout presets | Partly | Shortcuts can be changed with bind and are kept in editor\shortcuts.ini. Layouts are one pane or four panes. |
