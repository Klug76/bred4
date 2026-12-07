# lex_a test assets

## Что лежит

- `*.gold` — компактные фикстуры для ctest: одна строка файла = hex UTF-8
  текста строки, TAB, класс на каждый байт (0 = не подсвечено). Читаются
  `tests/test_brd_lex_a.c`; Node/oracle во время тестов не нужны.
- `src/highlighting-tests/` — корпус VS Code `highlighting-tests`
  (27 файлов, MIT, см. `src/LICENSE.vscode.txt`), с которого сняты
  oracle-дампы для `html.html`, `javascript.js`, `markdown.md`,
  `batch.bat`, `csharp.cs`, `powershell.ps1`, `yaml.yml`, `cpp.cpp`, `c.c`,
  `python.py`, `shellscript.sh`, `diff.diff`, `COMMIT_EDITMSG`,
  `git-rebase-todo`.
- `src/corpus/` — малые семплы из `lex_probe1/r5_runtime/corpus`:
  `json_small.json`, `ini_small.ini`, `html_small.html`, `css.css`,
  `php.php`, `xml_small.xml`, `csv.csv`, `typescript.ts`,
  `shaderlab.shader`, `hlsl.hlsl`, `haxe.hx`, `as3.as`, `reg_small.reg`,
  `cmake_small.cmake`, `swift.swift`, `docker.dockerfile`, `make.makefile`;
  `systemverilog.sv`, `tcl.tcl` и `latex.tex` — синтетические.
  `csv.csv` используется
  B-тестами CSV-семейства (A-грамматики у CSV больше нет). `html_small.html` — отдельный
  самостоятельный семпл (doctype, атрибуты, comment/script/style), не копия
  `highlighting-tests/html.html`. Большие стресс-файлы
  (`json_10m.json`, `xml_10m.xml`, `ini_1m.ini`, `sample_slice.bin`) не
  вендорятся — тесты генерируют нагрузку сами.
- `oracle/` — oracle-дампы `vscode-textmate` 9.3.2 (36 файлов): текст строк
  + scope-стеки. Используются только генератором golden, не тестами.

## Пересборка golden

```bat
python -I tools/make_lex_a_golden.py
python -I tools/make_lex_a_golden.py --check
```

`--check` сверяет checked-in `.gold` с пересборкой из `oracle/` и падает при
расхождении, отсутствующем oracle или лишнем `.gold`. `--oracle DIR`
позволяет взять внешний набор дампов.

Oracle для новой фикстуры снимается `tools/gen_lex_a_oracle.js` на Node,
встроенном в VS Code (macOS):

```sh
BRED4_VSCODE_APP="/Applications/Visual Studio Code.app" \
ELECTRON_RUN_AS_NODE=1 "/Applications/Visual Studio Code.app/Contents/MacOS/Code" \
  tools/gen_lex_a_oracle.js --grammars tools/grammars \
  --source tests/assets/lex_a/src/corpus/swift.swift --scope source.swift \
  --out tests/assets/lex_a/oracle/swift.swift.oracle.json
```

На Windows с обновляемым VS Code ресурсы могут лежать в версионной
подпапке (`<install>/<hash>/resources/app`); тогда `BRED4_VSCODE_APP`
указывает на `<hash>`, а запускается корневой `Code.exe`.

## Происхождение и лицензии

Грамматики — `tools/grammars/` (VS Code, MIT, `LICENSE.vscode.txt` там же).
SystemVerilog и Tcl — из `mshr-h/vscode-verilog-hdl-support` (MIT); их
upstream-лицензии лежат в `tools/grammars/systemverilog/` и
`tools/grammars/tcl/`, две вендорные правки описаны в `docs/third_party.md`.
Oracle снят `vscode-textmate` 9.3.2 + `vscode-oniguruma` (MIT), исходный
пробник — `lex_probe1/r3_oracle`; в поставку Node/Oniguruma не входят.
Корневая грамматика php — `text.html.php` (как в VS Code), `text.html.derivative`
резолвится в `text.html.basic` тем же алиасом, что и в генераторе.
Корпус `highlighting-tests` — MIT (VS Code); копия лицензии лежит рядом.
Семплы `src/corpus/` — из того же пробника, используются только для
воспроизводимости фикстур.

## Матрица покрытия

Каждый язык, для которого `brd_lex_vm_grammar()` возвращает таблицы, обязан
иметь хотя бы одну фикстуру; это проверяет `lex_a_golden.coverage`.
Текущие A-языки (30): JSON, INI, BAT, HTML, JS, TS, C#, PS, CSS, XML,
MD, PHP, YAML, ShaderLab, HLSL, Haxe, AS3, C/C++, Python, Registry, CMake,
Shell, Swift, Diff, Git Commit, Git Rebase, Docker, Makefile, SystemVerilog,
Tcl.
CSV/SCSV/TSV, WinSCP и Surfer Script — flat-сканер/B-тир, A-фикстур у них
нет. TS-семпл
`src/corpus/typescript.ts` синтетический (generics, decorators, unions,
enum); C#/PS/YAML/C/C++/Python — фикстуры из `highlighting-tests` (у C/C++ две:
`cpp` — oracle `source.cpp`, `c_sample` — oracle `source.c`, измеряет дельту
C-vs-C++); ShaderLab/HLSL/Haxe/AS3/Swift, Docker, Makefile, SystemVerilog и
Tcl — синтетические семплы из `src/corpus/`; Shell —
`highlighting-tests/shellscript.sh`; Diff/Git — `highlighting-tests`
(`diff.diff`, `COMMIT_EDITMSG`, `git-rebase-todo`).
