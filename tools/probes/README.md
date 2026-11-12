# tools/probes — historical debug probes

Not part of the project build. These are the WIC/DWrite probes, crop scripts
and input simulators used while investigating glyph/cluster bugs; the bug notes
in `docs/notes/bug_foo4_glyphs*.md` refer to them. `build_probe*.bat` compile a
probe from this directory and write its executable/object files to `%TEMP%`.
Generated PNGs belong in `temp/` and are disposable.
