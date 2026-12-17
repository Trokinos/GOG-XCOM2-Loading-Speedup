XCOM 2 Load Fix v1.0 - for the GOG version of the base game (no War of the Chosen)

Makes loading much faster. On one PC with a hard disk:
  going to a mission      3 min 15 s -> 1 min 53 s
  returning to the Avenger 4 min 41 s -> 55 s

INSTALL    Close the game. Copy dinput8.dll and loadfix.ini next to XCom2.exe
           (for example C:\GOG Games\XCOM 2\Binaries\Win64\).
           If a dinput8.dll is already there, do not overwrite it.
UNINSTALL  Delete dinput8.dll, loadfix.ini, loadfix.log, and the LocalShaderCache-*.upk
           files in XComGame\CookedPCConsole in the game folder (copies made by the fix).
NOTES      The dropship animation is choppier while loading. This is normal.
           The game deletes its shader cache from Documents when it starts, so the fix
           copies it to the game folder first. It can take one or two sessions to apply.
           If mods show missing models or textures, set FixResources=0 in loadfix.ini.
           The fix only patches the exact XCom2.exe it was made for, SHA-256
           9c2d3b56f2edf6b6601e6cf6e0fccd9c98be0717e12db3f6229c17a698a941af
           It writes "unknown XCom2.exe build" to loadfix.log if yours differs.
           No game file is modified. Some antivirus programs may flag an unsigned DLL.
BUILD      x86_64-w64-mingw32-gcc -shared -O2 -s -static-libgcc -o dinput8.dll loadfix.c dinput8.def -lwinmm -ladvapi32
CREDITS    Loader time budget described by robojumper (robojumper.github.io/too-real/multitasking/).
           Inspired by Terobyte's xcom2-wotc-loadfix (github.com/Terobyte/xcom2-wotc-loadfix).
