@echo off
setlocal
rem ===========================================================================
rem  install-vst3-CLAUDE.bat - copy the built VST3 into the user VST3 folder
rem  and then run the read-only hardware probe.
rem ===========================================================================

echo.
echo [1/3] Locating the built VST3...
set "SRC=build\Fantom0Editor_artefacts\Release\VST3\FANTOM-0 Editor.vst3"
if not exist "%SRC%" set "SRC=build\Fantom0Editor_artefacts\VST3\FANTOM-0 Editor.vst3"
if not exist "%SRC%" (
    echo       ERROR: no VST3 found. Run build-windows-CLAUDE.bat first.
    goto :fail
)
echo       Found: %SRC%

echo.
echo [2/3] Copying into "%LOCALAPPDATA%\Programs\Common\VST3" ...
if not exist "%LOCALAPPDATA%\Programs\Common\VST3" mkdir "%LOCALAPPDATA%\Programs\Common\VST3"
xcopy /E /I /Y /Q "%SRC%" "%LOCALAPPDATA%\Programs\Common\VST3\FANTOM-0 Editor.vst3"
if errorlevel 1 goto :fail
echo       Installed.

echo.
echo [3/3] Running the read-only probe. It only reads - it never writes to
echo       the FANTOM. Make sure the FANTOM is connected over USB...
echo.
set "PROBE=build\Fantom0Probe_artefacts\Release\Fantom0Probe.exe"
if not exist "%PROBE%" set "PROBE=build\Fantom0Probe_artefacts\Fantom0Probe.exe"
if not exist "%PROBE%" (
    echo       ERROR: probe executable not found.
    goto :fail
)
"%PROBE%"

echo.
endlocal
exit /b 0

:fail
echo.
echo  FAILED - see the error above.
endlocal
exit /b 1
