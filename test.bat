@echo off
setlocal
set "ROOT=%~dp0"
set "MODE=%~1"
set "CFG=%~2"
if "%MODE%"=="" set "MODE=fast"
if "%CFG%"=="" set "CFG=Debug"
set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community"
set "PATH=%PATH%;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
if /I not "%CFG%"=="Debug" if /I not "%CFG%"=="Release" if /I not "%CFG%"=="ReleaseStatic" if /I not "%CFG%"=="Asan" goto :usage
set "TESTDIR=%ROOT%build"
if /I "%CFG%"=="Release" set "TESTDIR=%ROOT%build\Release"
if /I "%CFG%"=="ReleaseStatic" set "TESTDIR=%ROOT%build\ReleaseStatic"
if /I "%CFG%"=="Asan" set "TESTDIR=%ROOT%build\DebugAsan"

set "SEL="
if /I "%MODE%"=="fast"  set "SEL=-L fast"
if /I "%MODE%"=="core"  set "SEL=-L core -LE slow"
if /I "%MODE%"=="win32" set "SEL=-L win32"
if /I "%MODE%"=="slow"  set "SEL=-L slow"
if /I "%MODE%"=="full"  set "SEL=-LE perf"
if not defined SEL goto :usage

set "JUNIT="
if /I "%MODE%"=="full" if /I "%CFG%"=="Release" set "JUNIT=%TESTDIR%\ctest-junit.xml"
if /I "%MODE%"=="full" if /I "%CFG%"=="ReleaseStatic" set "JUNIT=%TESTDIR%\ctest-junit.xml"
if defined JUNIT (
  ctest --test-dir "%TESTDIR%" %SEL% --output-on-failure -j1 --no-tests=error --output-junit "%JUNIT%"
) else (
  ctest --test-dir "%TESTDIR%" %SEL% --output-on-failure -j1 --no-tests=error
)
if errorlevel 1 exit /b %ERRORLEVEL%
if defined JUNIT cmake -DBRED4_CTEST_JUNIT="%JUNIT%" -P "%ROOT%tests\check_ctest_skips.cmake"
exit /b %ERRORLEVEL%

:usage
echo usage: test.bat [fast^|core^|win32^|slow^|full] [Debug^|Release^|ReleaseStatic^|Asan]
exit /b 2
