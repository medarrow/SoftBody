@echo off
rem Copies build\SoftBody.dll next to WoW.exe and makes sure dlls.txt loads it.
rem   deploy.cmd [gamedir]   (default F:\Games\RavenCraft). A copy still loaded by a running client is renamed
rem   to SoftBody.old*.dll first (Windows allows renaming a loaded DLL); running clients keep the old build.
setlocal
set GAME=%~1
if "%GAME%"=="" set GAME=F:\Games\RavenCraft
del /q "%GAME%\SoftBody.old*.dll" 2>nul
copy /y "%~dp0build\SoftBody.dll" "%GAME%\SoftBody.dll" >nul 2>nul && goto :listed
move /y "%GAME%\SoftBody.dll" "%GAME%\SoftBody.old%RANDOM%.dll" >nul || exit /b 1
copy /y "%~dp0build\SoftBody.dll" "%GAME%\SoftBody.dll" || exit /b 1
:listed
findstr /x /c:"SoftBody.dll" "%GAME%\dlls.txt" >nul || echo SoftBody.dll>>"%GAME%\dlls.txt"
echo deployed SoftBody.dll to %GAME%
