#!/usr/bin/env python3
"""Inspect an XPS (OPC) file produced by the Win7 GDI print acceptance.

Reports page count and sizes, fonts, glyph runs, text features (non-BMP,
specific marks), fill colors and footer candidates as JSON.
"""
import argparse
import base64
import json
import os
import re
import struct
import sys
import zipfile
import xml.etree.ElementTree as ET

NS = {"x": "http://schemas.microsoft.com/xps/2005/06"}
FOOTER_RE = re.compile(r"^\s*(\d+)\s*/\s*(\d+)\s*$")
MARKS = (0x0300, 0x0301, 0x0302, 0x0303, 0x0308, 0x20E3, 0x25A1, 0x26A0,
         0xFE0F, 0x00E0, 0x00E9, 0x00EE, 0x00F5, 0x00FC)


def inspect_devmode(z):
    out = None
    try:
        if "Metadata/Job_PT.xml" not in z.namelist():
            return None
        root = ET.fromstring(z.read("Metadata/Job_PT.xml"))
        snap = None
        for el in root.iter():
            if el.tag.endswith("}ParameterInit") and el.attrib.get("name", "").endswith(
                    ":PageDevmodeSnapshot"):
                for child in el:
                    if child.tag.endswith("}Value") and child.text:
                        snap = child.text.strip()
        if not snap:
            return None
        d = base64.b64decode(snap)
        if len(d) < 100:
            return None
        fields, = struct.unpack_from("<I", d, 72)
        ori, = struct.unpack_from("<h", d, 76)
        paper, = struct.unpack_from("<h", d, 78)
        copies, = struct.unpack_from("<h", d, 86)
        color, = struct.unpack_from("<h", d, 92)
        dev = d[0:64].decode("utf-16le", "ignore").split("\x00", 1)[0]
        out = {"device": dev, "fields": fields, "paper": paper,
               "orientation": ori, "copies": copies, "color": color}
    except Exception:  # noqa: BLE001
        out = None
    return out


def parse_color(value):
    if not value:
        return None
    v = value.strip()
    if v.startswith("#"):
        h = v[1:]
        if len(h) == 8:
            return int(h[2:4], 16), int(h[4:6], 16), int(h[6:8], 16)
        if len(h) == 6:
            return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
    return None


def inspect(path):
    out = {
        "file": path,
        "bytes": None,
        "page_count": 0,
        "page_sizes": [],
        "landscape": False,
        "font_uris": [],
        "odttf_count": 0,
        "glyph_runs": 0,
        "text_chars": 0,
        "non_bmp_chars": 0,
        "mark_counts": {},
        "fills": [],
        "non_gray_fills": 0,
        "footers": [],
        "devmode": None,
        "error": None,
    }
    try:
        with zipfile.ZipFile(path) as z:
            names = z.namelist()
            import os
            out["bytes"] = os.path.getsize(path)
            out["odttf_count"] = sum(1 for n in names if n.lower().endswith(".odttf"))
            out["devmode"] = inspect_devmode(z)
            fdocs = sorted(n for n in names if n.lower().endswith(".fdoc"))
            pages = []
            for fd in fdocs:
                root = ET.fromstring(z.read(fd))
                base = fd.rsplit("/", 1)[0]
                for pc in root.findall("x:PageContent", NS):
                    src = pc.attrib.get("Source", "")
                    full = src.lstrip("/")
                    if "/" not in full:
                        full = base + "/" + full
                    pages.append(full)
            out["page_count"] = len(pages)
            sizes = []
            fonts = set()
            fills = set()
            marks = {}
            non_gray = 0
            for idx, page_name in enumerate(pages):
                if page_name not in names:
                    raise ValueError("page missing: " + page_name)
                root = ET.fromstring(z.read(page_name))
                w = float(root.attrib.get("Width", "0"))
                h = float(root.attrib.get("Height", "0"))
                if w and h:
                    sizes.append((round(w, 2), round(h, 2)))
                for g in root.iter("{http://schemas.microsoft.com/xps/2005/06}Glyphs"):
                    out["glyph_runs"] += 1
                    fu = g.attrib.get("FontUri")
                    if fu:
                        fonts.add(fu)
                    fill = g.attrib.get("Fill")
                    if fill:
                        fills.add(fill)
                        c = parse_color(fill)
                        if c and not (c[0] == c[1] == c[2]):
                            non_gray += 1
                    s = g.attrib.get("UnicodeString", "")
                    if s:
                        out["text_chars"] += len(s)
                        for ch in s:
                            cp = ord(ch)
                            if cp > 0xFFFF:
                                out["non_bmp_chars"] += 1
                            if cp in MARKS:
                                key = "%04X" % cp
                                marks[key] = marks.get(key, 0) + 1
                        m = FOOTER_RE.match(s)
                        if m:
                            out["footers"].append([idx + 1, s.strip()])
                for p in root.iter("{http://schemas.microsoft.com/xps/2005/06}Path"):
                    fill = p.attrib.get("Fill", "")
                    if fill:
                        fills.add(fill)
            out["page_sizes"] = [list(s) for s in sorted(set(sizes))]
            out["landscape"] = bool(sizes and sizes[0][0] > sizes[0][1])
            out["font_uris"] = sorted(fonts)
            out["fills"] = sorted(fills)
            out["non_gray_fills"] = non_gray
            out["mark_counts"] = marks
    except Exception as e:  # noqa: BLE001
        out["error"] = str(e)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("xps", nargs="+")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    results = [inspect(p) for p in args.xps]
    text = json.dumps(results if len(results) > 1 else results[0], indent=2)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        print(text)
    if any(r["error"] for r in results):
        sys.exit(2)


if __name__ == "__main__":
    main()
