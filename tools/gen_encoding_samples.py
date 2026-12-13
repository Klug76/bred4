#!/usr/bin/env python3
"""Generate the synthetic encoding samples stored in assets/encodings/.

The public tree must not carry third-party sample texts. Two fixtures are
generated deterministically:

- `KOI8.TXT` — Russian prose encoded in KOI8-R (detector regression,
  `test_brd_detect/AssetKoi8Txt`);
- `mixed_eol.txt` — UTF-8 text with CRLF/LF/CR line endings (manual
  acceptance of the Mixed EOL display).

The historical third-party originals are kept outside the repository
(`local-assets/`, gitignored).

Run:  python -I tools/gen_encoding_samples.py [out_dir] [--check]
"""

import os
import sys

TARGET_KOI8_BYTES = 128 * 1024

SUBJECTS = [
    "редактор", "документ", "файл", "буфер обмена", "каретка", "строка",
    "панель", "поиск", "замена", "кодировка", "подсветка", "история",
    "выделение", "прокрутка", "клавиатура", "пользователь", "программа",
    "система", "память", "шрифт", "таблица", "разметка", "грамматика",
    "диагностика",
]
VERBS = [
    "открывает", "сохраняет", "проверяет", "показывает", "перемещает",
    "выделяет", "находит", "заменяет", "обновляет", "читает", "записывает",
    "сравнивает", "восстанавливает", "пересчитывает", "отображает",
    "сжимает", "расширяет", "копирует", "вставляет", "удаляет",
]
OBJECTS = [
    "строку", "символ", "файл", "документ", "фрагмент", "выделение",
    "позицию", "кодировку", "историю", "таблицу", "буфер", "панель",
    "окно", "текст", "разметку", "подсказку", "ошибку", "границы",
    "отступ", "перенос",
]
ADVERBS = [
    "быстро", "аккуратно", "точно", "плавно", "надёжно", "бережно",
    "постепенно", "сразу", "редко", "часто",
]
ADJECTIVES = [
    "текущий", "новый", "старый", "большой", "малый", "левый", "правый",
    "верхний", "нижний", "полный", "пустой", "скрытый",
]


def sentence(i):
    s = SUBJECTS[(i * 7 + 3) % len(SUBJECTS)]
    v = VERBS[(i * 11 + 5) % len(VERBS)]
    o = OBJECTS[(i * 13 + 2) % len(OBJECTS)]
    adv = ADVERBS[(i * 5 + 1) % len(ADVERBS)]
    adj = ADJECTIVES[(i * 3 + 4) % len(ADJECTIVES)]
    kind = i % 7
    if kind == 0:
        text = f"{s} {v} {adj} {o}."
    elif kind == 1:
        text = f"{s} {adv} {v} {o} ({i % 97})."
    elif kind == 2:
        text = f"\"{o.capitalize()}\" - {s} {v} {adv}."
    elif kind == 3:
        text = f"Если {s} {v} {o}, {adj} {s} {v} {o}."
    elif kind == 4:
        text = f"{s}: {v} {o} или {v} {adj} {o}?"
    elif kind == 5:
        text = f"{s} {v} {o} - {adv}, {adv} и {adv}."
    else:
        text = f"После {o} {s} {v} {adj} {o}; {s} {adv} {v} {o}."
    return text[0].upper() + text[1:]


def koi8_text():
    lines = []
    for i in range(20000):
        lines.append(sentence(i))
        if i % 6 == 5:
            lines.append("")
        if len("\n".join(lines).encode("koi8-r")) >= TARGET_KOI8_BYTES:
            break
    return "\n".join(lines).encode("koi8-r") + b"\n"


def mixed_eol_text():
    lines = [
        "Смешанные переводы строк: каждая строка завершается своим EOL.",
        "Первая строка заканчивается CRLF — так ходят файлы Windows.",
        "Вторая строка заканчивается LF — обычный вид Unix.",
        "Третья строка заканчивается CR — старый вариант Mac OS.",
        "Редактор должен показать Mixed и сохранить байты как есть.",
        "Кодировка файла — UTF-8 без BOM.",
        "Строки с кириллицей проверяют отображение и статус-бар.",
        "Таблица, отступ и перенос не должны ломать EOL-политику.",
        "Файл создан синтетическим генератором для приёмки.",
        "Оригинальный сторонний образец остался вне репозитория.",
    ]
    eols = [b"\r\n", b"\n", b"\r"]
    out = bytearray()
    for i, line in enumerate(lines):
        out += line.encode("utf-8")
        out += eols[i % len(eols)]
    return bytes(out)


def write(path, data):
    with open(path, "wb") as f:
        f.write(data)
    print(f"{path}: {len(data)} bytes")


def main(argv):
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    positional = [a for a in argv[1:] if not a.startswith("--")]
    out_dir = positional[0] if positional else os.path.join(
        root, "assets", "encodings")
    files = [
        (os.path.join(out_dir, "KOI8.TXT"), koi8_text()),
        (os.path.join(out_dir, "mixed_eol.txt"), mixed_eol_text()),
    ]
    if "--check" in argv[1:]:
        ok = True
        for path, data in files:
            current = None
            if os.path.exists(path):
                with open(path, "rb") as f:
                    current = f.read()
            if current != data:
                print(f"out of date: {path}", file=sys.stderr)
                ok = False
        if ok:
            print("ok: encoding samples")
        return 0 if ok else 1
    os.makedirs(out_dir, exist_ok=True)
    for path, data in files:
        write(path, data)
    return 0


if __name__ == "__main__":
    main(sys.argv)
