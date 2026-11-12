#!/usr/bin/env python3
"""Generate the large acceptance inputs that are not stored in the repository.

Two Markdown corpora:

- default: the same repeated 8-line block `bench_lex --attach md` builds, so
  manual timings compare with the benchmark (a fence every 8 lines, worst
  case);
- `--realistic`: a round-robin of prose, lists, tables and fences (about one
  fence per 17 lines), closer to a real document.

Output defaults to `build/acceptance/bred4_md_10mb.md` (synthetic) or
`bred4_md_10mb_real.md` (`--realistic`); `--mb N` scales the target.

Run:  python -I tools/gen_acceptance_assets.py [out_path] [--realistic] [--mb N]
"""

import os
import sys

BLOCK = (b"# Heading\n\n```json\n{\"key\": 1}\n```\n\n"
         b"text **bold** _it_ `code`\n\n")
TARGET_MB = 10


def _b(text):
    return text.encode("utf-8")


REAL_BLOCKS = [
    _b("""## Section A

Paragraph with **bold**, *italic*, `inline code`, a [link](https://example.com),
and plain prose that wraps over a couple of lines. Lorem ipsum dolor sit amet,
consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore.

- first item
- second item with `code`
  - nested item
- [x] completed task

```python
def total(values):
    return sum(values)
```

More prose after the fence, with **formatting** and an ![image](pic.png).

"""),
    _b("""## Section B

| Name  | Value |
|:------|------:|
| alpha |     1 |
| beta  |     2 |

> quoted line
> > nested quote

```json
{"name": "bred4", "ok": true}
```

Text after the JSON fence with `code` and a [reference][ref].

[ref]: https://example.com

"""),
    _b("""## Section C

1. first
2. second
   1. nested
3. third

```javascript
export function greet(name) {
  return `hello ${name}`;
}
```

Привет, мир! Ελληνικά, 日本語, emoji 🎉 — строка с многобайтовым текстом.

```css
a { color: red; }
```

"""),
    _b("""## Section D

A paragraph that is deliberately a bit longer than usual so the inline scanner
has work to do: **bold text**, _italic text_, ~~strike~~, `code`, and a
[link](https://example.com "title") all in one line.

```yaml
key: value
list:
  - one
  - two
```

- bullet one
- bullet two
- bullet three

"""),
]


def main(argv):
    args = list(argv[1:])
    realistic = "--realistic" in args
    args = [a for a in args if a != "--realistic"]
    mb = TARGET_MB
    if "--mb" in args:
        i = args.index("--mb")
        if i + 1 >= len(args):
            raise SystemExit("--mb needs a value")
        mb = int(args[i + 1])
        del args[i:i + 2]
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    name = "bred4_md_%dmb%s.md" % (mb, "_real" if realistic else "")
    out = args[0] if args else os.path.join(repo, "build", "acceptance", name)
    target = mb * 1024 * 1024
    blocks = REAL_BLOCKS if realistic else [BLOCK]
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    written = 0
    i = 0
    with open(out, "wb") as f:
        while written + len(blocks[i % len(blocks)]) < target:
            block = blocks[i % len(blocks)]
            f.write(block)
            written += len(block)
            i += 1
    print(out, written)


if __name__ == "__main__":
    main(sys.argv)
