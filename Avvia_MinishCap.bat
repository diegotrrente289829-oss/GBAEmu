@echo off
rem ------------------------------------------------------------------
rem Former "Avvia_MinishCap.bat" (Italian: "Start Minish Cap").
rem It is now the general GBAEmu launcher, written in English:
rem it no longer starts only The Minish Cap - copy any legally
rem dumped .gba ROM into the "roms" folder, or pass one as argument:
rem   Avvia_MinishCap.bat "C:\path\to\game.gba" [en^|it]
rem ------------------------------------------------------------------
cd /d "%~dp0"
if not exist "%~dp0Start_GBAEmu.bat" goto :missing
call "%~dp0Start_GBAEmu.bat" %*
exit /b %ERRORLEVEL%

:missing
echo ERROR: Start_GBAEmu.bat not found next to this file.
pause
exit /b 1
