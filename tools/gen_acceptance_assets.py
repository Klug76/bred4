#!/usr/bin/env python3
"""Generate the large acceptance input that is not stored in the repository.

The 10-MB Markdown file is the same repeated block `bench_lex --attach md`
builds, so manual timings can be compared with the benchmark. Output defaults
to `build/acceptance/bred4_md_10mb.md`.

Run:  python -I tools/gen_acceptance_assets.py [out_path]
"""

import os
import sys

BLOCK = (b"# Heading\n\n```json\n{\"key\": 1}\n```\n\n"
         b"text **bold** _it_ `code`\n\n")
TARGET = 10 * 1024 * 1024


def main(argv):
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = argv[1] if len(argv) > 1 else os.path.join(
        repo, "build", "acceptance", "bred4_md_10mb.md")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "wb") as f:
        written = 0
        while written + len(BLOCK) < TARGET:
            f.write(BLOCK)
            written += len(BLOCK)
    print(out, written)


if __name__ == "__main__":
    main(sys.argv)
