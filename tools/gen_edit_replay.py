#!/usr/bin/env python3
"""Generate the edit replay corpus (tests/test_edit_replay_data.c).

Takes real revisions of repository files from git history, diffs them at
line granularity and emits op scripts the replay test runs over the core
edit state. The result is checked in; tests never call git.

Engine conventions the emitter relies on (verified by the spike cases):
  - a paste over an active selection replaces it in one undo op;
  - every inserted line break takes doc->paste_eol (the first EOL of the
    loaded file), so cases only use files with a uniform EOL and steps
    that would introduce a different EOL are skipped;
  - REPLAY_SELECT/CARET with row -1 resolve to EOF against the live doc;
  - op coordinates are text-line indices, which match doc rows.

Usage:
  python3 -I tools/gen_edit_replay.py \
      --file src/platform/tty/tty_session.c --last 8 \
      --file src/platform/win32/win_file_io.c --last 3 \
      --max-hunk-lines 400 --max-steps 12
"""
import argparse
import difflib
import re
import subprocess
import sys

MAX_OP_TEXT = 1 << 20


def run_git(*args):
    out = subprocess.run(["git", *args], capture_output=True, check=True)
    return out.stdout


def split_lines(data: bytes):
    lines, start, i = [], 0, 0
    while i < len(data):
        ch = data[i:i + 1]
        if ch == b"\n":
            lines.append(data[start:i + 1])
            start = i + 1
        elif ch == b"\r":
            if data[i + 1:i + 2] == b"\n":
                i += 1
            lines.append(data[start:i + 1])
            start = i + 1
        i += 1
    if start < len(data):
        lines.append(data[start:])
    return lines


def first_eol(lines):
    for line in lines:
        if line.endswith(b"\r\n"):
            return b"\r\n"
        if line.endswith(b"\n"):
            return b"\n"
        if line.endswith(b"\r"):
            return b"\r"
    return None


def eol_of(line):
    if line.endswith(b"\r\n"):
        return b"\r\n"
    if line.endswith(b"\n"):
        return b"\n"
    if line.endswith(b"\r"):
        return b"\r"
    return None


def c_escape_tokens(data: bytes):
    """Escape tokens for a C string literal; octal escapes only (never
    hex, so a following digit cannot be swallowed). Each token is one
    original byte, never split across chunks."""
    for byte in data:
        ch = bytes([byte])
        if ch == b"\\":
            yield "\\\\"
        elif ch == b'"':
            yield '\\"'
        elif ch == b"\n":
            yield "\\n"
        elif ch == b"\r":
            yield "\\r"
        elif ch == b"\t":
            yield "\\t"
        elif 0x20 <= byte <= 0x7E:
            yield chr(byte)
        else:
            yield "\\%03o" % byte


def c_string(data: bytes, indent: str) -> str:
    if b"\x00" in data:
        raise ValueError("NUL byte in corpus text")
    chunks, cur, width = [], "", 64
    prev_octal = False
    for token in c_escape_tokens(data):
        # MSVC /WX (C4125) errors on a digit right after an octal escape;
        # a chunk break ends the literal token, so the digit starts a
        # fresh one and the bytes survive concatenation unchanged.
        break_here = (len(cur) + len(token) > width and cur) or \
            (prev_octal and token.isdigit())
        if break_here:
            chunks.append(cur)
            cur = ""
        cur += token
        prev_octal = len(token) == 4 and token[0] == "\\"
    chunks.append(cur)
    if len(chunks) == 1:
        return f'{indent}"{chunks[0]}"'
    lines = [f'{indent}"{chunks[0]}"']
    for chunk in chunks[1:]:
        lines.append(f'{indent}"{chunk}"')
    return "\n".join(lines)


class Step:
    def __init__(self):
        self.ops = []          # (kind, a, b, c, d, text_bytes or None)
        self.undo_check = 1
        self.note = ""


def translate_step(base_lines, next_lines, max_hunk):
    """Diff two revisions; None = the step is not replayable."""
    eol = first_eol(base_lines)
    for line in next_lines:
        le = eol_of(line)
        # New lines must carry the doc's paste_eol (or no EOL at EOF).
        if le is not None and eol is not None and le != eol:
            return None, "introduces a foreign EOL"
    matcher = difflib.SequenceMatcher(a=base_lines, b=next_lines, autojunk=False)
    step = Step()
    delta = 0
    for tag, i1, i2, j1, j2 in matcher.get_opcodes():
        if tag == "equal":
            continue
        if (i2 - i1) > max_hunk or (j2 - j1) > max_hunk:
            return None, "hunk exceeds --max-hunk-lines"
        si1, si2 = i1 + delta, i2 + delta
        # EOF is a property of the ORIGINAL coordinates: i2 == the base
        # line count means the group runs through the end of the file
        # (whatever the running delta is — EOF is EOF).
        at_eof = i2 == len(base_lines)
        if tag == "delete" or (i2 > i1 and j2 > j1):
            if at_eof:
                step.ops.append(("REPLAY_SELECT", -1, si1, 0, 0, None))
            else:
                step.ops.append(("REPLAY_SELECT", si1, 0, si2, 0, None))
            if tag == "delete":
                step.ops.append(("REPLAY_DELETE_SEL", 0, 0, 0, 0, None))
            else:
                text = b"".join(next_lines[j1:j2])
                step.ops.append(("REPLAY_PASTE", 0, 0, 0, 0, text))
        elif tag == "insert":
            if i1 == len(base_lines):
                step.ops.append(("REPLAY_CARET", -1, 0, 0, 0, None))
            else:
                step.ops.append(("REPLAY_CARET", si1, 0, 0, 0, None))
            text = b"".join(next_lines[j1:j2])
            step.ops.append(("REPLAY_PASTE", 0, 0, 0, 0, text))
        else:  # pragma: no cover - replace handled above
            return None, f"unexpected opcode {tag}"
        delta += (j2 - j1) - (i2 - i1)
    if not step.ops:
        return None, "no textual change"
    mutations = sum(1 for op in step.ops
                    if op[0] in ("REPLAY_PASTE", "REPLAY_DELETE_SEL",
                                 "REPLAY_CUT", "REPLAY_INSERT"))
    step.undo_check = 1 if mutations == 1 else 0
    return step, ""


def build_case(path, revs_wanted, max_hunk, max_steps, index, verbose,
               from_sha):
    if from_sha:
        revs = run_git("rev-list", "--reverse", "--ancestry-path",
                       f"{from_sha}..HEAD", "--", path).decode().split()
        revs = [from_sha] + revs[:revs_wanted]
    else:
        revs = run_git("rev-list", "--reverse", "--max-count",
                       str(revs_wanted + 1), "HEAD", "--", path).decode().split()
    if len(revs) < 2:
        return None
    base_sha = revs[0]
    base = run_git("show", f"{base_sha}:{path}")
    steps, notes = [], []
    for sha in revs[1:]:
        if len(steps) >= max_steps:
            notes.append(f"truncated at {max_steps} steps")
            break
        nxt = run_git("show", f"{sha}:{path}")
        step, why = translate_step(split_lines(base), split_lines(nxt),
                                   max_hunk)
        short = sha[:8]
        if step is None:
            notes.append(f"stop before {short}: {why}")
            break
        steps.append((step, nxt))
        base = nxt
    if not steps:
        return None
    if verbose:
        for i, (step, _) in enumerate(steps):
            kinds = "+".join(op[0][7:].lower() for op in step.ops
                             if op[0] != "REPLAY_SELECT")
            print(f"  {path} step {i}: {kinds} "
                  f"(undo_check={step.undo_check})")
    return {"name": path, "base_sha": base_sha, "steps": steps,
            "notes": notes, "index": index}


def emit(cases, out_path):
    lines = []
    lines.append("/* Generated by tools/gen_edit_replay.py from git")
    lines.append(" * history; do not edit. Rerun the tool to refresh the")
    lines.append(" * corpus after the history moves. */")
    lines.append("#include <stddef.h>")
    lines.append("")
    lines.append('#include "test_edit_replay_data.h"')
    lines.append("")
    for case in cases:
        idx = case["index"]
        rev_arrays = [f"case{idx}_rev0"]
        lines.append(f'static const char case{idx}_rev0[] =')
        lines.append(c_string(run_git("show", f"{case['base_sha']}:{case['name']}"), "    ") + ";")
        for s, (step, nxt) in enumerate(case["steps"]):
            arr = f"case{idx}_rev{s + 1}"
            rev_arrays.append(arr)
            lines.append(f"static const char {arr}[] =")
            lines.append(c_string(nxt, "    ") + ";")
        for s, (step, _) in enumerate(case["steps"]):
            lines.append(f"static const EditReplayOp case{idx}_ops{s}[] = {{")
            for op in step.ops:
                kind, a, b, cc, d, text = op
                if text is None:
                    lines.append(f"    {{ {kind}, {a}, {b}, {cc}, {d}, NULL }},")
                else:
                    lines.append(f"    {{ {kind}, {a}, {b}, {cc}, {d},")
                    lines.append(c_string(text, "        ") + " },")
            lines.append("};")
        lines.append(f"static const EditReplayStep case{idx}_steps[] = {{")
        for s, (step, _) in enumerate(case["steps"]):
            lines.append(f"    {{ case{idx}_ops{s}, {len(step.ops)}, "
                         f"case{idx}_rev{s + 1}, case{idx}_rev{s}, "
                         f"{step.undo_check} }},")
        lines.append("};")
        lines.append("")
        case["rev_arrays"] = rev_arrays
    lines.append("const EditReplayCase replay_cases[] = {")
    for case in cases:
        revs = case["rev_arrays"]
        lines.append(f'    {{ "{case["name"]}", {revs[0]}, '
                     f'case{case["index"]}_steps, {len(case["steps"])} }},')
    lines.append("};")
    lines.append("")
    lines.append(f"const int replay_case_count = {len(cases)};")
    lines.append("")
    with open(out_path, "w", newline="\n") as f:
        f.write("\n".join(lines))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--file", action="append", required=True)
    ap.add_argument("--from-sha", action="append", default=None,
                    help="per --file: start the window at this commit "
                         "(first rev-list entry that touches the file "
                         "afterwards)")
    ap.add_argument("--revs", type=int, default=8,
                    help="edit steps per case, starting at the oldest "
                         "commit that touches the file")
    ap.add_argument("--max-hunk-lines", type=int, default=400)
    ap.add_argument("--max-steps", type=int, default=12)
    ap.add_argument("--out", default="tests/test_edit_replay_data.c")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    cases = []
    for i, path in enumerate(args.file):
        from_sha = (args.from_sha[i]
                    if args.from_sha and i < len(args.from_sha) else None)
        case = build_case(path, args.revs, args.max_hunk_lines,
                          args.max_steps, i, args.verbose, from_sha)
        if case is None:
            print(f"skip {path}: no replayable steps", file=sys.stderr)
            continue
        cases.append(case)
        for note in case["notes"]:
            print(f"  {path}: {note}")
    if not cases:
        print("no cases generated", file=sys.stderr)
        return 1
    emit(cases, args.out)
    print(f"wrote {args.out}: {len(cases)} cases, "
          f"{sum(len(c['steps']) for c in cases)} steps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
