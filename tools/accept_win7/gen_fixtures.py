#!/usr/bin/env python3
"""Generate deterministic print-acceptance fixtures for the Win7 stand.

Grid assumptions: A4 portrait, 600 dpi, 10 pt base font, margins 20/15 mm
-> cell 46x97 px, 87 columns, 63 body rows per page (the probe values).
The manifest records the expected page and box counts the harness checks.
"""
import argparse
import json
import os


def write_text(path, lines):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=r"C:\HyperV\Win7\projects\bred4print\fixtures")
    args = ap.parse_args()
    out = args.out
    os.makedirs(out, exist_ok=True)

    # Default geometry at 12 pt: 52 rows per A4 page (58 with zero margins,
    # 48 on Letter, 34 on A4 landscape); 150 lines is 3 pages on A4.
    plain = ["P%03d R%03d alpha bravo charlie delta echo foxtrot golf hotel"
             % (i // 52 + 1, i % 52 + 1) for i in range(150)]
    write_text(os.path.join(out, "plain3.txt"), plain)

    syntax = [
        "/* syntax colors sample for the GDI print acceptance */",
        "#include <stdio.h>",
        "#include <string.h>",
        "",
        "#define ANSWER 42",
        "static int counter = 0;",
        "",
        "int add(int a, int b)",
        "{",
        "    // sum two operands and return the result",
        '    const char *tag = "sum";',
        '    printf("%s %d\\n", tag, a + b);',
        "    for (int i = 0; i < 3; i++) {",
        "        counter += i;",
        "    }",
        "    return a + b + ANSWER;",
        "}",
        "",
        "int main(void)",
        "{",
        "    int x = add(40, 2);",
        '    puts("done");',
        "    return x == 84 ? 0 : 1;",
        "}",
    ]
    write_text(os.path.join(out, "syntax.c"), syntax)
    mono_lines = ["mono probe line %02d: alpha bravo charlie delta echo foxtrot"
                  % i for i in range(10)]
    write_text(os.path.join(out, "mono.txt"), mono_lines)

    # 11 non-BMP clusters become boxes: 5 rows x 2 emoji + one ZWJ family.
    emoji = []
    for i in range(1, 6):
        emoji.append("emoji row %d: \U0001F600 \U0001F680 done" % i)
    emoji.append("family: \U0001F468\u200D\U0001F469\u200D\U0001F467 "
                 "box: \u25A1 warn: \u26A0")
    write_text(os.path.join(out, "emoji.txt"), emoji)

    diacritics = [
        "cafe\u0301 re\u0301sume\u0301 nai\u0308ve",
        "warning \u26A0\uFE0F and \u26A0 plain",
        "digit 1\uFE0F\u20E3 keycap and e\u0301 acute",
        "combining over base: a\u0300 e\u0301 i\u0302 o\u0303 u\u0308",
    ]
    write_text(os.path.join(out, "diacritics.txt"), diacritics)

    # 52 rows x 1000 pages exactly on A4 portrait at the default geometry.
    long_lines = ["L%05d alpha bravo charlie delta echo foxtrot golf hotel"
                  % i for i in range(52 * 1000)]
    write_text(os.path.join(out, "long1000.txt"), long_lines)

    manifest = {
        "grid": {"font_pt": 12, "rows_per_page_a4": 52,
                 "rows_per_page_a4_margins0": 58,
                 "rows_per_page_letter": 48,
                 "rows_per_page_a4_landscape": 34,
                 "dpi": 600, "font": "Consolas"},
        "files": {
            "plain3.txt": {"lines": len(plain), "pages": 3},
            "syntax.c": {"lines": len(syntax), "pages": 1},
            "mono.txt": {"lines": len(mono_lines), "pages": 1},
            "emoji.txt": {"lines": len(emoji), "pages": 1,
                          "boxes": 11},
            "diacritics.txt": {"lines": len(diacritics), "pages": 1,
                               "boxes": 0,
                               "keep_marks": ["\u0301", "\u26A0"],
                               "drop_marks": ["\uFE0F"]},
            "long1000.txt": {"lines": len(long_lines), "pages": 1000},
        },
    }
    with open(os.path.join(out, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
    print("fixtures written to", out)


if __name__ == "__main__":
    main()
