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
  - op coordinates are text-line indices, which match doc rows;
  - a single-line replace splits on the common prefix/suffix at a
    cluster boundary: added text goes through INSERT when it is
    typing-safe (brd_edit_text drops control bytes and repairs invalid
    UTF-8), otherwise through CARET+PASTE; removed text is a phrase
    DELETE_SEL; a removed single line is a CUT (clipboard is faked by
    the interpreter).

Usage:
  python3 -I tools/gen_edit_replay.py \
      --file src/platform/tty/tty_session.c --revs 8 \
      --file src/platform/win32/win_file_io.c --from-sha <sha> \
      --max-hunk-lines 400 --max-steps 12
"""
import argparse
import difflib
import subprocess
import sys
import unicodedata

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


def is_typing_safe(text: bytes) -> bool:
    """INSERT replays through brd_edit_text, which drops control bytes
    (including tab/CR/LF and DEL) and turns invalid UTF-8 into U+FFFD;
    only printable valid UTF-8 survives byte-exactly."""
    try:
        text.decode("utf-8")
    except UnicodeDecodeError:
        return False
    return all(b >= 0x20 and b != 0x7F for b in text)


def _extend_like(cp: int) -> bool:
    """Grapheme-continuation codepoints (the conservative approximation
    of the core cluster map): combining marks, ZWJ/ZWNJ, variation
    selectors."""
    if cp in (0x200C, 0x200D) or 0xFE00 <= cp <= 0xFE0F:
        return True
    return unicodedata.category(chr(cp)) in ("Mn", "Me", "Mc")


def _pairing_like(cp: int) -> bool:
    """Codepoints that pair with a neighbour (regional indicators, Hangul
    jamo V/T): the split must not land inside such a pair, and pairing
    needs sequence context the emitter does not track — refuse."""
    return (0x1F1E6 <= cp <= 0x1F1FF or 0x1160 <= cp <= 0x11FF
            or 0xD7B0 <= cp <= 0xD7FF)


def _cp_at(data: bytes, pos: int, end: int):
    """Decode the codepoint starting at pos; None on a broken sequence."""
    b = data[pos]
    width = 1 if b < 0x80 else 2 if b < 0xE0 else 3 if b < 0xF0 else 4
    try:
        return data[pos:pos + width].decode("utf-8")
    except UnicodeDecodeError:
        return None


def _boundary_ok(line: bytes, p: int) -> bool:
    """Is byte offset p a cluster boundary in line? brd_edit_set_caret
    snaps the caret through a merged cluster (join_col), so a CARET or
    INSERT op with a mid-cluster col would land elsewhere."""
    if p <= 0 or p >= len(line):
        return p == 0 or p == len(line)
    prev = _cp_at(line, 0, 0)
    # walk codepoints up to the boundary
    i, prev = 0, None
    while i < p:
        cp = _cp_at(line, i, p)
        if cp is None:
            return False
        prev = cp
        i += len(cp.encode("utf-8"))
    nxt = _cp_at(line, p, len(line))
    if nxt is None:
        return False
    if _pairing_like(ord(prev)) or _pairing_like(ord(nxt)):
        return False
    return not _extend_like(ord(prev)) and not _extend_like(ord(nxt))


def split_intra_line(old: bytes, new: bytes):
    """Common prefix/suffix split of one changed line into
    (prefix_len, old_mid, new_mid); None when there is no confident
    split (caller falls back to the whole-line SELECT+PASTE)."""
    if old == new:
        return None
    n = min(len(old), len(new))
    p = 0
    while p < n and old[p] == new[p]:
        p += 1
    s = 0
    while s < n - p and old[len(old) - 1 - s] == new[len(new) - 1 - s]:
        s += 1
    # byte equality can split a multi-byte codepoint; back off to UTF-8
    # boundaries before the cluster checks
    while p > 0 and (old[p] & 0xC0) == 0x80:
        p -= 1
    while s > 0 and (old[len(old) - s] & 0xC0) == 0x80:
        s -= 1
    if not _boundary_ok(old, p):
        return None
    old_mid = old[p:len(old) - s]
    new_mid = new[p:len(new) - s]
    if old_mid == new_mid:
        return None
    return p, old_mid, new_mid


def intra_line_ops(row, old_line, new_line):
    """Fine-grained ops for a single-line replace; empty list = the
    whole-line SELECT+PASTE fallback."""
    split = split_intra_line(old_line, new_line)
    if split is None:
        return []
    p, old_mid, new_mid = split
    if not old_mid:
        # typed text: INSERT when brd_edit_text would keep the bytes,
        # otherwise paste (raw bytes, still byte-exact)
        kind = "REPLAY_INSERT" if is_typing_safe(new_mid) else "REPLAY_PASTE"
        return [("REPLAY_CARET", row, p, 0, 0, None),
                (kind, 0, 0, 0, 0, new_mid)]
    if not new_mid:
        return [("REPLAY_SELECT", row, p, row, p + len(old_mid), None),
                ("REPLAY_DELETE_SEL", 0, 0, 0, 0, None)]
    return [("REPLAY_SELECT", row, p, row, p + len(old_mid), None),
            ("REPLAY_PASTE", 0, 0, 0, 0, new_mid)]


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
            if tag == "delete":
                if at_eof:
                    step.ops.append(("REPLAY_SELECT", -1, si1, 0, 0, None))
                else:
                    step.ops.append(("REPLAY_SELECT", si1, 0, si2, 0, None))
                # one removed line reads as a line cut; longer runs delete
                # without the clipboard
                step.ops.append(
                    ("REPLAY_CUT" if i2 - i1 == 1 else "REPLAY_DELETE_SEL",
                     0, 0, 0, 0, None))
            elif i2 - i1 == 1 and j2 - j1 == 1:
                fine = intra_line_ops(si1, base_lines[i1], next_lines[j1])
                if fine:
                    step.ops.extend(fine)
                else:
                    if at_eof:
                        step.ops.append(("REPLAY_SELECT", -1, si1, 0, 0, None))
                    else:
                        step.ops.append(
                            ("REPLAY_SELECT", si1, 0, si2, 0, None))
                    step.ops.append(("REPLAY_PASTE", 0, 0, 0, 0,
                                     b"".join(next_lines[j1:j2])))
            else:
                if at_eof:
                    step.ops.append(("REPLAY_SELECT", -1, si1, 0, 0, None))
                else:
                    step.ops.append(("REPLAY_SELECT", si1, 0, si2, 0, None))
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
                    help="per --file: start the window at this commit and "
                         "move forward (the commit plus its descendants "
                         "that touch the file)")
    ap.add_argument("--revs", type=int, default=8,
                    help="edit steps per case; the base revision is the "
                         "oldest of the newest revs+1 commits that touch "
                         "the file")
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
    hist = {}
    for case in cases:
        for step, _ in case["steps"]:
            for op in step.ops:
                hist[op[0]] = hist.get(op[0], 0) + 1
    print("ops: " + ", ".join(f"{k[7:].lower()}={v}"
                              for k, v in sorted(hist.items())))
    print(f"wrote {args.out}: {len(cases)} cases, "
          f"{sum(len(c['steps']) for c in cases)} steps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
