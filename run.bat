@echo off
if not exist "%~dp0build\hero.32x" call "%~dp0build.bat" || exit /b 1
set GENS=C:\32X_Toolchain\genskmod\gens.exe
if not "%~1"=="" set GENS=%~1
for %%I in ("%GENS%") do start "" /D "%%~dpI" "%GENS%" "%~dp0build\hero.32x"
