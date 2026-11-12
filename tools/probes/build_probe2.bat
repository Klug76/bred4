@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
cl /nologo /EHsc /MD /W3 %~dp0wic_probe2.cpp /Fe:%TEMP%\wic_probe2.exe /Fo:%TEMP%\ d2d1.lib dwrite.lib windowscodecs.lib ole32.lib