@echo off
rem Builds build\physics.dll (32-bit, static CRT) with the VS 2022 x86 toolchain.
rem   build.cmd        release build
rem   build.cmd dev    adds the research tools (Physics.Probe, WaterTest, FakePush...); the version ends in -dev
setlocal
call "D:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0"
if exist build\obj del /q build\obj\*.obj
if not exist build\obj mkdir build\obj
set CF=/nologo /c /O2 /MT /EHsc /W3 /Zi /std:c++17 /arch:SSE2 /fp:fast /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Isrc\core /Isrc\softbody /Isrc\foliage /Isrc\grass /Isrc\sizes /Isrc\detail /Ithird_party\minhook\include /Fobuild\obj\ /Fdbuild\obj\vc.pdb
if /i "%~1"=="dev" set CF=%CF% /DPX_DEV
cl %CF% src\core\*.cpp src\softbody\*.cpp src\foliage\*.cpp src\grass\*.cpp src\sizes\*.cpp src\detail\*.cpp || exit /b 1
cl %CF% /TC third_party\minhook\src\buffer.c third_party\minhook\src\hook.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde32.c || exit /b 1
rc /nologo /fo build\obj\menu.res src\menu\menu.rc || exit /b 1
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /SAFESEH:NO /OUT:build\physics.dll /PDB:build\physics.pdb /PDBALTPATH:physics.pdb build\obj\*.obj build\obj\menu.res user32.lib || exit /b 1
echo built %~dp0build\physics.dll
