@echo off
rem Headless smoke run: plays a new game for N years with AI company slots open, saves on exit,
rem then reloads that save and plays one more year. Any crash or assertion gives a non-zero exit.
rem
rem Usage:  dev\smoke.cmd [years] [seed]      (defaults: 5 years, seed 4242)
rem
rem Environment overrides:
rem   BUILD_DIR    build directory                       (default: build)
rem   SMOKE_ARGS   extra arguments for openttd.exe       (e.g. -d corporate=2)
rem
rem Needs a graphics base set (e.g. OpenGFX) in %BUILD_DIR%\baseset.
setlocal

set "REPO=%~dp0.."
if not defined BUILD_DIR set "BUILD_DIR=build"
set "EXE=%REPO%\%BUILD_DIR%\openttd.exe"
set "WORK=%REPO%\%BUILD_DIR%\smoke"

set "YEARS=%~1"
if "%YEARS%"=="" set "YEARS=5"
set "SEED=%~2"
if "%SEED%"=="" set "SEED=4242"

rem 74 ticks per day, 365 days per year.
set /a TICKS=YEARS*27010

if not exist "%EXE%" (
	echo SMOKE FAILED: "%EXE%" not found; run dev\build.cmd first.
	exit /b 1
)

if exist "%WORK%" rmdir /s /q "%WORK%"
mkdir "%WORK%"
(
	echo [gui]
	echo autosave_on_exit = true
	echo [difficulty]
	echo max_no_competitors = 4
	echo competitors_interval = 1
	echo [game_creation]
	echo map_x = 8
	echo map_y = 8
) > "%WORK%\openttd.cfg"

"%EXE%" -vnull:ticks=%TICKS% -snull -mnull -g -G %SEED% -x -c "%WORK%\openttd.cfg" %SMOKE_ARGS%
if errorlevel 1 (
	echo SMOKE FAILED: new-game run exited with an error.
	exit /b 1
)
if not exist "%WORK%\save\autosave\exit.sav" (
	echo SMOKE FAILED: no exit save was written.
	exit /b 1
)

"%EXE%" -vnull:ticks=27010 -snull -mnull -g "%WORK%\save\autosave\exit.sav" -x -c "%WORK%\openttd.cfg" %SMOKE_ARGS%
if errorlevel 1 (
	echo SMOKE FAILED: reload run exited with an error.
	exit /b 1
)

echo SMOKE OK
exit /b 0
