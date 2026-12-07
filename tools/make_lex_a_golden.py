#!/usr/bin/env python3
"""Build compact golden fixtures for tier A from the vscode-textmate oracle.

Each output line is: <hex UTF-8 text>\t<hex class per byte>, where the
class digits use the same 16-class mapping as the table generator and
0 means "not highlighted". Oracle token offsets are UTF-16 units; they are
converted to byte offsets before classes are written.

Usage:
  python -I tools/make_lex_a_golden.py [--oracle DIR] [--out DIR]
"""

import argparse
import glob
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_ORACLE = os.path.join(ROOT, "tests", "assets", "lex_a", "oracle")
DEFAULT_OUT = os.path.join(ROOT, "tests", "assets", "lex_a")

FIXTURES = [
    ("json_small", "json_small.json"),
    ("ini_small", "ini_small.ini"),
    ("batch", "batch.bat"),
    ("html_small", "html_small.html"),
    ("html", "html.html"),
    ("markdown", "markdown.md"),
    ("php", "php.php"),
    ("javascript", "javascript.js"),
    ("css", "css.css"),
    ("xml_small", "xml_small.xml"),
    ("ts", "typescript.ts"),
    ("cs", "csharp.cs"),
    ("ps", "powershell.ps1"),
    ("yaml", "yaml.yml"),
    ("shaderlab", "shaderlab.shader"),
    ("hlsl", "hlsl.hlsl"),
    ("haxe", "haxe.hx"),
    ("as3", "as3.as"),
    ("cpp", "cpp.cpp"),
    ("c_sample", "c.c"),
    ("python", "python.py"),
    ("reg_small", "reg_small.reg"),
    ("cmake_small", "cmake_small.cmake"),
    ("sh", "shellscript.sh"),
    ("swift", "swift.swift"),
    ("diff", "diff.diff"),
    ("git_commit", "COMMIT_EDITMSG"),
    ("git_rebase", "git-rebase-todo"),
    ("docker", "docker.dockerfile"),
    ("make", "make.makefile"),
    ("systemverilog", "systemverilog.sv"),
    ("tcl", "tcl.tcl"),
    ("latex", "latex.tex"),
]


def scope_class(name):
    n = (name or "").lower()
    if n.startswith("invalid"):
        return 15
    if n.startswith("comment"):
        return 1
    if n.startswith("punctuation.definition.comment"):
        return 1
    if n.startswith("entity.section"):
        return 12
    if n.startswith("support.function.regname"):
        return 13
    # Markdown link titles and targets are one entity; the generic string
    # and markup rules below would split them into two colours.
    if n.startswith(("string.other.link", "markup.underline.link",
                     "constant.other.reference.link")):
        return 8
    if n.startswith("string"):
        return 2
    if n.startswith("keyword.operator"):
        return 10
    if n.startswith("keyword"):
        return 3
    if n.startswith("storage.modifier") and not n.startswith(
            ("storage.modifier.pointer", "storage.modifier.reference",
             "storage.modifier.array", "storage.modifier.lambda")):
        return 3
    if n.startswith(("storage.type.$0", "storage.type.$1")):
        return 3
    if n.startswith("storage.type.namespace"):
        return 3
    if n.startswith(("storage.type.extern", "storage.type.asm",
                     "storage.type.decltype")):
        return 3
    if n.startswith("storage.type.template") and not n.startswith(
            "storage.type.template.argument"):
        return 3
    if n.startswith(("storage.type.record", "storage.type.delegate",
                     "storage.type.event", "storage.type.operator",
                     "storage.type.accessor")):
        return 3
    if n.startswith("storage.type.type"):
        return 3
    if n.startswith("storage.type.internaldeclaration"):
        return 1
    if n.startswith(("storage.type.class", "storage.type.struct",
                     "storage.type.union", "storage.type.enum",
                     "storage.type.interface", "storage.type.trait",
                     "storage.type.function", "storage.type.const",
                     "storage.type.modifier")):
        return 3
    if n.startswith("constant.numeric"):
        return 4
    if n.startswith("constant"):
        return 5
    if n.startswith(("storage.type", "entity.name.type", "support.type",
                     "entity.name.class", "storage")):
        return 6
    if n.startswith("entity.other.inherited-class"):
        return 6
    if n.startswith(("entity.name.namespace", "entity.name.scope-resolution")):
        return 6
    if n.startswith("support.constant"):
        return 5
    if n.startswith("support.class"):
        return 6
    if n.startswith("support.other.attribute"):
        return 13
    # LaTeX wraps whole environments (itemize, tikz, ...) in
    # meta.function.environment; that scope is structural, not a function.
    if n.startswith("meta.function.environment"):
        return 0
    if n.startswith(("entity.name.function", "support.function",
                     "meta.function")):
        return 7
    if n.startswith(("variable", "entity.name.variable", "support.variable")):
        return 8
    if n.startswith("punctuation"):
        return 9
    if n.startswith("entity.name.tag") or n.startswith("meta.tag"):
        return 12
    if n.startswith("entity.other.attribute-name"):
        return 13
    if n.startswith(("markup.heading", "meta.heading")):
        return 3
    if n.startswith("markup.inline.raw"):
        return 2
    if n.startswith("markup"):
        return 14
    if n.startswith(("meta.preprocessor", "keyword.control.preprocessor")):
        return 11
    return 0


def utf16_map(text):
    """Map UTF-16 unit index -> Python code point index (inclusive end)."""
    out = []
    for i, ch in enumerate(text):
        out.append(i)
        if ord(ch) > 0xFFFF:
            out.append(i)
    out.append(len(text))
    return out


def line_classes(text, tokens):
    n = len(text.encode("utf-8"))
    cls = bytearray(n)
    u16 = utf16_map(text)
    for start, end, scopes in tokens:
        best = 0
        for sc in scopes:
            if sc.startswith(("meta.embedded.line",
                              "meta.embedded.expression")):
                best = 0
                continue
            c = scope_class(sc)
            if c:
                best = c
        if not best:
            continue
        a = u16[min(start, len(u16) - 1)]
        b = u16[min(end, len(u16) - 1)]
        ba = len(text[:a].encode("utf-8"))
        bb = len(text[:b].encode("utf-8"))
        for i in range(ba, min(bb, n)):
            cls[i] = best
    return bytes(cls)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", default=DEFAULT_ORACLE)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--check", action="store_true",
                    help="compare checked-in fixtures instead of writing")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    failed = False
    expected = {name + ".gold" for name, _src in FIXTURES}
    for name, src in FIXTURES:
        path = os.path.join(args.oracle, src + ".oracle.json")
        try:
            with open(path, encoding="utf-8") as f:
                doc = json.load(f)
        except OSError:
            print(f"{name}: MISSING ORACLE {path}")
            failed = True
            continue
        lines = []
        for line in doc["lines"]:
            text = line["text"]
            cls = line_classes(text, line.get("tokens") or [])
            raw = text.encode("utf-8")
            assert len(cls) == len(raw), (name, len(cls), len(raw))
            lines.append(raw.hex() + "\t" + "".join(f"{c:x}" for c in cls))
        text = "\n".join(lines) + "\n"
        dest = os.path.join(args.out, name + ".gold")
        if args.check:
            try:
                with open(dest, encoding="ascii", newline="\n") as f:
                    current = f.read()
            except OSError:
                current = None
            if current != text:
                print(f"{name}: OUT OF DATE {dest}")
                failed = True
            else:
                print(f"{name}: up to date")
        else:
            with open(dest, "w", encoding="ascii", newline="\n") as f:
                f.write(text)
            print(f"{name}: {len(lines)} lines, {dest}")
    if args.check:
        for path in sorted(glob.glob(os.path.join(args.out, "*.gold"))):
            if os.path.basename(path) not in expected:
                print(f"extra: {path}")
                failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
