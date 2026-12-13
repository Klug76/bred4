@echo off
setlocal
set "BRED4_PROFILE=1"
"%~dp0build\bred4.exe" "%~dp0assets\perf\sample_minified.js"
