@echo off
rem Builds and runs the MMI helper test (Visual Studio 2022+ on PATH via vcvars64, Python on PATH).
setlocal
cd /d "%~dp0"
python extract.py || exit /b 1
cl /nologo /O2 /EHsc /std:c++20 /arch:AVX2 /I..\..\deps\PS2Recomp\ps2xRuntime\include mmi_test.cpp /Femmi_test.exe /Fommi_test.obj || exit /b 1
.mmi_test.exe
