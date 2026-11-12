@echo off
setlocal
pushd "%~dp0"
set "VS=C:\Program Files\Microsoft Visual Studio\18\Community"
set "PROTO=E:\cpp\work\bred4_deprecated_prototype"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
cl /nologo /O2 /W3 /DNDEBUG /std:c17 /c ^
  /I"%PROTO%\src" /I"%PROTO%\src\core" /I"%PROTO%\src\platform\win32" ^
  "%PROTO%\src\core\flo_pool.c" "%PROTO%\src\platform\win32\win_vmem.c" || exit /b 1
cl /nologo /O2 /W4 /DNDEBUG /utf-8 /c ^
  /I"%PROTO%\src" /I"%PROTO%\src\core" /I"%PROTO%\src\platform\win32" ^
  bench_enter.c || exit /b 1
link /nologo /OUT:bench_enter.exe bench_enter.obj flo_pool.obj win_vmem.obj || exit /b 1
popd
exit /b 0
