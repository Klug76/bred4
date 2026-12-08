#!/usr/bin/env python3
"""Generate the synthetic TrueType fixtures for test_print_tty.

Usage: python3 tools/gen_test_font.py [--check]

Two minimal fonts exercise both cmap paths of the print font reader:
  test_font_fmt4  — a format 4 subtable (BMP codes only);
  test_font_fmt12 — a format 12 subtable with a non-BMP code point.
Glyph advances include an exception (W is two cells wide) and a
zero-advance combining mark, so the PDF writer's W array is covered.
Outlines are empty: the reader never parses glyf and the PDF tests only
check structure.
"""

import struct
import sys
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_C = ROOT / "tests" / "test_print_tty_font_data.c"
OUT_H = ROOT / "tests" / "test_print_tty_font_data.h"

UPM = 2048
ASCENT = 1901
DESCENT = -483

# gid: 0 .notdef, 1 space, 2 A, 3 M, 4 e, 5 combining acute, 6 W (wide),
# 7 box, 8 Cyrillic A, 9 multiplication sign.
ADVANCES = [1233, 1233, 1233, 1233, 1233, 0, 2466, 1233, 1233, 1233]
MAP_BASE = [
    (0x20, 1), (0x41, 2), (0x4D, 3), (0x57, 6), (0x65, 4), (0xD7, 9),
    (0x301, 5), (0x410, 8), (0x25A1, 7),
]
MAP_FMT12 = MAP_BASE + [(0x1F600, 7)]


def checksum(data: bytes) -> int:
    if len(data) % 4:
        data += b"\0" * (4 - len(data) % 4)
    total = 0
    for i in range(0, len(data), 4):
        total = (total + struct.unpack_from(">I", data, i)[0]) & 0xFFFFFFFF
    return total


def pad4(b: bytes) -> bytes:
    return b + b"\0" * ((4 - len(b) % 4) % 4)


def cmap4(pairs):
    pairs = sorted(p for p in pairs if p[0] <= 0xFFFF)
    segs = []
    for cp, gid in pairs:
        if segs and cp == segs[-1][1] + 1 and gid == segs[-1][2] + (cp - segs[-1][0]):
            segs[-1] = (segs[-1][0], cp, segs[-1][2])
        else:
            segs.append((cp, cp, gid))
    segs.append((0xFFFF, 0xFFFF, 0))
    seg = len(segs)
    end = [s[1] for s in segs]
    start = [s[0] for s in segs]
    delta = [((s[2] - s[0]) & 0xFFFF) if s[0] != 0xFFFF else 1 for s in segs]
    range_off = [0] * seg

    sr = 2 * (1 << (seg.bit_length() - 1))
    es = seg.bit_length() - 1
    rs = 2 * seg - sr
    arrays = struct.pack(">%dH" % seg, *end) + b"\0\0"
    arrays += struct.pack(">%dH" % seg, *start)
    arrays += struct.pack(">%dH" % seg, *[(d & 0xFFFF) for d in delta])
    arrays += struct.pack(">%dH" % seg, *range_off)
    length = 14 + len(arrays)
    return (struct.pack(">HHH", 4, length, 0)
            + struct.pack(">HHHH", seg * 2, sr, es, rs) + arrays)


def cmap12(pairs):
    pairs = sorted(pairs)
    groups = []
    for cp, gid in pairs:
        if groups and cp == groups[-1][1] + 1 and gid == groups[-1][2] + (cp - groups[-1][0]):
            groups[-1] = (groups[-1][0], cp, groups[-1][2])
        else:
            groups.append((cp, cp, gid))
    hdr = struct.pack(">HHIII", 12, 0, 16 + 12 * len(groups), 0, len(groups))
    body = b"".join(struct.pack(">III", g[0], g[1], g[2]) for g in groups)
    return hdr + body


def build_font(advances, pairs, fmt):
    num_glyphs = len(advances)
    sub = cmap4(pairs) if fmt == 4 else cmap12(pairs)
    cmap = struct.pack(">HH", 0, 1)
    cmap += struct.pack(">HHI", 3, 1 if fmt == 4 else 10, 12)
    cmap += sub

    hmtx = b"".join(struct.pack(">Hh", a, 0) for a in advances)
    loca = b"\0" * (4 * (num_glyphs + 1))
    glyf = b"\0\0\0\0"

    head = struct.pack(
        ">IIIIHHqqhhhhHHhhh",
        0x00010000, 0x00010000, 0, 0x5F0F3CF5, 0x000B, UPM, 0, 0,
        0, -500, 1500, 2000, 0, 8, 2, 1, 0)
    hhea = struct.pack(
        ">IhhhHhhhhhhhhhhhH",
        0x00010000, ASCENT, DESCENT, 0, max(advances), 0, 0, 1500,
        1, 0, 0, 0, 0, 0, 0, 0, num_glyphs)
    maxp = struct.pack(">IHHHHHHHHHHHHHH",
                       0x00010000, num_glyphs, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)

    tables = {
        "cmap": cmap,
        "glyf": pad4(glyf),
        "head": head,
        "hhea": hhea,
        "hmtx": hmtx,
        "loca": loca,
        "maxp": maxp,
    }
    return assemble(tables)


def assemble(tables):
    tags = sorted(tables)
    count = len(tags)
    sr = 16 * (1 << (count.bit_length() - 1))
    es = count.bit_length() - 1
    offset = 12 + 16 * count
    dir_entries = []
    body = b""
    placements = {}
    for tag in tags:
        data = tables[tag]
        placements[tag] = offset + len(body)
        dir_entries.append(struct.pack(">4sIII", tag.encode(), checksum(data), placements[tag], len(data)))
        body += pad4(data)
    font = struct.pack(">IHHHH", 0x00010000, count, sr, es, 16 * count - sr)
    font += b"".join(dir_entries) + body
    head_off = placements["head"]
    font = bytearray(font)
    total = checksum(bytes(font))
    adj = (0xB1B0AFBA - total) & 0xFFFFFFFF
    struct.pack_into(">I", font, head_off + 8, adj)
    return bytes(font)


def c_array(name, data):
    lines = [f"const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    lines.append("};")
    lines.append(f"const uint32_t {name}_len = {len(data)}u;")
    return "\n".join(lines)


def main():
    font4 = build_font(ADVANCES, MAP_BASE, 4)
    font12 = build_font(ADVANCES, MAP_FMT12, 12)

    header = (
        "#pragma once\n"
        "#include <stdint.h>\n\n"
        "/* Generated by tools/gen_test_font.py; do not edit. */\n"
        "extern const uint8_t test_font_fmt4[];\n"
        "extern const uint32_t test_font_fmt4_len;\n"
        "extern const uint8_t test_font_fmt12[];\n"
        "extern const uint32_t test_font_fmt12_len;\n"
    )
    source = (
        "/* Generated by tools/gen_test_font.py; do not edit. */\n"
        "#include <stdint.h>\n\n"
        '#include "test_print_tty_font_data.h"\n\n'
        + c_array("test_font_fmt4", font4) + "\n\n"
        + c_array("test_font_fmt12", font12) + "\n"
    )

    if "--check" in sys.argv[1:]:
        ok = True
        for path, want in ((OUT_C, source), (OUT_H, header)):
            cur = path.read_text(encoding="utf-8") if path.exists() else ""
            if cur.replace("\r\n", "\n") != want:
                print(f"out of date: {path}", file=sys.stderr)
                ok = False
        if ok:
            print(f"ok: {OUT_C.name} / {OUT_H.name}")
        return 0 if ok else 1

    OUT_C.write_text(source, encoding="utf-8", newline="\n")
    OUT_H.write_text(header, encoding="utf-8", newline="\n")
    print(f"wrote {OUT_C.name} ({len(font4)} + {len(font12)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
