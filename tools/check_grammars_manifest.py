#!/usr/bin/env python3
"""Validate tools/grammars/manifest.json against the checked-in files.

Local path rules:
  extensions[*].files[].path  -- relative to tools/grammars/
  external[].files[]          -- tools/grammars/<dir>/<name>; `path` stays
                                 upstream-relative for provenance

Checks existence, `bytes` and `sha256`. No network access.

Usage: python3 -I tools/check_grammars_manifest.py
Exit code 0 when every record matches, 1 otherwise.
"""

import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / "tools" / "grammars"
MANIFEST = BASE / "manifest.json"


def check_file(errors, local, rec, where):
    if not local.is_file():
        errors.append(f"{where}: missing {local}")
        return
    data = local.read_bytes()
    if "bytes" in rec and len(data) != rec["bytes"]:
        errors.append(f"{where}: bytes {len(data)} != manifest {rec['bytes']}"
                      f" ({local.name})")
    if "sha256" in rec:
        got = hashlib.sha256(data).hexdigest()
        if got != rec["sha256"]:
            errors.append(f"{where}: sha256 {got} != manifest "
                          f"{rec['sha256']} ({local.name})")


def main():
    with open(MANIFEST, encoding="utf-8") as f:
        data = json.load(f)
    errors = []
    files = 0

    for ext, ent in sorted(data.get("extensions", {}).items()):
        for rec in ent.get("files", []):
            files += 1
            check_file(errors, BASE / rec["path"], rec, f"extensions.{ext}")

    for ent in data.get("external", []):
        d = BASE / ent["dir"]
        if not d.is_dir():
            errors.append(f"external.{ent['dir']}: missing directory {d}")
            continue
        for rec in ent.get("files", []):
            files += 1
            check_file(errors, d / rec["name"], rec, f"external.{ent['dir']}")

    for err in errors:
        print(err, file=sys.stderr)
    if errors:
        print(f"manifest: {len(errors)} problem(s) across {files} files",
              file=sys.stderr)
        return 1
    print(f"manifest: {files} files match")
    return 0


if __name__ == "__main__":
    sys.exit(main())
