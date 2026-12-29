@echo off
setlocal enabledelayedexpansion
rem ===========================================================================
rem  build-windows-CLAUDE.bat - build FANTOM-0 Editor on Windows with MSVC.
rem  Finds the installed Visual Studio / Build Tools instance with vswhere
rem  instead of assuming a path, so it works wherever MSVC actually lives.
rem  Run from the repository root:  build-windows-CLAUDE.bat
rem ===========================================================================

echo.
echo ============================================================
echo  FANTOM-0 Editor - Windows build
echo ============================================================
echo.

echo [1/6] Looking for an MSVC toolchain...
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo       ERROR: vswhere.exe not found. Install Visual Studio Build Tools:
    echo         winget install --id Microsoft.VisualStudio.2022.BuildTools --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
    goto :fail
)

echo       Visual Studio instances with the C++ toolset:
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion 2^>nul`) do echo         version %%i
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do echo         at %%i
echo.

set "VSPATH="
set "VSVER="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "VSPATH=%%i"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion 2^>nul`) do set "VSVER=%%i"

if "%VSPATH%"=="" (
    echo       ERROR: no Visual Studio instance with the C++ toolset was found.
    goto :fail
)
echo       Found: %VSPATH%
echo       Version: %VSVER%

echo.
echo [2/6] Choosing a CMake generator...
set "GENERATOR="
for /f "tokens=1 delims=." %%v in ("%VSVER%") do set "VSMAJOR=%%v"
if "%VSMAJOR%"=="17" set "GENERATOR=Visual Studio 17 2022"
if "%VSMAJOR%"=="16" set "GENERATOR=Visual Studio 16 2019"
if "%GENERATOR%"=="" (
    echo       ERROR: unsupported Visual Studio major version "%VSMAJOR%".
    echo       JUCE 8 needs Visual Studio 2019 16.8+ or 2022.
    goto :fail
)
echo       Using: %GENERATOR%
echo       NOTE: this generator uses MSVC directly and ignores any compiler
echo             on PATH, such as the MinGW c++.exe in C:\ProgramData\chocolatey.
if "%VSMAJOR%"=="16" (
    echo       NOTE: this is Visual Studio 2019. JUCE 8 needs C++20, which 2019
    echo             supports only partly. If the build fails on C++20 features,
    echo             install the 2022 Build Tools and run this script again.
)

echo.
echo [3/6] Clearing any stale CMake cache in build\ ...
if exist build (
    rmdir /s /q build
    echo       Removed the previous build directory.
) else (
    echo       Nothing to clear.
)

echo.
echo [4/6] Configuring - this downloads JUCE 8.0.13 the first time,
echo       which can take several minutes with no visible progress...
cmake -S . -B build -G "%GENERATOR%" -A x64
if errorlevel 1 goto :fail
echo       Configure done.

echo.
echo [5/6] Building VST3, Standalone and the probe with 4 parallel jobs.
echo       This is the long step - expect several minutes...
cmake --build build --config Release --target Fantom0Editor_VST3 Fantom0Editor_Standalone Fantom0Probe --parallel 4
if errorlevel 1 goto :fail
echo       Build done.

echo.
echo [6/6] Running the protocol tests...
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
echo  Next: run install-vst3-CLAUDE.bat to copy the VST3 into your VST3 folder,
echo  then run the probe to check the ported address map against the hardware.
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
