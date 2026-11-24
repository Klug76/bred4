@echo off
rem Bred4 visual sample for the Batch grammar.
setlocal EnableExtensions
set "APP=%~dp0bred4.exe"
set /a COUNT=0
if exist "%APP%" (
    echo Found: %APP%
    for %%F in ("%APP%") do echo Size: %%~zF bytes
) else (
    echo Missing: %APP%
    goto :missing
)
:loop
set /a COUNT+=1
if %COUNT% lss 3 goto :loop
echo Done, count=%COUNT%
exit /b 0
:missing
exit /b 1
