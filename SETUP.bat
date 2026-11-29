@echo off
rem Raidou Kuzunoha vs. the Soulless Army (PC port) -- one-click setup.
rem Drag your disc image (the USA disc, SLUS-21431, as an .iso) onto this file, or double-click it and it asks
rem for it. It extracts the game files, downloads the recompiler, recompiles the game from your disc and builds
rem the game and RaidouLauncher.exe. Safe to run again: finished steps are skipped.
rem   SETUP.bat [disc image .iso] [--check]
rem   --check reports what each step would do and changes nothing (it downloads no Python or Git and makes no
rem   .venv either: it uses whichever Python is already there).
rem Test switches: RAIDOU_ASSUME_YES=1, RAIDOU_NO_PAUSE=1, RAIDOU_TEST_NO_PYTHON=1, RAIDOU_TEST_NO_GIT=1,
rem RAIDOU_TEST_NO_VS=1, RAIDOU_TEST_NO_LLVM=1, RAIDOU_BUILD_VERBOSE=1, RAIDOU_JOBS=n, RAIDOU_ISO=<image>.
setlocal EnableExtensions
rem A disc image given with a relative path: its full path, before this changes to its own folder.
if not "%~1"=="" if exist "%~f1" set "RAIDOU_ISO_ARG=%~f1"
rem In a network folder (\\server\share\...) cmd cannot cd, and a drive letter from pushd is gone when this window
rem closes (the desktop shortcut and the build folders would point at it): stop with what to do instead.
if "%~d0"=="\\" goto :unc
cd /d "%~dp0"
set "KIT=%CD%"
rem CMake treats [ ] in a path as a wildcard (its globs then find nothing) and cmd breaks on & in one:
rem stop here with a clear message instead of failing later.
set "RAIDOU_P=%CD%"
if not "%RAIDOU_P:[=%"=="%RAIDOU_P%" goto :bad_path
if not "%RAIDOU_P:]=%"=="%RAIDOU_P%" goto :bad_path
if not "%RAIDOU_P:&=%"=="%RAIDOU_P%" goto :bad_path
title Raidou Kuzunoha - setup
set "RAIDOU_CHECK="
call :scan_args %*

rem Python 3.10+ and Git: the installed ones, else portable copies downloaded into deps\ (nothing is
rem installed). RAIDOU_TEST_NO_PYTHON=1 / RAIDOU_TEST_NO_GIT=1 (tests) act as if none were installed.
set "PY="
if defined RAIDOU_TEST_NO_PYTHON goto :portable_python
where py >nul 2>nul && py -3 -c "import sys; sys.exit(0 if sys.version_info >= (3, 10) else 1)" >nul 2>nul && set "PY=py -3"
if not defined PY (
  where python >nul 2>nul && python -c "import sys; sys.exit(0 if sys.version_info >= (3, 10) else 1)" >nul 2>nul && set "PY=python"
)
:portable_python
if defined RAIDOU_CHECK goto :check_only
if not exist "deps" mkdir "deps"
if not defined PY if not exist "deps\python\tools\python.exe" call "%KIT%\setup\get_python.bat"
if not defined PY if exist "deps\python\tools\python.exe" set "PY=deps\python\tools\python.exe"
if not defined PY goto :need_python
if defined RAIDOU_TEST_NO_GIT goto :portable_git
where git >nul 2>nul && goto :have_git
:portable_git
if not exist "deps\mingit\cmd\git.exe" call :get_git
if not exist "deps\mingit\cmd\git.exe" goto :need_git
set "PATH=%CD%\deps\mingit\cmd;%PATH%"
:have_git

rem The Python that made .venv may have been removed or upgraded since ("No Python at ..."), or making .venv was
rem cut off before it had pip (the window closed): make it again.
if exist ".venv\Scripts\python.exe" (
  ".venv\Scripts\python.exe" -c "import pip" >nul 2>nul || (
    echo .venv is incomplete, or the Python that made it is no longer installed: making it again ...
    rmdir /s /q ".venv"
  )
)
if not exist ".venv\Scripts\python.exe" (
  echo Creating the Python environment in .venv ...
  %PY% -m venv .venv || goto :failed_env
)
".venv\Scripts\python.exe" -m pip install --disable-pip-version-check -q -r setup\requirements.txt && ".venv\Scripts\python.exe" -c "import cmake, ninja, zstandard" >nul 2>nul && goto :env_ready
rem an install that was cut off can leave a package pip counts as installed: install them once more, afresh
echo Installing the Python packages again ...
".venv\Scripts\python.exe" -m pip install --disable-pip-version-check -q --force-reinstall -r setup\requirements.txt || goto :failed_env
".venv\Scripts\python.exe" -c "import cmake, ninja, zstandard" || goto :failed_env
:env_ready
".venv\Scripts\python.exe" setup\setup.py %*
set "RAIDOU_RC=%errorlevel%"
if "%RAIDOU_RC%"=="3" goto :busy
if not "%RAIDOU_RC%"=="0" goto :failed
echo.
if not defined RAIDOU_NO_PAUSE pause
exit /b 0

:scan_args
if "%~1"=="" exit /b 0
if /i "%~1"=="--check" set "RAIDOU_CHECK=1"
shift
goto :scan_args

rem --check: the report from the Python that is already here (.venv's, an installed one or the portable one);
rem nothing is downloaded, installed or made.
:check_only
if exist "deps\mingit\cmd\git.exe" set "PATH=%CD%\deps\mingit\cmd;%PATH%"
set "RAIDOU_CPY="
if exist ".venv\Scripts\python.exe" ".venv\Scripts\python.exe" -c "" >nul 2>nul && set "RAIDOU_CPY=.venv\Scripts\python.exe"
if not defined RAIDOU_CPY if defined PY set "RAIDOU_CPY=%PY%"
if not defined RAIDOU_CPY if exist "deps\python\tools\python.exe" set "RAIDOU_CPY=deps\python\tools\python.exe"
if not defined RAIDOU_CPY goto :check_no_python
%RAIDOU_CPY% setup\setup.py %*
set "RAIDOU_RC=%errorlevel%"
echo.
if not defined RAIDOU_NO_PAUSE pause
exit /b %RAIDOU_RC%

:check_no_python
echo Raidou Kuzunoha - setup check (nothing is changed, downloaded or built)
echo   folder: %CD%
echo   No Python 3.10 or newer is here yet. A run downloads a portable Python (15 MB) into deps\python,
echo   a portable Git (MinGit, 40 MB) into deps\mingit when Git is not installed, and makes the Python
echo   environment .venv (CMake, Ninja and zstandard, about 110 MB); then it does every setup step.
echo   --check stops here, so that nothing is downloaded.
echo.
if not defined RAIDOU_NO_PAUSE pause
exit /b 0

:get_git
echo Git is not installed: downloading a portable one (Git for Windows' MinGit, 40 MB) into deps\mingit.
echo Nothing is installed.
pushd "%SystemRoot%"
set "RAIDOU_FETCH=%KIT%\setup\fetch.ps1"
set "RAIDOU_DEST=%KIT%\deps\mingit"
powershell -NoProfile -ExecutionPolicy Bypass -Command "& ([scriptblock]::Create([IO.File]::ReadAllText($env:RAIDOU_FETCH))) -Url 'https://github.com/git-for-windows/git/releases/download/v2.56.0.windows.4/MinGit-2.56.0.4-64-bit.zip' -Sha256 e3bf78351fe777fba47ddee5950082f8a98bb0f02604fdc7ba3ee2cb68ffa877 -Dest $env:RAIDOU_DEST -Name 'MinGit 2.56.0.4'; exit $LASTEXITCODE"
popd
exit /b 0

:need_python
echo Python 3.10 or newer is needed and the portable one could not be downloaded
echo (https://www.python.org/downloads/ - tick "Add python.exe to PATH").
call :offer Python.Python.3.12
goto :reopen

:need_git
echo Git is needed and the portable one could not be downloaded (https://git-scm.com/download/win).
call :offer Git.Git
goto :reopen

:offer
where winget >nul 2>nul || exit /b 1
if defined RAIDOU_ASSUME_YES exit /b 1
set "ANS="
set /p "ANS=Install it now with winget? [Y/n] "
if /i "%ANS%"=="n" exit /b 1
winget install -e --id %1 --accept-package-agreements --accept-source-agreements
exit /b %errorlevel%

:reopen
echo.
echo When it is installed, close this window and run SETUP.bat again.
if not defined RAIDOU_NO_PAUSE pause
exit /b 1

:failed
echo.
echo Setup stopped. Fix the problem above and run SETUP.bat again - finished steps are skipped.
echo Everything the setup did and said is in logs\setup.log.
if not defined RAIDOU_NO_PAUSE pause
exit /b 1

:failed_env
echo.
echo Setup stopped: the Python environment (.venv) could not be made, or its packages (CMake, Ninja and
echo zstandard) could not be installed. pip needs internet access to pypi.org (a proxy or firewall can block
echo it); the error is above. Fix that and run SETUP.bat again.
if not defined RAIDOU_NO_PAUSE pause
exit /b 1

:busy
echo.
if not defined RAIDOU_NO_PAUSE pause
exit /b 1

:bad_path
echo This folder's path has a [ ] or ^& in it, which the build tools cannot handle:
echo   "%CD%"
echo Move or rename the folder (for example C:\Games\Raidou-PS2) and run this again.
if not defined RAIDOU_NO_PAUSE pause
exit /b 1

:unc
echo This folder is on a network share: "%~dp0"
echo The setup cannot run from there. Copy this folder to a local disk (for example C:\Games\Raidou-PS2;
echo building about 10,000 files over the network is very slow too), or map the share to a permanent drive
echo letter (Explorer: This PC - Map network drive) and start SETUP.bat from that drive.
if not defined RAIDOU_NO_PAUSE pause
exit /b 1
