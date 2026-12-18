@echo off
rem Copies build\physics.dll next to WoW.exe, makes sure dlls.txt loads it, and takes SoftBody.dll (the earlier
rem build) out of dlls.txt. A copy still loaded by a running client is renamed to physics.old*.dll first (Windows
rem allows renaming a loaded DLL); running clients keep the old build until they restart.
rem   deploy.cmd [gamedir]   (default F:\Games\RavenCraft)
setlocal
set GAME=%~1
if "%GAME%"=="" set GAME=F:\Games\RavenCraft
del /q "%GAME%\physics.old*.dll" 2>nul
copy /y "%~dp0build\physics.dll" "%GAME%\physics.dll" >nul 2>nul && goto :copied
move /y "%GAME%\physics.dll" "%GAME%\physics.old%RANDOM%.dll" >nul || exit /b 1
copy /y "%~dp0build\physics.dll" "%GAME%\physics.dll" >nul || exit /b 1
:copied
findstr /v /x /i /c:"SoftBody.dll" "%GAME%\dlls.txt" > "%TEMP%\px_dlls.txt"
findstr /x /i /c:"physics.dll" "%TEMP%\px_dlls.txt" >nul || echo physics.dll>>"%TEMP%\px_dlls.txt"
fc /b "%TEMP%\px_dlls.txt" "%GAME%\dlls.txt" >nul || copy /y "%TEMP%\px_dlls.txt" "%GAME%\dlls.txt" >nul
del "%TEMP%\px_dlls.txt"
echo deployed physics.dll to %GAME%
