@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"
title GBAEmu Launcher

rem ---------------------------------------------------------------
rem GBAEmu portable launcher (English)
rem Usage: Start_GBAEmu.bat ["path\to\game.gba"] [en^|it]
rem Without arguments it asks for a language and a ROM to play.
rem ---------------------------------------------------------------

set "EXE="
if exist "%~dp0GBAEmu.exe" set "EXE=%~dp0GBAEmu.exe"
if not defined EXE if exist "%~dp0GBAEmu_Portable\GBAEmu.exe" set "EXE=%~dp0GBAEmu_Portable\GBAEmu.exe"
if not defined EXE if exist "%~dp0gba_emu\build\GBAEmu.exe" set "EXE=%~dp0gba_emu\build\GBAEmu.exe"

if not defined EXE (
    echo ERROR: GBAEmu.exe not found.
    echo Expected it next to this .bat, in GBAEmu_Portable\, or in gba_emu\build\.
    pause
    exit /b 1
)
for %%I in ("%EXE%") do set "EXEDIR=%%~dpI"

rem --- Language choice (argument %2 wins, otherwise ask) ---
rem Only override the saved language when the user actually picks one here;
rem leaving LANGARG empty lets GBAEmu use gba_emu.ini (settings are persisted).
set "LANGARG="
if "%~2"=="it" set "LANGARG=it"
if "%~2"=="en" set "LANGARG=en"
if "%~2"=="" if "%~1"=="" (
    echo === GBAEmu - Portable Game Boy Advance Emulator ===
    echo.
    echo Choose interface language / Scegli la lingua dell'interfaccia:
    echo   [1] English
    echo   [2] Italiano
    set /p LANGCHOICE=Enter choice [1]: 
    if "!LANGCHOICE!"=="2" (set "LANGARG=it") else (set "LANGARG=en")
)

rem --- ROM choice ---
set "SELECTED="
if not "%~1"=="" (
    set "SELECTED=%~1"
    goto :run
)

echo.
echo Available Game Boy Advance ROMs (.gba):
set /a COUNT=0
for %%F in ("%~dp0*.gba") do call :addrom "%%~fF"
for %%F in ("%~dp0roms\*.gba") do call :addrom "%%~fF"
for %%F in ("%EXEDIR%*.gba") do call :addrom "%%~fF"
for %%F in ("%EXEDIR%roms\*.gba") do call :addrom "%%~fF"
for %%F in ("%~dp0GBAEmu_Portable\roms\*.gba") do call :addrom "%%~fF"

if "!COUNT!"=="0" goto :no_roms

set /p ROMCHOICE=Enter ROM number [1]:
if not defined ROMCHOICE set "ROMCHOICE=1"
set "SELECTED=!ROM_%ROMCHOICE%!"
if not defined SELECTED (
    echo ERROR: invalid choice "!ROMCHOICE!".
    pause
    exit /b 1
)
goto :run

:no_roms
echo   (none found)
echo.
echo Copy your legally dumped .gba ROMs into the "roms" folder
echo next to this .bat or next to GBAEmu.exe, then run this again.
echo Opening GBAEmu without a ROM - use its file picker ^(ENTER^).
goto :run_no_rom

:addrom
if not exist "%~1" exit /b 0
for /l %%i in (1,1,!COUNT!) do if "!ROM_%%i!"=="%~1" exit /b 0
set /a COUNT+=1
set "ROM_!COUNT!=%~1"
echo   [!COUNT!] %~nx1
exit /b 0

:run
echo.
echo Starting GBAEmu... ROM: "%SELECTED%"
if defined LANGARG (
    echo Language: %LANGARG%
    "%EXE%" --lang %LANGARG% "%SELECTED%"
) else (
    "%EXE%" "%SELECTED%"
)
set "EXITCODE=%ERRORLEVEL%"
goto :finish

:run_no_rom
if defined LANGARG (
    "%EXE%" --lang %LANGARG%
) else (
    "%EXE%"
)
set "EXITCODE=%ERRORLEVEL%"

:finish
if not "%EXITCODE%"=="0" (
    echo.
    echo GBAEmu exited with code %EXITCODE%.
    pause
)
exit /b %EXITCODE%
