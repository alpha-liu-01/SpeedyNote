@echo off
rem ============================================================================
rem SpeedyNote GPU canvas check for Windows on ARM (R3.6)
rem
rem Double-click it. It takes about five minutes and opens full-screen windows
rem that move by themselves: leave the tablet alone, plugged in, screen on.
rem Afterwards, copy the results-... folder next to this file back.
rem
rem It uses its own settings and deletes them again. An installed SpeedyNote and
rem its notebooks are not touched.
rem ============================================================================
setlocal
cd /d "%~dp0"
set SPEEDYNOTE_ISOLATED=1
for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmm"') do set STAMP=%%i
set OUT=%~dp0results-%STAMP%
mkdir "%OUT%" || goto :end

echo System and driver ...
powershell -NoProfile -Command "Get-CimInstance Win32_OperatingSystem | Format-List Caption,Version,BuildNumber,OSArchitecture; Get-CimInstance Win32_VideoController | Format-List Name,DriverVersion,DriverDate,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate; Get-CimInstance Win32_Processor | Format-List Name; powercfg /getactivescheme" > "%OUT%\driver.txt" 2>&1

echo Pictures: GPU against CPU (Direct3D 11) ...
set SPEEDYNOTE_GPU_GOLDEN_OUT=%OUT%\golden
set SPEEDYNOTE_GPU_TEST_API=d3d11
bin\speedynote-test.exe --test-gpu-golden > "%OUT%\golden.txt" 2>&1
echo exit code %ERRORLEVEL% >> "%OUT%\golden.txt"
echo The canvas in a window ...
bin\speedynote-test.exe --test-gpu-host > "%OUT%\host.txt" 2>&1
echo exit code %ERRORLEVEL% >> "%OUT%\host.txt"

for %%r in (1 2) do (
    call :pan gpu %%r
    call :pan cpu %%r
)
echo Ink cost ...
bin\speedynote-bench.exe --bench-ink --bench-out "%OUT%\ink" --bench-label W737 > "%OUT%\ink.txt" 2>&1
echo exit code %ERRORLEVEL% >> "%OUT%\ink.txt"

reg delete "HKCU\Software\SpeedyNote-bench" /f > nul 2>&1
echo.
echo Done. Results are in "%OUT%"
echo.
echo To try both by hand: try-gpu.bat and try-cpu.bat. How do panning, pinching
echo and writing feel in each?
:end
pause
exit /b

:pan
echo Panning, %1, run %2 ...
set SPEEDYNOTE_RENDERER=%1
bin\speedynote-bench.exe --bench-pan ink,edgeless --bench-out "%OUT%\pan-%1-%2" --bench-label W737-%1-%2 > "%OUT%\pan-%1-%2.txt" 2>&1
echo exit code %ERRORLEVEL% >> "%OUT%\pan-%1-%2.txt"
set SPEEDYNOTE_RENDERER=
exit /b
