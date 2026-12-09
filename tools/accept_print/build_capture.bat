@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1
cd /d %~dp0
cl /nologo /EHsc /O2 /W4 /D_WIN32_WINNT=0x0A00 /DUNICODE /D_UNICODE ^
   guest\capture_dxgi.cpp /Fe:guest\capture_dxgi.exe /Fo:%TEMP%\capture_dxgi.obj ^
   d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib
