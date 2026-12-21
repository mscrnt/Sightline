  ____  ___ ____ _   _ _____ _     ___ _   _ _____
 / ___||_ _/ ___| | | |_   _| |   |_ _| \ | | ____|
 \___ \ | | |  _| |_| | | | | |    | ||  \| |  _|
  ___) || | |_| |  _  | | | | |___ | || |\  | |___
 |____/|___\____|_| |_| |_| |_____|___|_| \_|_____|
                         --+--

                 {{VERSION}} PORTABLE{{PREVIEW_LABEL}}
========================================================================

Sightline runs GoldenEye 007 on Windows without an emulator. This portable
copy does not install anything or add shortcuts. Keep the whole folder
together, and start it by double-clicking Sightline.exe.

WHAT YOU NEED
-------------
  * Windows 10 or 11 with a working OpenGL graphics driver.
  * Your own compatible GoldenEye 007 (USA) game file. It must be an
    uncompressed .z64 file. Sightline checks the file before starting.

Sightline does not include the game file or any GoldenEye game data.
Renaming a different file to .z64 will not make it compatible.

FIRST START
-----------
  1. Right-click the ZIP and choose Extract All. Put the extracted folder
     somewhere you can save files, such as Documents or a Games folder.
     Do not run Sightline from inside the ZIP.

  2. Open that folder and double-click Sightline.exe. On the first start,
     choose your .z64 game file when asked. The file can stay where it is,
     or you can put it in this portable folder. Sightline remembers it.
     Use Sightline.exe, not sightline-game.exe; the latter is started by
     the launcher.

  3. In the Sightline Launcher, choose your display and play options, then
     click Play. You can change these choices later in the launcher.

The first run creates player-data beside Sightline.exe. The game file is
not modified. If it is in this portable folder, its remembered location
moves with the folder. If it is elsewhere, keep it at the same path or
choose it again after moving it.

QUICK SETTINGS
--------------
On the launcher's Play page, Use Sightline Settings sets several options
with one click:

  Low      30 FPS cap, Original world detail
  Medium   60 FPS cap, Enhanced world detail
  High     120 FPS cap, Enhanced world detail
  Max      240 FPS cap, Enhanced world detail

Every preset also turns on Optimized rendering, Sprint and the Weapon
Wheel. Nothing else changes: VSync, the window, artwork, field of view,
controls and save-file options stay as you set them. If you change one of
these options later, the launcher shows Custom until the settings match a
preset again. Play or Save keeps your choice; Cancel discards it.

OPTIONAL COMMUNITY HD ARTWORK
-----------------------------
Double-click Get-Textures.cmd in this folder. It downloads the Community HD
pack from its maintainers, verifies the download, and prepares it under
player-data\assets\texpacks. It may take several minutes. When it finishes,
open or reopen the Sightline Launcher and choose Community HD under
Starting presentation. If you do not run this, play with Original artwork.

Community HD is optional and is not included in the ZIP.

OPTIONAL XBLA ARTWORK
---------------------
Double-click Prepare-XBLA.cmd in this folder. Two file pickers open, one
after the other: step 1 asks for your own compatible GoldenEye 007 USA .z64
file, step 2 for your own XBLA artwork .7z archive. Each picker's title says
which of the two steps it is.
The bundled converter prepares the artwork under player-data\assets. It
shows progress and an estimate while it works. When it finishes, open or
reopen the launcher and choose XBLA under Starting presentation.

XBLA artwork and the game file are not included or downloaded. The converter
does not change either input. Keep the whole extracted tools folder while
preparing artwork. If preparation fails, its log is under
player-data\cache\xbla-portable-control; earlier prepared artwork is kept.

YOUR SAVES AND SETTINGS
-----------------------
Everything this portable copy writes stays in player-data:

  player-data\eeprom.bin          Your saved game progress
  player-data\config.ini          Game settings
  player-data\launcher.ini        Launcher choices and game file location
  player-data\assets\texpacks\   Prepared optional artwork
  player-data\cache\             Download and artwork preparation logs/cache

Keep player-data when you back up or replace this copy. To move Sightline,
move the whole extracted folder. To update manually, extract the newer
portable ZIP into a new folder and copy player-data into it. Also copy your
game file if you kept it inside the old Sightline folder. Check the new
release notes before replacing a copy you use regularly.

{{UPDATE_NOTE}}

IF SOMETHING DOES NOT START
---------------------------
  * Make sure you extracted the entire ZIP, including the DLLs and tools.
  * Choose an uncompressed GoldenEye 007 (USA) .z64 game file. A .n64 or
    .v64 file has a different byte order; changing its name is not enough.
  * Make sure the extracted folder is writable so player-data can be made.

For help and release notes: https://github.com/mscrnt/Sightline
License and third-party notices are in the LICENSES folder.
