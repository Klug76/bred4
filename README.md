# bred4

**EN** | [RU](README_RU.md)

bred4 is a from-scratch Windows text editor — a Notepad replacement and the
successor to bred2/bred3. It is built around its own monospace text grid rather
than around a text layout engine: DirectWrite supplies the glyphs, while column
positions, widths and hit-testing come from a cell model in which CJK, emoji and
tabs always occupy whole cells.

The core is portable C17 with no `windows.h` dependency; the application's only
C++ translation unit is a thin wrapper over the Direct2D/DirectWrite COM
headers. The platform baseline is Windows 7+ (Direct2D 1.0 / DirectWrite 1.0),
with a PerMonitorV2 manifest for high-DPI setups.

![Bred4 beta](docs/images/bred4-beta.gif)

## Highlights

- **Custom grid renderer** — viewport-only layout, horizontal slicing of very
  long lines, exact cell widths for CJK/emoji/combining clusters, glyph runs
  drawn per visible range.
- **Built for large files** — 512 MB text arena, per-line gap buffers and
  incremental cell caches; minified multi-megabyte lines and documents with
  around a million lines remain editable.
- **Editing** — unlimited undo/redo with coalescing and caret/selection restore,
  stream and block (column) selection, column clipboard, virtual space,
  configurable tab width, word wrap, split view, bracket matching, crosshair,
  line numbers, invisible characters, Ctrl+wheel zoom.
- **Search and replace** — Two-Way search, case and whole-word options,
  wrap-around, replace-all, search/replace history.
- **Syntax highlighting** — TextMate/VS Code grammars interpreted by an own
  Pike-VM engine (two tiers, 43 languages), including C/C++, C#,
  Python, TypeScript/JavaScript, JSON, HTML/CSS/XML, Markdown, PowerShell, PHP,
  LaTeX, CMake, Registry, YAML/Unity, HLSL/ShaderLab, Haxe, ActionScript 3,
  Shell/Bash, Swift, SystemVerilog/Verilog, Tcl, LS-DYNA, LS-PrePost, Diff,
  Git, Docker, Makefile, Surfer Script, nginx, Apache, Samba, systemd and
  ssh/sshd configs.
- **Diagnostics** — JSON/JSONC/JSONL (including JSON Schema), HTML/XML, CSS,
  CSV/TSV, Batch/CMD, Windows Registry, INI/Samba/systemd, nginx/Apache/SSH
  config, CMake/Dockerfile/Makefile, YAML flow/tabs, Markdown code fences,
  LaTeX environments/math, and structural SystemVerilog/Tcl balance checks
  with red squiggles, gutter markers, tooltips and F8 navigation.
- **Encodings** — UTF-8, UTF-16 LE/BE, windows-1251, KOI8-R, OEM-866; BOM and
  heuristic detection, per-extension hints, byte-preserving round-trips for
  undecodable input.
- **Windows integration** — one window per file/process, MRU with caret
  position, crash/session recovery, external-change detection, per-type
  settings, INI files under `%LOCALAPPDATA%\Bred4`.

## Status

Public beta. Persisted file formats (`settings.ini`, `find.ini`, `mru.ini`,
recovery containers) are not stable yet and may change without migration.
Feedback and bug reports: [Issues](../../issues) and [Discussions](../../discussions).

## Download

Windows builds are published on the releases page as
`bred4-<version>-windows-x64.exe` — a single self-contained exe. The C/C++
runtime is linked in, so it runs on **Windows 7 SP1 and later** without the
Visual C++ Redistributable. Printing (Ctrl+P) uses the system print UI on
Windows 10 version 1803 and later; on Windows 7 a built-in print window
with the classic print dialog takes over (no color emoji there).

## Building

Requires Visual Studio 2026 (VS 18) with the C++ workload and its bundled
CMake/Ninja:

```sh
build.bat Debug
```

Other configurations:

```sh
build.bat Release
build.bat ReleaseStatic
build.bat DebugAsan
build.bat DebugStatic
```

`ReleaseStatic` is the self-contained build: the C/C++ runtime is linked in,
so it runs on a clean machine and on Windows 7, where the current VC++
redistributable is not supported. `Release` keeps the dynamic CRT for
development.

Debug output goes to `build\` (with `compile_commands.json` for clangd); other
configurations use `build\<Config>`. The scripts expect Visual Studio at
`C:\Program Files\Microsoft Visual Studio\18\Community`; adjust `VSDIR` in
`build.bat` and `test.bat` if it is installed elsewhere.

### macOS and other non-Windows hosts

The GUI is Win32-only, but the core and the portable test suite build on any
C17 toolchain (verified on macOS by CI):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

On macOS this builds the core, the policy checks and the glyph-presentation
tests; the Win32 application, edit-control, renderer, clipboard and recovery
targets are not part of this configuration. The platform layer is enabled only
when `WIN32` is true.

## Tests

```sh
test.bat fast
test.bat full
```

`fast` is the iteration set (about 15 s in Debug); `full` is the blocking
suite. `test.bat core|win32|slow` selects narrower sets, and the optional second
argument selects `Debug` (default), `Release` or `Asan`. `gate.bat` runs the
Debug build, the full Debug test suite and non-blocking performance tests.

## Documentation

Design documents are in Russian:

- `docs/REQUIREMENTS.md` — requirements and status
- `docs/ARCHITECTURE.md` — architecture and invariants
- `docs/PLAN.md` — development milestones
- `memo.md` — engineering log

## License

[MIT](LICENSE). © 2026 Klug76.
