@echo off
setlocal

rem ======================================================================
rem build.bat - Build the FrontDesk dental front-desk system on Windows.
rem
rem Usage:
rem   build.bat              build everything (libfrontdesk.a + binaries)
rem   build.bat test         build + run the full test battery
rem   build.bat seed         a made-up clinic day in demo.db, for a look around
rem   build.bat run-tui      launch the interactive front-desk TUI
rem   build.bat clean        remove all build artifacts
rem   build.bat <target>     any other Makefile target
rem
rem Requires MSYS2 (https://www.msys2.org) with:  pacman -S --needed gcc make
rem Set MSYS2_ROOT to override the install location (default C:\msys64).
rem ======================================================================

set "REPO=%~dp0"
set "MSYS2=%MSYS2_ROOT%"
if not defined MSYS2 set "MSYS2=C:\msys64"

if not exist "%MSYS2%\usr\bin\gcc.exe" (
    echo [build] ERROR: MSYS2 gcc not found at %MSYS2%\usr\bin\gcc.exe
    echo [build] Install MSYS2, then run inside it:
    echo [build]   pacman -S --needed gcc make
    exit /b 1
)
if not exist "%MSYS2%\usr\bin\make.exe" (
    echo [build] ERROR: make not found at %MSYS2%\usr\bin\make.exe
    echo [build] Run inside MSYS2:  pacman -S --needed make
    exit /b 1
)

rem MSYS2 runtime DLLs must come FIRST on PATH: Git for Windows ships its
rem own msys-*.dll that shadow MSYS2's and crash the cygwin-ABI binaries
rem this project builds (make's child processes would segfault otherwise).
set "PATH=%MSYS2%\usr\bin;%MSYS2%\bin;%PATH%"

cd /d "%REPO%" || exit /b 1

if "%~1"=="" (
    make all
) else (
    make %*
)

if errorlevel 1 (
    echo.
    echo [build] FAILED
    exit /b 1
)

rem Make the binaries self-contained: Windows searches the executable's own
rem directory first, so a local copy of the MSYS2 runtime lets the user run
rem .\fd_tui.exe / .\fd_server.exe from any shell (PowerShell, cmd) without
rem adding C:\msys64\usr\bin to PATH.
if exist "%MSYS2%\usr\bin\msys-2.0.dll" (
    copy /y "%MSYS2%\usr\bin\msys-2.0.dll" "%REPO%msys-2.0.dll" >nul
    echo [build] Copied msys-2.0.dll next to binaries ^(self-contained launch^)
)

echo.
if "%~1"=="" (
    echo [build] OK - binaries produced:
    echo [build]   fd_server.exe      single-writer daemon
    echo [build]   fd_tui.exe         front desk       ^(run: build.bat run-tui^)
    echo [build]   fd_seed.exe        demo data seeder ^(run: build.bat seed^)
    echo.
    echo [build] Next steps:
    echo [build]   build.bat test     every test
    echo [build]   build.bat run-tui  your clinic ^(starts empty, in frontdesk.db^)
    echo [build]   build.bat seed     then fd_tui.exe --db demo.db: made-up data
)
exit /b 0