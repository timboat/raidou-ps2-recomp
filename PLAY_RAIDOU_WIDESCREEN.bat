@echo off
rem Plays Raidou in the 16:9 mode: the 3D view widened (Hor+), the 2D (text, menus, HUD, painted backgrounds) kept in
rem proportion, a 1600x900 window (F11 = fullscreen; set PS2X_WINDOW=1920x1080 first for another size). Movies and
rem screens without the 3D world (e.g. the title) are shown 4:3 with bars at the sides.
rem Where a pre-rendered background painting is narrower than 16:9 the sides show black. To crop such frames to the
rem painting instead (side bars, smoothed so they do not jitter), set PS2X_WIDESCREEN_FIT=1 before running this file,
rem or remove the "rem " in front of the line below.
setlocal
rem set "PS2X_WIDESCREEN_FIT=1"
set "PS2X_WIDESCREEN=1"
call "%~dp0PLAY_RAIDOU.bat"
