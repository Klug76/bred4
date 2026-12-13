import pathlib

A = (pathlib.Path(__file__).resolve().parents[2]
     / "assets" / "render" / "foo3.txt")


def ZWJ(s):
    return "\u200D".join(s)


LINES = [
    ("foo3: M2 visual - widths, chains, invisibles, mixed EOL", "crlf"),
    ("sandwich: \u0410\U0001F1EF\U0001F1F5\u0411\u732B\u0412\U0001F525\u0413", "crlf"),
    ("grid: \u0410\u65E5\u672C\u8A9E\u0411\u65E5\u672C\u8A9E\u0412", "crlf"),
    ("mixed: \u041F\u0440\u0438\u0432\u0435\u0442\U0001F44B\u65E5\u672C\u8A9E \uFF21\uFF22\uFF23\u3001\u3002", "lf"),
    ("halfwidth: \uFF71\uFF72\uFF73\uFF74\uFF75 \uFF76\uFF9E\uFF77\uFF9E\uFF78\uFF9E", "lf"),
    ("kana kanji: \u30AB\u30BF\u30AB\u30CA \u3072\u3089\u304C\u306A \u618B\u9B31 \U00020BB7", "cr"),
    ("skin: \U0001F44D\U0001F3FB \U0001F44D\U0001F3FD \U0001F44D\U0001F3FF "
        "\U0001F469\U0001F3FB\u200D\U0001F4BB "
        "\U0001F9D1\U0001F3FE\u200D\U0001F4BB", "crlf"),
    ("family: " + ZWJ(["\U0001F468", "\U0001F469", "\U0001F467", "\U0001F466"]) + " "
        + ZWJ(["\U0001F469", "\U0001F467", "\U0001F466"]) + " "
        + ZWJ(["\U0001F408", "\u2B1B"]) + " "
        + ZWJ(["\U0001F3F3\uFE0F", "\U0001F308"]), "crlf"),
    ("keycap: 1\uFE0F\u20E3 2\uFE0F\u20E3 3\uFE0F\u20E3 #\uFE0F\u20E3 *\uFE0F\u20E3", "lf"),
    ("vs: \u26A0 \u26A0\uFE0F \u2764 \u2764\uFE0F \u00A9 \u00A9\uFE0F", "lf"),
    ("flags: \U0001F1EF\U0001F1F5\U0001F1F7\U0001F1FA\U0001F1E9\U0001F1EA \U0001F3F1", "crlf"),
    ("combining: \u0439 \u0438\u0306 \u0435\u0301 \u0451", "crlf"),
    ("nbsp: x\u00A0\u0443\u00A0z", "crlf"),
    ("\u200Cinvis: a\uFEFFb\u200Dc", "lf"),
    ("tabs:\t\u0430\t\t\u0431", "crlf"),
    ("", "crlf"),
    ("", "crlf"),
    ("end: file ends with CRLF, EOF square after the arrows", "crlf"),
]

EOLS = {"crlf": b"\r\n", "lf": b"\n", "cr": b"\r", "none": b""}
data = b"".join(t.encode("utf-8") + EOLS[e] for t, e in LINES)
A.write_bytes(data)

stats = {k: sum(1 for _, e in LINES if e == k) for k in EOLS}
print(f"{A}: {len(data)} bytes, {len(LINES)} lines, " +
      " ".join(f"{k}={v}" for k, v in stats.items()))