@echo off
if exist "input.txt" (
  echo unclosed block
for %i in (a b) do echo %i
for %%i in (a b)
if exist y
else echo no-if
goto missing
call :missing
