#!/usr/bin/env python3
"""Language registry data: extensions, exact file names, first-line prefixes,
bracket pairs and auto-closing pairs.

This is the single source for src/core/lex/brd_lang_table.c.  The first-line
prefixes are a small heuristic for files without a useful name (VS Code
firstLineMatch is a regexp; we keep literal, case-insensitive prefixes and
only for unambiguous starts).  Order matters: the most specific language
first.

Bracket and auto-closing pairs are transcribed from the VS Code built-in
language configurations at commit 90ca413d (the grammar manifest commit):
extensions/<lang>/language-configuration.json, MIT.  Languages whose VS Code
configuration does not exist (ini, bat) keep the previous generic set; csv
has no pairs.  The optional third element of an auto pair lists `notIn`
scopes; only "string" and "comment" are represented.
"""

LANGS = [
    {
        "id": "json",
        "exts": ["json", "jsonc", "jsonl", "asmdef", "asmref",
                 "shadergraph", "shadersubgraph"],
        "files": ["package.json", "tsconfig.json", "jsconfig.json",
                  "composer.json"],
        "first": ["{", "["],
        "brackets": [("{", "}"), ("[", "]")],
        "auto": [
            ("{", "}", ("string",)),
            ("[", "]", ("string",)),
            ("(", ")", ("string",)),
            ("'", "'", ("string",)),
            ("\"", "\"", ("string", "comment")),
            ("`", "`", ("string", "comment")),
        ],
    },
    {
        "id": "js",
        "exts": ["js", "mjs", "cjs", "jsx", "es6"],
        "files": [],
        "first": ["#!/usr/bin/env node", "\"use strict\"", "'use strict'"],
        "brackets": [("${", "}"), ("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("${", "}"),
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("'", "'", ("string", "comment")),
            ("\"", "\"", ("string",)),
            ("`", "`", ("string", "comment")),
            ("/**", " */", ("string",)),
        ],
    },
    {
        "id": "ts",
        "exts": ["ts", "mts", "cts", "tsx"],
        "files": [],
        "first": [],
        "brackets": [("${", "}"), ("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("${", "}"),
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("'", "'", ("string", "comment")),
            ("\"", "\"", ("string",)),
            ("`", "`", ("string", "comment")),
            ("/**", " */", ("string",)),
        ],
    },
    {
        "id": "css",
        "exts": ["css"],
        "files": [],
        "first": [],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("{", "}", ("string", "comment")),
            ("[", "]", ("string", "comment")),
            ("(", ")", ("string", "comment")),
            ("\"", "\"", ("string", "comment")),
            ("'", "'", ("string", "comment")),
        ],
    },
    {
        "id": "md",
        "exts": ["md", "markdown", "mdown", "mkd"],
        "files": [],
        "first": ["# ", "## ", "```"],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("<", ">", ("string",)),
        ],
    },
    {
        "id": "cs",
        "exts": ["cs"],
        "files": [],
        "first": ["using system", "namespace "],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("'", "'", ("string", "comment")),
            ("\"", "\"", ("string", "comment")),
        ],
    },
    {
        "id": "ps",
        "exts": ["ps1", "psm1", "psd1"],
        "files": [],
        "first": ["#requires", "param(", "$erroractionpreference"],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("@'", "\n'@", ("string", "comment")),
            ("@\"", "\n\"@", ("string", "comment")),
            ("\"", "\"", ("string",)),
            ("'", "'", ("string", "comment")),
            ("<#", "#>"),
        ],
    },
    {
        "id": "html",
        "exts": ["html", "htm", "xhtml", "shtml"],
        "files": [],
        "first": ["<!doctype html", "<html", "<head", "<body"],
        "brackets": [("<!--", "-->"), ("{", "}"), ("(", ")")],
        "auto": [
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("'", "'"),
            ("\"", "\""),
            ("<!--", "-->", ("comment", "string")),
        ],
    },
    {
        "id": "xml",
        "exts": ["xml", "xsl", "xsd", "svg", "csproj", "props", "targets",
                 "resx", "xaml"],
        "files": ["pom.xml", "web.config"],
        "first": ["<?xml"],
        "brackets": [("<!--", "-->"), ("<", ">"), ("{", "}"), ("(", ")")],
        "auto": [
            ("{", "}"),
            ("[", "]"),
            ("(", ")"),
            ("\"", "\"", ("string",)),
            ("'", "'", ("string",)),
            ("<!--", "-->", ("comment", "string")),
        ],
    },
    {
        "id": "ini",
        "exts": ["ini", "conf", "properties", "cfg", "editorconfig"],
        "files": [".editorconfig"],
        "first": [],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [],
    },
    {
        "id": "bat",
        "exts": ["bat", "cmd"],
        "files": [],
        "first": ["@echo", "rem ", "::"],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [],
    },
    {
        "id": "csv",
        "exts": ["csv"],
        "files": [],
        "first": [],
        "brackets": [],
        "auto": [],
    },
    {
        "id": "php",
        "exts": ["php", "php3", "php4", "php5", "phtml", "phps"],
        "files": [],
        "first": ["<?php", "<?="],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("{", "}", ("string",)),
            ("[", "]", ("string",)),
            ("(", ")", ("string",)),
            ("'", "'", ("string", "comment")),
            ("\"", "\"", ("string", "comment")),
            ("/**", " */", ("string",)),
        ],
    },
    {
        "id": "yaml",
        "exts": ["yaml", "yml",
                 "asset", "meta", "prefab", "unity", "mat", "anim",
                 "controller", "overridecontroller", "physicmaterial",
                 "physicsmaterial2d", "guiskin", "fontsettings",
                 "spriteatlas"],
        "files": [],
        "first": ["%YAML", "%TAG", "fileFormatVersion:", "--- !u!"],
        "brackets": [("{", "}"), ("[", "]"), ("(", ")")],
        "auto": [
            ("{", "}", ("string",)),
            ("[", "]", ("string",)),
            ("(", ")", ("string",)),
            ("'", "'", ("string", "comment")),
            ("\"", "\"", ("string", "comment")),
            ("`", "`", ("string", "comment")),
        ],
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
    "yaml": "YAML",
}
