# XCOM 2 Load Fix (GOG, base game)

Makes loading much faster in the GOG version of XCOM 2 **without** War of the Chosen.

Measured by stopwatch on one PC with a hard disk old HDD:

| | Without the fix | With the fix |
|---|---|---|
| Going to a mission | 3 min 15 s | about 1 min |
| Returning to the Avenger | 4 min 41 s | 55 s |

## Install

Download the zip from **Releases** and follow `README.txt` inside it.

## What the DLL does

The game loads `dinput8.dll` from its own folder. This one:

- changes the game's code **in memory only**: more loading time per frame, and no more
  recopying of the whole asset list for every campaign object;
- while a mission loads, stops drawing the 3D troop ship (menus, text and voices stay) and
  starts again when the map is ready. To know when, it **reads the text the game writes to
  its own log** (it is only looking for three lines: `LoadMap`, `LOADING MOVIE TIME` and
  `Finished building visibility map`). Set `SceneAuto=0` to turn this off. The picture always returns by itself after at most 60 seconds (`SceneTimeoutSec`);
- checks the F8 key (configurable) and, only while the picture is off, whether any key or
  mouse button is pressed, to bring the picture back. **It does not record keys** and keeps
  nothing; see `scene_frame` in `loadfix.c`;
- skips the game's harmless "Already In Octree" log warnings (about 10,000 per mission);
- copies the compiled shader cache from Documents to the game folder, because the game
  deletes the Documents copy when it starts;
- reads the Windows registry to find your Documents folder;
- writes `loadfix.log` next to the game;
- passes `DirectInput8Create` on to the real Windows `dinput8.dll`.

It contains no network code. With `Diag=1` (off by default) it also pauses the game's main
thread briefly once a second to record what it is doing.

It only patches one exact build of `XCom2.exe`. On any other build the code is left alone
(the shader cache copy still runs).

## Build it yourself

With 64-bit MinGW-w64:

    x86_64-w64-mingw32-gcc -shared -O2 -s -static-libgcc -o dinput8.dll loadfix.c dinput8.def -lwinmm -ladvapi32 -luser32

The releases are built by GitHub Actions from this source; see `.github/workflows/build.yml`.

## Credits

- [robojumper](https://robojumper.github.io/too-real/multitasking/) for describing the loader's time budget.
- [Terobyte's xcom2-wotc-loadfix](https://github.com/Terobyte/xcom2-wotc-loadfix), which inspired this project.
