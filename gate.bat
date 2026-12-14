@echo off
setlocal
set "ROOT=%~dp0"
set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community"
set "PATH=%PATH%;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"

call "%ROOT%build.bat" Debug || exit /b 1
rem The mac/tty policy scripts are text-only. Run them on the real trees
rem here as well: the Windows ctest never builds those layers, so drift in
rem their sources would otherwise be found only on another machine.
cmake -DBRED4_SOURCE_DIR="%ROOT%." -P "%ROOT%tests\check_fs_policy_mac.cmake" || exit /b 1
cmake -DBRED4_SOURCE_DIR="%ROOT%." -P "%ROOT%tests\check_fs_policy_tty.cmake" || exit /b 1
rem A skipped test is a failure in the blocking gate as well: the JUnit
rem output goes through check_ctest_skips.cmake for Debug too.
ctest --test-dir "%ROOT%build" --output-on-failure -j1 -LE perf --no-tests=error --output-junit "%ROOT%build\ctest-junit.xml" || exit /b 1
cmake -DBRED4_CTEST_JUNIT="%ROOT%build\ctest-junit.xml" -P "%ROOT%tests\check_ctest_skips.cmake" || exit /b 1
ctest --test-dir "%ROOT%build" -L perf --repeat until-pass:3 --output-on-failure -j1 || echo perf run failed (non-blocking)

rem ReleaseStatic (the tag artifact: static CRT) is built and tested only
rem when explicitly requested.
if /I not "%~1"=="release" exit /b 0

call "%ROOT%build.bat" ReleaseStatic || exit /b 1
rem A release build must exercise the full stack: a skipped test is a
rem failure, so the JUnit output goes through check_ctest_skips.cmake.
ctest --test-dir "%ROOT%build\ReleaseStatic" --output-on-failure -j1 -LE perf --no-tests=error --output-junit "%ROOT%build\ReleaseStatic\ctest-junit.xml" || exit /b 1
cmake -DBRED4_CTEST_JUNIT="%ROOT%build\ReleaseStatic\ctest-junit.xml" -P "%ROOT%tests\check_ctest_skips.cmake" || exit /b 1
ctest --test-dir "%ROOT%build\ReleaseStatic" -L perf --repeat until-pass:3 --output-on-failure -j1 || echo perf run failed (non-blocking)
