@echo off
setlocal
set "CFG=%~1"
if "%CFG%"=="" set "CFG=Release"
set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community"
set "PATH=%PATH%;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" || goto :fail
rem Debug lives in build\ (clangd discovers its compile_commands.json only there);
rem other configs get their own dir and never touch the Debug artifacts
set "BUILDDIR=%~dp0build"
if /I not "%CFG%"=="Debug" set "BUILDDIR=%~dp0build\%CFG%"
cmake -S "%~dp0." -B "%BUILDDIR%" -G Ninja -DCMAKE_BUILD_TYPE=%CFG% || goto :fail
cmake --build "%BUILDDIR%" || goto :fail
"%BUILDDIR%\test_core.exe" || goto :fail
exit /b 0
:fail
exit /b 1
