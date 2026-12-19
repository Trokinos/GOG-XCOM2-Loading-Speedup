XCOM 2 Load Fix v1.1 - for the GOG version of the base game (no War of the Chosen)

Makes loading much faster. On one PC with a hard disk old HDD:
  going to a mission       3 min 15 s -> about 1 min
  returning to the Avenger 4 min 41 s -> 55 s

INSTALL    Close the game. Copy dinput8.dll and loadfix.ini next to XCom2.exe
           (for example C:\GOG Games\XCOM 2\Binaries\Win64\).
           If a dinput8.dll is already there, do not overwrite it.
UNINSTALL  Delete dinput8.dll, loadfix.ini, loadfix.log, and the LocalShaderCache-*.upk
           files in XComGame\CookedPCConsole in the game folder (copies made by the fix).

WHAT YOU WILL NOTICE
  - While a mission loads, the troop ship is no longer drawn: you see a dark screen with the
    briefing voice and text, and the picture comes back by itself a few seconds before
    "press a key to continue". This is what makes the loading fast. It switches off
    only for mission starts, not for saves or the return trip.
  - Pressing F8 switches the picture off/on by hand (also useful on the return trip).
    Any key press or click brings it back, and it always returns after 2 minutes.
  - To always see the troop ship, set SceneAuto=0 in loadfix.ini.
  - The animation is choppier during other loads. This is normal.

NOTES
  The game deletes its shader cache from Documents when it starts, so the fix copies it to the
  game folder first. It can take one or two sessions to apply.
  If mods show missing models or textures, set FixResources=0 in loadfix.ini.
  The fix only patches the exact XCom2.exe it was made for, SHA-256
  9c2d3b56f2edf6b6601e6cf6e0fccd9c98be0717e12db3f6229c17a698a941af
  loadfix.log says "unknown XCom2.exe build" if yours differs.
  No game file is modified. Some antivirus programs may flag an unsigned DLL.
  It checks for key presses only for F8 and, while the picture is off, to bring it back.
  It does not record or send anything.

say that it was tested on one PC, with an old HDD, the French-language GOG install
If you are using the gog version of XCOM2 without War of the Chosen and you don't see any improvement on the loading time of going into mission and returning , post a bug report with the loadfix.log so Claude AI will check what's wrong.

BUILD      x86_64-w64-mingw32-gcc -shared -O2 -s -static-libgcc -o dinput8.dll loadfix.c dinput8.def -lwinmm -ladvapi32 -luser32
CREDITS    Loader time budget described by robojumper (robojumper.github.io/too-real/multitasking/).
           Inspired by Terobyte's xcom2-wotc-loadfix (github.com/Terobyte/xcom2-wotc-loadfix).
