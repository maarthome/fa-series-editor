@echo off
setlocal enabledelayedexpansion
rem ===========================================================================
rem  build-windows-CLAUDE.bat - build FANTOM-0 Editor on Windows with MSVC.
rem
rem  Walks the installed Visual Studio instances newest-first and picks the
rem  first one whose CMake generator is actually supported by an available
rem  cmake.exe. For each instance it prefers the CMake bundled with that
rem  Visual Studio, because the "Visual Studio 18 2026" generator needs
rem  CMake 4.2+ in mainline, while VS 2026 ships a CMake that knows it.
rem
rem  The Visual Studio generators use MSVC directly and ignore any compiler on
rem  PATH - important on machines with a MinGW c++.exe (Chocolatey, MSYS2),
rem  which JUCE refuses to build with.
rem
rem  Run from the repository root:  build-windows-CLAUDE.bat
rem ===========================================================================

echo.
echo ============================================================
echo  FANTOM-0 Editor - Windows build
echo ============================================================
echo.

echo [1/6] Looking for Visual Studio instances with the C++ toolset...
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo       ERROR: vswhere.exe not found, so no Visual Studio is installed.
    goto :fail
)

set "VSREQ=Microsoft.VisualStudio.Component.VC.Tools.x86.x64"
"%VSWHERE%" -sort -products * -requires %VSREQ% -property installationVersion > "%TEMP%\fz0_vsver.txt" 2>nul
"%VSWHERE%" -sort -products * -requires %VSREQ% -property installationPath    > "%TEMP%\fz0_vspath.txt" 2>nul

set /a COUNT=0
for /f "usebackq tokens=*" %%v in ("%TEMP%\fz0_vsver.txt") do (
    set /a COUNT+=1
    set "VER!COUNT!=%%v"
)
set /a PCOUNT=0
for /f "usebackq tokens=*" %%p in ("%TEMP%\fz0_vspath.txt") do (
    set /a PCOUNT+=1
    set "PATH!PCOUNT!=%%p"
)
if %COUNT%==0 (
    echo       ERROR: no Visual Studio instance with the C++ toolset was found.
    echo       Install the Build Tools with:
    echo         winget install --id Microsoft.VisualStudio.2022.BuildTools --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
    goto :fail
)
echo       Found %COUNT% instance^(s^), newest first:
for /l %%n in (1,1,%COUNT%) do echo         !VER%%n!  at  !PATH%%n!

echo.
echo [2/6] Choosing a Visual Studio generator and a CMake that supports it...
set "GENERATOR="
set "CMAKEEXE="
set "CHOSENPATH="
for /l %%n in (1,1,%COUNT%) do (
    if not defined GENERATOR (
        set "THISVER=!VER%%n!"
        set "THISPATH=!PATH%%n!"
        for /f "tokens=1 delims=." %%m in ("!THISVER!") do set "MAJOR=%%m"

        set "TRYGEN="
        if "!MAJOR!"=="18" set "TRYGEN=Visual Studio 18 2026"
        if "!MAJOR!"=="17" set "TRYGEN=Visual Studio 17 2022"
        if "!MAJOR!"=="16" set "TRYGEN=Visual Studio 16 2019"

        if defined TRYGEN (
            rem Prefer the CMake shipped inside this Visual Studio, then PATH.
            set "TRYCMAKE=!THISPATH!\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
            if not exist "!TRYCMAKE!" set "TRYCMAKE=cmake"

            "!TRYCMAKE!" --help 2>nul | findstr /c:"!TRYGEN!" >nul 2>&1
            if not errorlevel 1 (
                set "GENERATOR=!TRYGEN!"
                set "CMAKEEXE=!TRYCMAKE!"
                set "CHOSENPATH=!THISPATH!"
            ) else (
                if not "!TRYCMAKE!"=="cmake" (
                    cmake --help 2>nul | findstr /c:"!TRYGEN!" >nul 2>&1
                    if not errorlevel 1 (
                        set "GENERATOR=!TRYGEN!"
                        set "CMAKEEXE=cmake"
                        set "CHOSENPATH=!THISPATH!"
                    )
                )
                if not defined GENERATOR echo       Skipping !THISVER!: no available cmake supports "!TRYGEN!".
            )
        ) else (
            echo       Skipping !THISVER!: unknown Visual Studio major version !MAJOR!.
        )
    )
)

if not defined GENERATOR (
    echo       ERROR: none of the installed Visual Studio versions has a matching
    echo       CMake generator available. Upgrade CMake ^(4.2+ is needed for the
    echo       "Visual Studio 18 2026" generator^) with:  winget upgrade --id Kitware.CMake
    goto :fail
)
echo       Visual Studio: %CHOSENPATH%
echo       Generator:     %GENERATOR%
echo       CMake:         %CMAKEEXE%
echo       This bypasses any compiler on PATH, including MinGW c++.exe.

echo.
echo [3/6] Clearing any stale CMake cache in build\ ...
if exist build (
    rmdir /s /q build
    echo       Removed the previous build directory.
) else (
    echo       Nothing to clear.
)

echo.
echo [4/6] Configuring - the first run downloads JUCE 8.0.13, which can take
echo       several minutes with little visible progress...
"%CMAKEEXE%" -S . -B build -G "%GENERATOR%" -A x64
if errorlevel 1 goto :fail
echo       Configure done.

echo.
echo [5/6] Building VST3, Standalone and the probe with 4 parallel jobs.
echo       This is the long step - expect several minutes...
"%CMAKEEXE%" --build build --config Release --target Fantom0Editor_VST3 Fantom0Editor_Standalone Fantom0Probe --parallel 4
if errorlevel 1 goto :fail
echo       Build done.

echo.
echo [6/6] Running the protocol tests...
"%CMAKEEXE%" --build build --config Release --target fantom0_protocol_tests --parallel 4
if errorlevel 1 goto :fail
ctest --test-dir build -C Release --output-on-failure
if errorlevel 1 goto :fail

echo.
echo ============================================================
echo  SUCCESS
echo ============================================================
echo  VST3:       build\Fantom0Editor_artefacts\Release\VST3\FANTOM-0 Editor.vst3
echo  Standalone: build\Fantom0Editor_artefacts\Release\Standalone\FANTOM-0 Editor.exe
echo  Probe:      build\Fantom0Probe_artefacts\Release\Fantom0Probe.exe
echo.
echo  Next: install-vst3-CLAUDE.bat copies the VST3 into your VST3 folder and
echo  runs the read-only probe against the FANTOM.
echo.
endlocal
exit /b 0

:fail
echo.
echo ============================================================
echo  FAILED - see the error above. Nothing was written to the FANTOM.
echo ============================================================
endlocal
exit /b 1
