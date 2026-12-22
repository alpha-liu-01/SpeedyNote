@echo off
rem SpeedyNote with the GPU canvas, with settings and notebooks of its own.
rem Close an installed SpeedyNote first: only one can run at a time.
setlocal
set SPEEDYNOTE_ISOLATED=1
set SPEEDYNOTE_RENDERER=gpu
start "" "%~dp0bin\speedynote-bench.exe"
