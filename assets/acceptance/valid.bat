@echo off
if exist "input.txt" (
  echo found
) else (
  echo missing
)
for %%i in (a b) do echo %%i
for /l %%i in (1 1 3) do (
  echo %%i
)
:done
goto done
goto :eof
