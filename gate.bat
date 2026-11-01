@echo off
setlocal
set "ROOT=%~dp0"
set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community"
set "PATH=%PATH%;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"

call "%ROOT%build.bat" Debug || exit /b 1
ctest --test-dir "%ROOT%build" --output-on-failure -j1 || exit /b 1

call "%ROOT%build.bat" Release || exit /b 1
ctest --test-dir "%ROOT%build\Release" --output-on-failure -j1 || exit /b 1
