#!/usr/bin/env python3
"""Generate assets/perf/sample_lang.json for the mac perf gates.

The fixture is a deterministic pretty-printed JSON: one object per line so
the v-scroll path sees ~2960 logical rows, with enough tokens per line for
the row slicing to do real work. Used by tests/test_perf_mac.swift
(render_vscroll, paste_undo); regenerate only when the shape must change.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "assets" / "perf" / "sample_lang.json"
ROWS = 2960


def main() -> None:
    kinds = ("alpha", "beta", "gamma", "delta")
    lines = ["{", '  "items": [']
    for i in range(ROWS):
        comma = "," if i + 1 < ROWS else ""
        lines.append(
            f'    {{"id": {i}, "name": "entry-{i}", "kind": "{kinds[i % 4]}", '
            f'"active": {"true" if i % 3 else "false"}, '
            f'"score": {i % 997}.{i % 100:02d}}}{comma}'
        )
    lines += ["  ]", "}"]
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{OUT}: {len(lines)} lines, {OUT.stat().st_size} bytes")


if __name__ == "__main__":
    main()
