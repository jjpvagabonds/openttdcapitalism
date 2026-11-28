@echo off
rem Developer build helper for Windows (MSVC + Ninja + vcpkg manifest mode).
rem
rem Usage:  dev\build.cmd [target ...]
rem   dev\build.cmd                 builds the game (openttd)
rem   dev\build.cmd openttd_test    builds the unit test binary
rem   dev\build.cmd all             builds everything
rem
rem Environment overrides:
rem   BUILD_DIR      build directory        (default: build)
rem   BUILD_TYPE     CMake build type       (default: RelWithDebInfo)
rem   MANIFEST_DIR   vcpkg manifest dir     (default: dev\vcpkg, which omits breakpad;
rem                  set to the repository root for a release-like build with crash reporting)
rem
rem Locates Visual Studio through vswhere, so no hard-coded install path is needed.
setlocal enabledelayedexpansion

set "REPO=%~dp0.."
if not defined BUILD_DIR set "BUILD_DIR=build"
if not defined BUILD_TYPE set "BUILD_TYPE=RelWithDebInfo"
if not defined MANIFEST_DIR set "MANIFEST_DIR=%~dp0vcpkg"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
	echo error: vswhere.exe not found; install Visual Studio Build Tools with the C++ workload. 1>&2
	exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT (
	echo error: no Visual Studio installation with the C++ toolset was found. 1>&2
	exit /b 1
)

call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

rem Prefer a user-provided vcpkg, fall back to the one bundled with Visual Studio.
if not defined VCPKG_ROOT set "VCPKG_ROOT=%VSROOT%\VC\vcpkg"
if not exist "%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" (
	echo error: vcpkg not found at "%VCPKG_ROOT%"; set VCPKG_ROOT. 1>&2
	exit /b 1
)

pushd "%REPO%"
if not exist "%BUILD_DIR%\build.ninja" (
	cmake -S . -B "%BUILD_DIR%" -G Ninja ^
		-DCMAKE_BUILD_TYPE=%BUILD_TYPE% ^
		-DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
		-DVCPKG_MANIFEST_DIR="%MANIFEST_DIR%" ^
		-DVCPKG_TARGET_TRIPLET=x64-windows-static ^
		-DOPTION_USE_ASSERTS=ON
	if errorlevel 1 (popd & exit /b 1)
)

rem The fork uses its own personal directory (cmake/Options.cmake). A build directory configured
rem before that change keeps the stock default in its CMake cache, so re-run configure once.
findstr /b /c:"PERSONAL_DIR:STRING=Magnate" "%BUILD_DIR%\CMakeCache.txt" >nul
if errorlevel 1 (
	cmake -S . -B "%BUILD_DIR%" -DPERSONAL_DIR:STRING=Magnate
	if errorlevel 1 (popd & exit /b 1)
)

rem Developer builds keep assertions on (upstream's release branch defaults them to off), so that
rem tests, the smoke run and the scenario scripts actually check the game's invariants.
findstr /b /c:"OPTION_USE_ASSERTS:BOOL=ON" "%BUILD_DIR%\CMakeCache.txt" >nul
if errorlevel 1 (
	cmake -S . -B "%BUILD_DIR%" -DOPTION_USE_ASSERTS:BOOL=ON
	if errorlevel 1 (popd & exit /b 1)
)

set "TARGETS=%*"
if "%TARGETS%"=="" set "TARGETS=openttd"
cmake --build "%BUILD_DIR%" --target %TARGETS%
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
