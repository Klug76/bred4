# bred4

**EN** | [RU](README_RU.md)

[![Download for Windows x64](https://img.shields.io/badge/download-Windows%20x64-2ea44f?style=for-the-badge&logo=windows)](https://github.com/Klug76/bred4/releases)

bred4 is a from-scratch text editor — a Notepad replacement and the successor
to bred2/bred3. It is built around its own monospace text grid rather than
around a text layout engine: DirectWrite supplies the glyphs, while column
positions, widths and hit-testing come from a cell model in which CJK, emoji and
tabs always occupy whole cells.

The core is portable C17 with no `windows.h` dependency. The Windows GUI adds a
few C++ translation units over Direct2D/DirectWrite (renderer, print painter and
WinRT frontend, dark chrome, system dialogs) plus vendored Darkmodelib; the
macOS GUI is Swift/AppKit and the console frontend (`br4`) is C17. The Windows
baseline is Windows 7+ (Direct2D 1.0 / DirectWrite 1.0), with a PerMonitorV2
manifest for high-DPI setups.

![Bred4 beta](docs/images/bred4-beta.gif)

## Highlights

- **Custom grid renderer** — viewport-only layout, horizontal slicing of very
  long lines, exact cell widths for CJK/emoji/combining clusters, glyph runs
  drawn per visible range.
- **Built for large files** — a 512 MB text pool with per-line gap buffers and
  incremental cell caches; documents are capped at 256 MB and around a million
  lines stay editable, as do minified multi-megabyte lines.
- **Editing** — undo/redo with coalescing and caret/selection restore (a 32 MiB
  history budget per document), stream and block (column) selection, column
  clipboard, virtual space, configurable tab width, word wrap, split view,
  bracket matching, crosshair, line numbers, invisible characters, Ctrl+wheel
  zoom.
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
- **Three frontends** — the Windows GUI (Direct2D, optional Direct3D 11
  backend), a native macOS GUI (AppKit/CoreText) and the console editor `br4`
  (ANSI cells, its own PDF print writer). They share one portable core.
- **Windows integration** — one window per file/process, MRU with caret
  position, crash/session recovery, external-change detection, per-type
  settings, INI files under `%LOCALAPPDATA%\Bred4`.

## Status

Public beta with three frontends on one core. Persisted file formats
(`settings.ini`, `find.ini`, `mru.ini`, `paths.ini`, recovery containers) are
not stable yet and may change without migration. Feedback and bug reports:
[Issues](../../issues) and [Discussions](../../discussions).

## Download

Windows builds are published on the releases page as
`bred4-<version>-windows-x64.exe` — a single self-contained exe. The C/C++
runtime is linked in, so it runs on **Windows 7 SP1 and later** without the
Visual C++ Redistributable. Printing (Ctrl+P) uses the system print UI on
Windows 10 version 1803 and later; on Windows 7 a built-in print window with the
classic print dialog takes over (no color emoji there). Print margins are set in
Settings → Print, in the Windows 7 print window, or with
`--margin-x-mm/--margin-y-mm` (0..50 mm, default 20/15); they are measured from
the printable area, so the paper margin is the printer's hardware margin plus
the setting.

Linux builds are published as `bred4-<version>-linux-x86_64.tar.gz` with the
`br4` terminal front-end. Requirements: x86_64, glibc 2.35 or later (Ubuntu
22.04+, Debian 12+) and a UTF-8 terminal; the archive needs no assets.
Saving a file you do not own can offer an elevated save via `sudo`; it works
only when `br4` and every parent directory up to `/` are root-owned and not
group/other-writable (a user-owned installation or a writable ancestor refuses
before `sudo` and offers Save As). `sudoedit` with `SUDO_EDITOR=br4` remains the
alternative.

macOS builds are produced by the `macos-release` workflow as an unsigned
`bred4-<version>-macos.zip` artifact. In the GUI the same print margins are set
in the print panel and in Settings → Print (0..50 mm, default 20/15); they are
measured from the printable area, so the paper margin is the printer's hardware
margin plus the setting. The console frontend is built from source;
`./install.sh` installs `br4` (and the terminal frontend needs no assets).
The macOS `br4` has no built-in elevated save; use `sudoedit` with
`SUDO_EDITOR=br4`.

## Building

### Windows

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

### macOS

Requires Xcode command-line tools (Swift 6) and Ninja. `./build.sh` defaults to
Release:

```sh
./build.sh            # Release -> build/Release/bred4.app
./build.sh Debug      # Debug   -> build/bred4.app
./build.sh DebugAsan  # C + TTY sanitizer tree, no Swift targets
./build.sh UBSan
./build.sh TSan
```

The macOS GUI is a Swift/AppKit bundle (`build[/Release]/bred4.app`); the same
tree also builds `br4` and the portable test suite.

### Linux and other non-Windows hosts

The core, the policy checks and the TTY frontend build with any C17 toolchain:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

The Win32 and macOS GUI targets are not part of this configuration; `br4` is.
See `docs/BUILD_LINUX.md` for older toolchains and the CentOS notes.

## Tests

```sh
test.bat fast
test.bat full
```

`fast` is the iteration set (about 20 s in Debug); `full` is the blocking
suite, including the slow checked-in-table verification. `test.bat
core|win32|slow` selects
narrower sets, and the optional second argument selects `Debug` (default),
`ReleaseStatic`, `Release` or `Asan`. `gate.bat` runs the Debug build, the
full Debug test suite and non-blocking performance tests; `gate.bat release`
builds and tests `ReleaseStatic` — the same configuration the tag ships.

On macOS/Linux the blocking suite is `ctest --test-dir build -LE perf`; the
sanitizer trees are built by `build.sh` (`DebugAsan`, `UBSan`, `TSan`). The
`generated_tables`/`generated_lex_vm`/`grammars_manifest` checks keep checked-in
generated tables and the grammar manifest in sync with their sources (they need
Python 3).

## Documentation

Design documents are in Russian:

- `docs/REQUIREMENTS.md` — requirements and status
- `docs/ARCHITECTURE.md` — architecture and invariants
- `docs/PLAN.md` — development milestones
- `docs/notes/` — per-stage plans, audits and handoffs
- `memo/facts-*.md` — durable engineering facts; `memo/log-*.md` — work logs
  (`memo.md` is the index)

## License

[MIT](LICENSE). © 2026 Klug76.
