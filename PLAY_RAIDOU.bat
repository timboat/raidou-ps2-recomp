@echo off
rem Plays Raidou Kuzunoha vs. the Soulless Army (SLUS-21431) from your own disc files in game\.
rem Saves (memory card) go to saves\mc0. Logs go to logs\play_err.txt (send it along with bug reports).
setlocal
cd /d "%~dp0"
set "EXE=%~dp0build\runtime\ps2xRuntime\Release\ps2EntryRunner.exe"
if not exist "%EXE%" (
    echo The game is not built yet: %EXE% is missing.
    pause
    exit /b 1
)
if not exist "%~dp0game\SLUS_214.31" (
    echo game\SLUS_214.31 is missing: extract your disc into game\ first ^(tools\extract_iso.py^).
    pause
    exit /b 1
)
tasklist /fi "imagename eq ps2EntryRunner.exe" 2>nul | "%SystemRoot%\System32\find.exe" /i "ps2EntryRunner.exe" >nul
if not errorlevel 1 (
    echo The game is already running.
    pause
    exit /b 1
)
set "PS2X_MC_ROOT=%~dp0saves\mc0"
set "PS2X_AUDIO_MUTE="
rem GPU (OpenGL 3.3) GS renderer; falls back to the CPU renderer if OpenGL is missing. set PS2X_GS=cpu before running to use the CPU one.
if not defined PS2X_GS set "PS2X_GS=gl"
rem 16:9 mode: run PLAY_RAIDOU_WIDESCREEN.bat (or set PS2X_WIDESCREEN=1 first; PS2X_WIDESCREEN_FIT=1 crops to the painted background).
rem Smooth motion: on a monitor above 60 Hz, in-between pictures fill the refreshes between the game's 60 frames (the game
rem itself still runs at its normal speed). The picture is shown about 10 ms later. set PS2X_INTERP=0 before running to turn it off.
if not defined PS2X_INTERP set "PS2X_INTERP=1"
rem Render resolution: the 3D is drawn at a multiple of the PS2's 512x448 so edges stay sharp on a big screen; auto
rem picks it from your monitor (1080p 3x, 1440p 4x, 4K 5x). The 2D art (backgrounds, text) looks as on the PS2.
rem set PS2X_RES_SCALE=1 before running for the PS2's own resolution, or 2 to 6 for a fixed one.
if not defined PS2X_RES_SCALE set "PS2X_RES_SCALE=auto"
if not exist "%~dp0run" mkdir "%~dp0run"
if not exist "%~dp0logs" mkdir "%~dp0logs"
echo Controls (keyboard; a game pad works too):
echo   Arrows = D-pad    WASD = left stick
echo   X = Cross (confirm)   C = Circle   Z = Square   V = Triangle
echo   Q / E = L1 / R1   1 / 3 = L2 / R2   Enter = Start   Right Shift = Select
echo   F11 = fullscreen
echo Saves: %PS2X_MC_ROOT%
cd /d "%~dp0run"
"%EXE%" "%~dp0game\SLUS_214.31" > "%~dp0logs\play_out.txt" 2> "%~dp0logs\play_err.txt"
