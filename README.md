# WorldCraft2

A world editor for the October 1999 Asheron's Call, written in C for Windows. Shape the land of the original
world, or **make a world of your own**: choose its size, where players start and which server it runs on, then
host it and play in it with the original game.

![WorldCraft2 showing a village and its landscape](docs/images/overview.png)

## Watch it

* **[Two-minute lesson](https://github.com/Amad1-cyber/WorldCraft2/releases/latest/download/WorldCraft2-lesson.mp4)**: make your own world, shape it and host it.
* **[Three-minute tour](https://github.com/Amad1-cyber/WorldCraft2/releases/latest/download/WorldCraft2-tour.mp4)**: the editor's tools one by one.

## What it does

* Draws all 65,025 landblocks with the game's own ground textures, roads, scenery, models and sky.
* Sculpts and paints the land, places and moves objects and creature spawns, and edits the sky and weather.
* **Creates new worlds**: width and length, rolling hills, flat, island or mountains, a start point you click
  on the map, and a server of its own with its own database.
* Keeps your edits apart from the game until you press **Update game world**, which checks every record it
  writes, backs up what it replaces and can be undone.
* Signs users in: an admin, and side editors who can edit and save but not change the game.

| Create your own world | A new world in the editor | The same world in the game |
|---|---|---|
| ![The create-world window](docs/images/create-world.png) | ![A new island in the editor](docs/images/new-world.png) | ![A character standing on the new island](docs/images/in-game.png) |

![Painting snow on the land](docs/images/paint.png)

## Get it

Download `WorldCraft2.zip` from the [latest release](https://github.com/Amad1-cyber/WorldCraft2/releases/latest),
unpack it into a folder of its own and run `WorldCraft2.exe`. You need:

* 64-bit Windows 10 or 11 with OpenGL graphics;
* your own copy of the October 1999 Asheron's Call game files, `cell.dat` and `portal.dat` (and `client.exe`
  and `ZTicketC.dll` to play). **No game files are included.** The first start asks where they are.

The first start also creates your admin sign-in.

## Make a world and host it

1. Open the **World** tab and press **Create your own world**.
2. Give it a name, a width and length (2 to 250 landblocks of 192 m), a kind of land and ground.
3. Click the map where new players should start, and choose a server of its own with a game port.
4. When it opens, press **Start server**, then **Play**. A new account name makes a new account.

Friends on your network need a copy of the world's `client` folder and connect to your computer's address on
the game port (tick **Others on my network can join**).

**Hosting needs a server.** Put a working [AC1999](https://gitlab.com/adamplumb/ac1999) server in a
`local-server` folder beside WorldCraft2: `Server\` (with `Bin\GDLEnhanced.exe` and its data), `mariadb\` (a
MariaDB), `database.ini`, `database-admin.ini` and `database\` (its world database). WorldCraft2 only reads
that database, to copy the creature and item definitions into the new world's own. Without it you can still
make a world's game files and edit them.

## Good to know

* Land made with Create your own world has been checked in the game. Objects placed with the editor have not
  been checked there yet, so try a small change first.
* The in-game map is a painted picture in the game files, so it still shows the original continent.
* Except in a world you made, the game's files are shared by every server you play: terrain you change shows
  on all of them.

Everything the editor does, feature by feature, is in [editor/EDITOR.md](editor/EDITOR.md).

## Build it

With Visual Studio's C++ build tools installed:

```
editor\build.cmd
```

This writes `WorldCraft2.exe` into the folder above `editor`. `WorldCraft2.exe --selftest` checks the editor
against your game files without changing them.

## About

Created by **A-Mad Studio / Othman Creativity**.

WorldCraft2 is a fan-made tool. It is not affiliated with or endorsed by the makers or owners of Asheron's
Call, and contains none of the game's files.
