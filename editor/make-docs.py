"""Writes editor/EDITOR.md from features.tsv (the list of what WorldCraft2 does for each of the 150
requested features). Run it after changing a status: python editor/make-docs.py"""
from collections import Counter
from pathlib import Path

here = Path(__file__).parent
rows = [line.split("\t") for line in (here / "features.tsv").read_text(encoding="utf-8").splitlines() if line.strip()]
count = Counter(r[3] for r in rows)
areas = {}
for number, area, name, status, note in rows:
    areas.setdefault(area, []).append((int(number), name, status, note))

titles = {"Terrain": "Terrain and landscape (1-25)", "Props": "Architecture, props and placement (26-50)",
          "Lighting": "Lighting, atmosphere and post-processing (51-75)", "Gameplay": "Navigation, AI and gameplay logic (76-100)",
          "Viewport": "Viewport, cameras and navigation (101-125)", "Workflow": "Workflow, collaboration and optimization (126-150)"}

text = f"""# WorldCraft2

A world editor for the October 1999 Asheron's Call world, written in C (Win32 and OpenGL, no other
libraries). It reads the game's own `cell.dat` and `portal.dat`, shows the land the way the game draws
it, and lets you change the land, the placed objects, the creature spawns and the sky.

Download a release, or build it with `editor\\build.cmd` (it needs Visual Studio's C++ tools); the build
writes `WorldCraft2.exe` into the folder above `editor`. It uses `compat-client\\cell.dat` and `portal.dat`
if they are there (as in the AC1Mod folder), or the same two files beside the program, and otherwise asks
for your game folder once.

## Signing in

WorldCraft2 asks two things before it opens.

* **Which world** to work on. The list is in `editor\\worlds.ini`, written on the first start with two
  entries: the game files on their own, and a LAN world whose database login is expected at
  `local-server\\database-admin.ini` (it only appears if that file exists). Add a server by copying the LAN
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
  Only salted, slow hashes are kept, in `editor\\account.ini`; delete that file to start again.

"Keep this computer activated" leaves `editor\\activation.dat`, tied to the computer and Windows user, so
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
`editor\\scripts\\name`). `F4` shows four panes, `F5` walks on the land, `F9` takes a screenshot. The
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

The world gets a folder of its own under `%LOCALAPPDATA%\\WorldCraft2\\worlds`: a copy of your game with the
new `cell.dat` (deep sea everywhere else, none of the old objects) and `portal.dat` (the start), a copy of the
server in `local-server` with its settings, and a MariaDB of its own holding the creature, item and spell
definitions of your LAN world (which is only read) with nothing placed. Your other worlds are not changed.
A world with a server takes about 500 MB.

It appears in the list at sign-in. Its World tab has **Start server**, **Stop**, **Play** (a new account name
makes a new account), **Others on my network can join**, **Move the start** and **Open its folder**. Update
game world changes that world's own files, server and database, and its saves, exports and backups stay in
its folder. Friends on your network need a copy of the world's `client` folder (the game with this world's
land) and connect to your computer's address on the game port; Windows asks to allow the server the first
time. To delete a world, stop its server, delete its folder and its section in `editor\\worlds.ini`.

The server needs `local-server` (the server kit of the AC1 Mod folder). The in-game map is a painted picture
in the game files, so it still shows the original continent.

## Saving, exporting and updating the game world

Your edits live in the editor, apart from the game, until you ask otherwise.

* **Save world** (`Ctrl+S`) keeps every edit, layer and bookmark in one file under `editor\\out\\projects`.
  It does not change the game. Autosave keeps a copy every few minutes and offers it back after a crash.
* **Export world files** writes a modified `cell.dat`, a `portal.dat` if you changed the sky, a SQL file
  (and the SQL that undoes it), `markers.csv` and a README to `editor\\out\\export`. It does not change the game.
* **Update game world** (`Ctrl+U`, or the World tab) puts your edits into the game: its `cell.dat` and
  `portal.dat`, and the database of the world you signed in to. It:
  * refuses to run while the game is open, or if the game files changed since WorldCraft2 read them;
  * asks you to confirm, naming the world and saying what will change;
  * writes the new files aside, reads them back and checks every record: the edited ones hold exactly what
    was written and every other one is byte for byte as before. A file that fails is thrown away;
  * applies the database part first, as one transaction, so it is applied whole or not at all;
  * backs up every file it replaces, and the SQL that undoes the database part, to `editor\\backups`;
  * restarts WorldCraft2 on the updated world. Anything it left out stays in `editor\\out\\export`.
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

Everything is under `editor\\` unless you press Update game world: `out\\projects`, `out\\export`,
`out\\heightmaps`, `out\\maps`, `out\\shots`, `out\\versions`, `out\\session` (autosave), `backups`,
`prefabs`, `shortcuts.ini`, `worlds.ini`, `account.ini`, `activation.dat`, `game.ini`, `editor.log`. Made
worlds are under `%LOCALAPPDATA%\\WorldCraft2\\worlds`.

## What the 150 requested features come to

{len(rows)} features were asked for. {count['Done']} are done, {count['Partly']} partly, {count['Mapped']} are done in the form
the 1999 game allows (the note says how), {count['Annotation']} are editor annotations that the game does nothing with
(markers, exported to `markers.csv`), and {count['Not applicable']} do not exist in the 1999 game at all (no lightmaps, no
navigation mesh, no post-processing, and so on), so they are not faked.

"""
for area in ["Terrain", "Props", "Lighting", "Gameplay", "Viewport", "Workflow"]:
    text += f"### {titles[area]}\n\n| # | Feature | Status | What it is here |\n|---|---|---|---|\n"
    for number, name, status, note in areas[area]:
        text += f"| {number} | {name} | {status} | {note.replace('|', '/')} |\n"
    text += "\n"
(here / "EDITOR.md").write_text(text.rstrip() + "\n", encoding="utf-8", newline="\n")
print(f"EDITOR.md written: {dict(count)}")
