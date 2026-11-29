# Raidou PS2 recomp (work in progress)

A native PC build of **Shin Megami Tensei: Devil Summoner - Raidou Kuzunoha vs. the Soulless Army** (PS2, USA,
SLUS-21431), made by statically recompiling the game's code with [PS2Recomp](https://github.com/ran-j/PS2Recomp).

> **No game files are included.** This repo holds only our tools, configuration and notes. Everything game-specific
> is built on your PC from **your own disc image**.

Status: early bring-up. See [NOTES.md](NOTES.md).

## Setup (Windows 10/11, 64-bit)

1. Download this repo (or `git clone` it) into a folder on a local disk with a short path and no `[ ]` or `&` in it,
   such as `C:\Games\Raidou-PS2` (not a network share, and better not a OneDrive-synced folder such as Documents or
   Desktop: the game files and the build, about 5 GB, would be uploaded).
2. **Drag your disc image onto `SETUP.bat`**: the USA disc (SLUS-21431) as an `.iso`. Or double-click `SETUP.bat`:
   it offers an image it finds next to the folder, or opens a window to pick it. The disc itself works too: put it in
   the drive (or double-click the `.iso` so Windows mounts it) and give the setup the drive, such as `E:`; it copies
   the files from there. To make an `.iso` from your own disc, use a disc-imaging tool (for example ImgBurn's "Create
   image file from disc"). A `.cue` is read through the `.bin` it names; a `.chd`, `.cso` or `.zip` has to be turned
   back into an `.iso` first (the setup says how).
3. When it says **All done**, it offers a desktop shortcut and starts `RaidouLauncher.exe` (see Playing).

What it does, in order (each step says what it is doing; everything is also written to `logs\setup.log`):

- checks the image (the right disc, the game program's checksum) and extracts the game files into `game\`;
- downloads PS2Recomp into `deps\PS2Recomp` at the commit this port is made with (`e563698`) and applies
  `patches/0001-raidou-runtime-fixes.patch`;
- builds the recompiler, recompiles the game's code from your disc into `recompiled\` and puts it into PS2Recomp's
  runner (with `overrides/zz_raidou_overrides.cpp`);
- turns the game's VU1 microcode into C++ (`ps2_vu1_emit`, listed in `config/vu1c_entries_*.txt`), so the field,
  battles, menus and movies run at the full 60 frames per second;
- builds the game (`build\runtime\ps2xRuntime\Release\ps2EntryRunner.exe`) and the launcher.

What it needs goes into the `deps` folder: a portable Python and Git when they are not installed, a portable LLVM
(clang-cl) when no LLVM new enough for the C++ library is installed (20 or newer), and when Visual Studio is not
installed, Microsoft's C runtime and Windows SDK fetched by the open-source [xwin](https://github.com/Jake-Shadle/xwin)
tool (the setup names Microsoft's license and asks you to accept it; type y). The game is linked with the static C
runtime, so it needs no Visual C++ redistributable to play. Normally nothing is installed on Windows, with two
exceptions, each asked first: without Visual Studio, xwin itself needs Microsoft's Visual C++ runtime (offered as a
Windows install if it is missing; Windows asks for permission), and if the portable Python or Git cannot be
downloaded, the setup offers to install them with winget.

**Disk and time:** about 12 GB free the first time when the compilers have to be downloaded, about 6 GB when LLVM and
Visual Studio are installed (3 GB of that are the game files). Building the game takes about 15 to 40 minutes the
first time, depending on the PC; the setup uses up to 12 parallel compile jobs (`RAIDOU_JOBS=<n>` sets another
number).

**Running it again is safe and quick:** finished steps are skipped. After an update (`git pull`, or a newer ZIP
unpacked over the folder), run `SETUP.bat` again: a changed patch is applied again (a `deps\PS2Recomp` with other
local changes is never touched: the setup stops and says which files), changed code is recompiled, and only what
changed is rebuilt. `SETUP.bat --check` reports what each step would do and changes nothing (it downloads no Python
or Git and makes no `.venv` either). Only one setup runs at a time in a folder: a second one says so and stops.

If Smart App Control is on, the setup stops before it downloads anything: it only lets signed programs run, and
everything here is built on your PC (the same goes for "blocked by your organization's policy" from the tools or the
game). Turn it off in Windows Security -> App & browser control -> Smart App Control.

### By hand

What `SETUP.bat` does, for developers (Python 3.10+, Git, CMake, a C++ compiler; from the repo root):

1. Extract your disc: `python tools/extract_iso.py <your .iso> game` (47 files, 3.0 GB; `game\SLUS_214.31` is
   3,624,592 bytes, CRC32 `58ECD41E`).
2. `git clone https://github.com/ran-j/PS2Recomp deps/PS2Recomp`, check out `e563698`, then
   `git -C deps/PS2Recomp apply ../../patches/0001-raidou-runtime-fixes.patch`.
3. Build the recompiler: configure `deps/PS2Recomp` into `build/tools` with `-DPS2X_BUILD_RECOMP=ON
   -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_RUNTIME=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF`, then
   `cmake --build build/tools --config Release --target ps2_recomp`.
4. Recompile: `build\tools\ps2xRecomp\Release\ps2_recomp.exe config/raidou_analyzer.toml` (writes `recompiled/`, about
   10,500 files), then `python tools/sync_recompiled.py` (hard-links them into PS2Recomp's runner) and copy
   `overrides/zz_raidou_overrides.cpp` into `deps/PS2Recomp/ps2xRuntime/src/runner/`.
5. Configure the runtime into `build/runtime` with `-DPS2X_BUILD_RUNTIME=ON -DPS2X_BUILD_RECOMP=OFF
   -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF -DPS2X_ENABLE_FFMPEG=OFF
   -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_ENABLE_DEBUG_UI=ON -DPS2X_ENABLE_SCCACHE=OFF`.
6. VU1 code: `cmake --build build/runtime --config Release --target ps2xVu1Emit`, then
   `build\runtime\ps2xRuntime\Release\ps2_vu1_emit.exe game/SLUS_214.31 config/vu1c_entries_5b052fb121990f94.txt <folder>`
   and copy the `zz_vu1c_*` files it writes into the runner (a game run with `PS2X_VU1_EMIT=1` writes the same files).
   Configure `build/runtime` again whenever the set of runner files changes (the runner globs them).
7. `cmake --build build/runtime --config Release --target ps2EntryRunner -j 12` ->
   `build\runtime\ps2xRuntime\Release\ps2EntryRunner.exe` (the launcher and `PLAY_RAIDOU.bat` look for it there).
8. The launcher, a small Win32 program in `launcher/` (no dependencies):

       cmake -S launcher -B build/launcher -G "Visual Studio 18 2026" -A x64
       cmake --build build/launcher --config Release -j 12

   The build copies `RaidouLauncher.exe` into the repo root.

`SETUP.bat` reuses build folders that already exist with their own generator (it only runs
`cmake --build <dir> --config Release` in them), so it also works on a tree set up by hand.

## Playing

Run `RaidouLauncher.exe`. It has the play options (4:3 or 16:9, render resolution, fullscreen, smooth motion, volume,
renderer), shows the controls and your saves / logs folders, and can make a desktop shortcut that starts the game
straight away. Its settings live in `launcher.ini` next to it; `RaidouLauncher.exe --play` starts the game with the
saved settings (what that shortcut runs). `PLAY_RAIDOU.bat` still starts the game with the default options.
Saves go to `saves\mc0`; the log is `logs\play_err.txt` (include it with bug reports). Field, battles, menus and
movies run at the full 60 frames per second with the compiled VU1 code the setup makes from your disc (see "VU1
compiler" in NOTES.md).

| PS2 | Keyboard | Game pad (Xbox layout) |
|---|---|---|
| D-pad | Arrow keys or W A S D | D-pad |
| Left / right stick | (none) | Left / right stick |
| Cross / Circle / Square / Triangle | X or Space / C or Esc / Z or Numpad 0 / V or Numpad 1 | A / B / X / Y |
| L1 / R1, L2 / R2 | Q / E, Left Shift / Right Shift | LB / RB, LT / RT |
| L3 / R3 | (none) | Click the left / right stick |
| Start / Select | Enter / Tab | Menu / View |

While a game pad is connected only the pad is read. F11 toggles fullscreen; the window can be resized (the picture
keeps its aspect). The 3D is drawn at a multiple of the PS2's resolution picked from your monitor; the painted
backgrounds and text stay as on the PS2.

Known issues: see "What's missing" in [NOTES.md](NOTES.md).

## Layout

| Path | What |
|---|---|
| `SETUP.bat`, `setup/` | The one-click setup (`setup/setup.py`; the compiler: `setup/toolchain.py`) |
| `launcher/` | `RaidouLauncher.exe` source (Win32 + GDI+; its icon is drawn by `tools/make_launcher_icon.py`) |
| `tools/extract_iso.py` | Extracts your disc image into `game/` |
| `config/` | PS2Recomp configuration for SLUS-21431 (function addresses and runtime bindings), VU1 program entries |
| `overrides/` | Game-specific runtime overrides (copied into `ps2xRuntime/src/runner`) |
| `patches/` | Our changes to PS2Recomp, as diffs against upstream `e563698` |
| `NOTES.md` | Development log |
| `game/`, `recompiled/`, `build/`, `deps/`, `.venv/` | Your game files, generated code, builds, tools: git-ignored, never published |

## Licence

Our own code is GPL-3.0, to match PS2Recomp. The game belongs to its owners; you need your own copy.
