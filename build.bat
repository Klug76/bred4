@echo off
setlocal
set "CFG=%~1"
if "%CFG%"=="" set "CFG=Release"
set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community"
set "PATH=%PATH%;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" || goto :fail
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=%CFG% || goto :fail
cmake --build "%~dp0build" || goto :fail
"%~dp0build\test_core.exe" || goto :fail
exit /b 0
:fail
exit /b 1
