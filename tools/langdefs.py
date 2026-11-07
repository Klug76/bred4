#!/usr/bin/env python3
"""Language registry data: extensions, exact file names, first-line prefixes.

This is the single source for src/core/lex/brd_lang_table.c.  The first-line
prefixes are a small heuristic for files without a useful name (VS Code
firstLineMatch is a regexp; we keep literal, case-insensitive prefixes and
only for unambiguous starts).  Order matters: the most specific language
first.
"""

LANGS = [    {
        "id": "json",
        "exts": ["json", "jsonc", "jsonl"],
        "files": ["package.json", "tsconfig.json", "jsconfig.json",
                  "composer.json"],
        "first": ["{", "["],
    },
    {
        "id": "js",
        "exts": ["js", "mjs", "cjs", "jsx", "es6"],
        "files": [],
        "first": ["#!/usr/bin/env node", "\"use strict\"", "'use strict'"],
    },
    {
        "id": "ts",
        "exts": ["ts", "mts", "cts", "tsx"],
        "files": [],
        "first": [],
    },
    {
        "id": "css",
        "exts": ["css"],
        "files": [],
        "first": [],
    },
    {
        "id": "md",
        "exts": ["md", "markdown", "mdown", "mkd"],
        "files": [],
        "first": ["# ", "## ", "```"],
    },
    {
        "id": "cs",
        "exts": ["cs"],
        "files": [],
        "first": ["using system", "namespace "],
    },
    {
        "id": "ps",
        "exts": ["ps1", "psm1", "psd1"],
        "files": [],
        "first": ["#requires", "param(", "$erroractionpreference"],
    },
    {
        "id": "html",
        "exts": ["html", "htm", "xhtml", "shtml"],
        "files": [],
        "first": ["<!doctype html", "<html", "<head", "<body"],
    },
    {
        "id": "xml",
        "exts": ["xml", "xsl", "xsd", "svg", "csproj", "props", "targets",
                 "resx", "xaml"],
        "files": ["pom.xml", "web.config"],
        "first": ["<?xml"],
    },
    {
        "id": "ini",
        "exts": ["ini", "conf", "properties", "cfg", "editorconfig"],
        "files": [".editorconfig"],
        "first": [],
    },
    {
        "id": "bat",
        "exts": ["bat", "cmd"],
        "files": [],
        "first": ["@echo", "rem ", "::"],
    },
    {
        "id": "csv",
        "exts": ["csv"],
        "files": [],
        "first": [],
    },
    {
        "id": "php",
        "exts": ["php", "php3", "php4", "php5", "phtml", "phps"],
        "files": [],
        "first": ["<?php", "<?="],
    },
]

DISPLAY = {
    "json": "JSON",
    "js": "JavaScript",
    "ts": "TypeScript",
    "css": "CSS",
    "md": "Markdown",
    "cs": "C#",
    "ps": "PowerShell",
    "html": "HTML",
    "xml": "XML",
    "ini": "INI",
    "bat": "Batch",
    "csv": "CSV",
    "php": "PHP",
}
