# assets/bench

- `sample.cpp` — 67.5-KB C++ corpus (2247 lines, deep indentation) used for
  lexer measurements:

  ```bat
  build\bench_lex.exe --profile assets\bench\sample.cpp
  build\bench_lex.exe --view assets\bench\sample.cpp 0 80
  ```

- `bench_enter/` — historical Enter-at-top benchmark from the deprecated
  prototype: `bench_enter.c`, `build.bat`, `results.txt`. It is not part of
  the project build; the prototype path in `build.bat` is expected to exist
  only on the author's machine.
