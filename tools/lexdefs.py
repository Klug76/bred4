#!/usr/bin/env python3
"""Language definitions for the tier-B highlighter (brd_lex).

The definitions are intentionally simpler than TextMate: comments, strings,
numbers and literal keywords only.  tools/gen_lex_tables.py turns them into
the generated C tables under src/core.
"""

K_COMMENT = 1
K_STRING = 2
K_KEYWORD = 3
K_NUMBER = 4
K_CONST = 5
K_TYPE = 6
K_FUNCTION = 7
K_VARIABLE = 8
K_TAG = 12
K_ATTR = 13
K_MARKUP = 14

LANG_PLAIN = 0
LANG_JSON = 1
LANG_CSS = 2
LANG_MD = 3
LANG_CS = 4
LANG_PS = 5
LANG_HTML = 6
LANG_XML = 7
LANG_INI = 8
LANG_BAT = 9
LANG_CSV = 10
LANG_PHP = 11
LANG_CSV_SEMI = 12
LANG_CSV_TAB = 13
LANG_REG = 14
LANG_CMAKE = 15
LANG_WINSCP = 16
LANG_SH = 17
LANG_SWIFT = 18
LANG_DIFF = 19
LANG_GIT_COMMIT = 20
LANG_GIT_REBASE = 21
LANG_DOCKER = 22
LANG_MAKE = 23
LANG_CONF = 24
LANG_DECK = 25

F_ICASE = 1
F_PREPROC = 2
F_TRIPLE = 4
F_ANGLE = 8
F_CMD = 16

JS_KEYWORDS = {
    "break": K_KEYWORD, "case": K_KEYWORD, "catch": K_KEYWORD,
    "class": K_KEYWORD, "const": K_KEYWORD, "continue": K_KEYWORD,
    "debugger": K_KEYWORD, "default": K_KEYWORD, "delete": K_KEYWORD,
    "do": K_KEYWORD, "else": K_KEYWORD, "export": K_KEYWORD,
    "extends": K_KEYWORD, "finally": K_KEYWORD, "for": K_KEYWORD,
    "function": K_KEYWORD, "if": K_KEYWORD, "import": K_KEYWORD,
    "in": K_KEYWORD, "instanceof": K_KEYWORD, "let": K_KEYWORD,
    "new": K_KEYWORD, "return": K_KEYWORD, "super": K_KEYWORD,
    "switch": K_KEYWORD, "this": K_KEYWORD, "throw": K_KEYWORD,
    "try": K_KEYWORD, "typeof": K_KEYWORD, "var": K_KEYWORD,
    "void": K_KEYWORD, "while": K_KEYWORD, "with": K_KEYWORD,
    "yield": K_KEYWORD, "async": K_KEYWORD, "await": K_KEYWORD,
    "of": K_KEYWORD, "static": K_KEYWORD, "get": K_KEYWORD,
    "set": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "null": K_CONST,
    "undefined": K_CONST, "NaN": K_CONST, "Infinity": K_CONST,
}

TS_EXTRA = {
    "interface": K_KEYWORD, "type": K_KEYWORD, "enum": K_KEYWORD,
    "namespace": K_KEYWORD, "module": K_KEYWORD, "declare": K_KEYWORD,
    "abstract": K_KEYWORD, "implements": K_KEYWORD, "private": K_KEYWORD,
    "protected": K_KEYWORD, "public": K_KEYWORD, "readonly": K_KEYWORD,
    "satisfies": K_KEYWORD, "as": K_KEYWORD, "keyof": K_KEYWORD,
    "infer": K_KEYWORD, "is": K_KEYWORD, "asserts": K_KEYWORD,
    "override": K_KEYWORD, "unique": K_KEYWORD, "accessor": K_KEYWORD,
    "using": K_KEYWORD, "out": K_KEYWORD,
    "void": K_TYPE, "any": K_TYPE, "unknown": K_TYPE, "never": K_TYPE,
    "string": K_TYPE, "number": K_TYPE, "boolean": K_TYPE,
    "bigint": K_TYPE, "symbol": K_TYPE, "object": K_TYPE,
}

CSS_AT_RULES = {
    "@charset": K_KEYWORD, "@import": K_KEYWORD, "@namespace": K_KEYWORD,
    "@media": K_KEYWORD, "@supports": K_KEYWORD, "@keyframes": K_KEYWORD,
    "@font-face": K_KEYWORD, "@page": K_KEYWORD, "@layer": K_KEYWORD,
    "@container": K_KEYWORD, "@property": K_KEYWORD,
    "@counter-style": K_KEYWORD, "@document": K_KEYWORD,
    "@viewport": K_KEYWORD, "@scope": K_KEYWORD,
    "@starting-style": K_KEYWORD, "@custom-media": K_KEYWORD,
    "@custom-selector": K_KEYWORD,
}

CS_KEYWORDS = {
    "abstract": K_KEYWORD, "as": K_KEYWORD, "base": K_KEYWORD,
    "break": K_KEYWORD, "case": K_KEYWORD, "catch": K_KEYWORD,
    "checked": K_KEYWORD, "class": K_KEYWORD, "const": K_KEYWORD,
    "continue": K_KEYWORD, "default": K_KEYWORD, "delegate": K_KEYWORD,
    "do": K_KEYWORD, "else": K_KEYWORD, "enum": K_KEYWORD,
    "event": K_KEYWORD, "explicit": K_KEYWORD, "extern": K_KEYWORD,
    "finally": K_KEYWORD, "fixed": K_KEYWORD, "for": K_KEYWORD,
    "foreach": K_KEYWORD, "goto": K_KEYWORD, "if": K_KEYWORD,
    "implicit": K_KEYWORD, "in": K_KEYWORD, "interface": K_KEYWORD,
    "internal": K_KEYWORD, "is": K_KEYWORD, "lock": K_KEYWORD,
    "namespace": K_KEYWORD, "new": K_KEYWORD, "operator": K_KEYWORD,
    "out": K_KEYWORD, "override": K_KEYWORD, "params": K_KEYWORD,
    "private": K_KEYWORD, "protected": K_KEYWORD, "public": K_KEYWORD,
    "readonly": K_KEYWORD, "ref": K_KEYWORD, "return": K_KEYWORD,
    "sealed": K_KEYWORD, "sizeof": K_KEYWORD, "stackalloc": K_KEYWORD,
    "static": K_KEYWORD, "struct": K_KEYWORD, "switch": K_KEYWORD,
    "this": K_KEYWORD, "throw": K_KEYWORD, "try": K_KEYWORD,
    "typeof": K_KEYWORD, "unchecked": K_KEYWORD, "unsafe": K_KEYWORD,
    "using": K_KEYWORD, "virtual": K_KEYWORD, "volatile": K_KEYWORD,
    "while": K_KEYWORD, "async": K_KEYWORD, "await": K_KEYWORD,
    "yield": K_KEYWORD, "get": K_KEYWORD, "set": K_KEYWORD,
    "add": K_KEYWORD, "remove": K_KEYWORD, "value": K_KEYWORD,
    "where": K_KEYWORD, "partial": K_KEYWORD, "record": K_KEYWORD,
    "init": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "null": K_CONST,
    "bool": K_TYPE, "byte": K_TYPE, "char": K_TYPE, "decimal": K_TYPE,
    "double": K_TYPE, "float": K_TYPE, "int": K_TYPE, "long": K_TYPE,
    "object": K_TYPE, "sbyte": K_TYPE, "short": K_TYPE, "string": K_TYPE,
    "uint": K_TYPE, "ulong": K_TYPE, "ushort": K_TYPE, "void": K_TYPE,
    "dynamic": K_TYPE, "var": K_TYPE,
}

PS_KEYWORDS = {
    "begin": K_KEYWORD, "break": K_KEYWORD, "catch": K_KEYWORD,
    "class": K_KEYWORD, "continue": K_KEYWORD, "define": K_KEYWORD,
    "do": K_KEYWORD, "dynamicparam": K_KEYWORD, "else": K_KEYWORD,
    "elseif": K_KEYWORD, "end": K_KEYWORD, "enum": K_KEYWORD,
    "exit": K_KEYWORD, "filter": K_KEYWORD, "finally": K_KEYWORD,
    "for": K_KEYWORD, "foreach": K_KEYWORD, "from": K_KEYWORD,
    "function": K_KEYWORD, "hidden": K_KEYWORD, "if": K_KEYWORD,
    "in": K_KEYWORD, "param": K_KEYWORD, "process": K_KEYWORD,
    "return": K_KEYWORD, "static": K_KEYWORD, "switch": K_KEYWORD,
    "throw": K_KEYWORD, "trap": K_KEYWORD, "try": K_KEYWORD,
    "until": K_KEYWORD, "using": K_KEYWORD, "var": K_KEYWORD,
    "while": K_KEYWORD, "workflow": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "null": K_CONST,
    "int": K_TYPE, "string": K_TYPE, "bool": K_TYPE, "array": K_TYPE,
    "hashtable": K_TYPE, "void": K_TYPE,
}

PHP_KEYWORDS = {
    "abstract": K_KEYWORD, "and": K_KEYWORD, "array": K_TYPE,
    "as": K_KEYWORD, "break": K_KEYWORD, "callable": K_TYPE,
    "case": K_KEYWORD, "catch": K_KEYWORD, "class": K_KEYWORD,
    "clone": K_KEYWORD, "const": K_KEYWORD, "continue": K_KEYWORD,
    "declare": K_KEYWORD, "default": K_KEYWORD, "die": K_KEYWORD,
    "do": K_KEYWORD, "echo": K_KEYWORD, "else": K_KEYWORD,
    "elseif": K_KEYWORD, "empty": K_KEYWORD, "enddeclare": K_KEYWORD,
    "endfor": K_KEYWORD, "endforeach": K_KEYWORD, "endif": K_KEYWORD,
    "endswitch": K_KEYWORD, "endwhile": K_KEYWORD, "eval": K_KEYWORD,
    "exit": K_KEYWORD, "extends": K_KEYWORD, "final": K_KEYWORD,
    "finally": K_KEYWORD, "fn": K_KEYWORD, "for": K_KEYWORD,
    "foreach": K_KEYWORD, "function": K_KEYWORD, "global": K_KEYWORD,
    "goto": K_KEYWORD, "if": K_KEYWORD, "implements": K_KEYWORD,
    "include": K_KEYWORD, "include_once": K_KEYWORD,
    "instanceof": K_KEYWORD, "insteadof": K_KEYWORD,
    "interface": K_KEYWORD, "isset": K_KEYWORD, "list": K_KEYWORD,
    "match": K_KEYWORD, "namespace": K_KEYWORD, "new": K_KEYWORD,
    "or": K_KEYWORD, "print": K_KEYWORD, "private": K_KEYWORD,
    "protected": K_KEYWORD, "public": K_KEYWORD, "readonly": K_KEYWORD,
    "require": K_KEYWORD, "require_once": K_KEYWORD,
    "return": K_KEYWORD, "static": K_KEYWORD, "switch": K_KEYWORD,
    "throw": K_KEYWORD, "trait": K_KEYWORD, "try": K_KEYWORD,
    "unset": K_KEYWORD, "use": K_KEYWORD, "var": K_KEYWORD,
    "while": K_KEYWORD, "xor": K_KEYWORD, "yield": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "null": K_CONST,
    "int": K_TYPE, "float": K_TYPE, "string": K_TYPE, "bool": K_TYPE,
    "object": K_TYPE, "iterable": K_TYPE, "mixed": K_TYPE,
    "void": K_TYPE, "never": K_TYPE,
}

BAT_KEYWORDS = {
    "if": K_KEYWORD, "else": K_KEYWORD, "for": K_KEYWORD,
    "in": K_KEYWORD, "do": K_KEYWORD, "goto": K_KEYWORD,
    "call": K_KEYWORD, "exit": K_KEYWORD, "set": K_KEYWORD,
    "setlocal": K_KEYWORD, "endlocal": K_KEYWORD, "shift": K_KEYWORD,
    "defined": K_KEYWORD, "exist": K_KEYWORD, "errorlevel": K_KEYWORD,
    "not": K_KEYWORD,
}

YAML_KEYWORDS = {
    "true": K_CONST, "false": K_CONST, "null": K_CONST,
}

SHADERLAB_KEYWORDS = {
    "Shader": K_KEYWORD, "Properties": K_KEYWORD, "SubShader": K_KEYWORD,
    "Pass": K_KEYWORD, "Tags": K_KEYWORD, "LOD": K_KEYWORD,
    "Cull": K_KEYWORD, "ZWrite": K_KEYWORD, "ZTest": K_KEYWORD,
    "Blend": K_KEYWORD, "ColorMask": K_KEYWORD, "Name": K_KEYWORD,
    "Fallback": K_KEYWORD, "CustomEditor": K_KEYWORD, "Category": K_KEYWORD,
    "GrabPass": K_KEYWORD, "UsePass": K_KEYWORD, "Stencil": K_KEYWORD,
    "CGPROGRAM": K_KEYWORD, "ENDCG": K_KEYWORD,
    "HLSLPROGRAM": K_KEYWORD, "ENDHLSL": K_KEYWORD,
}

PYTHON_KEYWORDS = {
    "and": K_KEYWORD, "as": K_KEYWORD, "assert": K_KEYWORD,
    "async": K_KEYWORD, "await": K_KEYWORD, "break": K_KEYWORD,
    "class": K_KEYWORD, "continue": K_KEYWORD, "def": K_KEYWORD,
    "del": K_KEYWORD, "elif": K_KEYWORD, "else": K_KEYWORD,
    "except": K_KEYWORD, "finally": K_KEYWORD, "for": K_KEYWORD,
    "from": K_KEYWORD, "global": K_KEYWORD, "if": K_KEYWORD,
    "import": K_KEYWORD, "in": K_KEYWORD, "is": K_KEYWORD,
    "lambda": K_KEYWORD, "nonlocal": K_KEYWORD, "not": K_KEYWORD,
    "or": K_KEYWORD, "pass": K_KEYWORD, "raise": K_KEYWORD,
    "return": K_KEYWORD, "try": K_KEYWORD, "while": K_KEYWORD,
    "with": K_KEYWORD, "yield": K_KEYWORD,
    "True": K_CONST, "False": K_CONST, "None": K_CONST,
    "NotImplemented": K_CONST, "Ellipsis": K_CONST, "__debug__": K_CONST,
    "self": K_VARIABLE, "cls": K_VARIABLE,
    "bool": K_TYPE, "bytearray": K_TYPE, "bytes": K_TYPE,
    "complex": K_TYPE, "dict": K_TYPE, "float": K_TYPE,
    "frozenset": K_TYPE, "int": K_TYPE, "list": K_TYPE,
    "memoryview": K_TYPE, "object": K_TYPE, "range": K_TYPE,
    "set": K_TYPE, "slice": K_TYPE, "str": K_TYPE,
    "tuple": K_TYPE, "type": K_TYPE,
    "BaseException": K_TYPE, "Exception": K_TYPE,
    "ArithmeticError": K_TYPE, "AssertionError": K_TYPE,
    "AttributeError": K_TYPE, "BufferError": K_TYPE,
    "EOFError": K_TYPE, "ImportError": K_TYPE, "IndexError": K_TYPE,
    "KeyError": K_TYPE, "LookupError": K_TYPE, "MemoryError": K_TYPE,
    "NameError": K_TYPE, "NotImplementedError": K_TYPE,
    "OSError": K_TYPE, "RuntimeError": K_TYPE,
    "StopIteration": K_TYPE, "SyntaxError": K_TYPE,
    "SystemError": K_TYPE, "TypeError": K_TYPE, "ValueError": K_TYPE,
    "Warning": K_TYPE,
    "abs": K_FUNCTION, "aiter": K_FUNCTION, "all": K_FUNCTION,
    "anext": K_FUNCTION, "any": K_FUNCTION, "ascii": K_FUNCTION,
    "bin": K_FUNCTION, "breakpoint": K_FUNCTION, "callable": K_FUNCTION,
    "chr": K_FUNCTION, "classmethod": K_FUNCTION, "compile": K_FUNCTION,
    "delattr": K_FUNCTION, "dir": K_FUNCTION, "divmod": K_FUNCTION,
    "enumerate": K_FUNCTION, "eval": K_FUNCTION, "exec": K_FUNCTION,
    "filter": K_FUNCTION, "format": K_FUNCTION, "getattr": K_FUNCTION,
    "globals": K_FUNCTION, "hasattr": K_FUNCTION, "hash": K_FUNCTION,
    "help": K_FUNCTION, "hex": K_FUNCTION, "id": K_FUNCTION,
    "input": K_FUNCTION, "isinstance": K_FUNCTION,
    "issubclass": K_FUNCTION, "iter": K_FUNCTION, "len": K_FUNCTION,
    "locals": K_FUNCTION, "map": K_FUNCTION, "max": K_FUNCTION,
    "min": K_FUNCTION, "next": K_FUNCTION, "oct": K_FUNCTION,
    "open": K_FUNCTION, "ord": K_FUNCTION, "pow": K_FUNCTION,
    "print": K_FUNCTION, "property": K_FUNCTION, "repr": K_FUNCTION,
    "reversed": K_FUNCTION, "round": K_FUNCTION, "setattr": K_FUNCTION,
    "sorted": K_FUNCTION, "staticmethod": K_FUNCTION,
    "sum": K_FUNCTION, "super": K_FUNCTION, "vars": K_FUNCTION,
    "zip": K_FUNCTION, "__import__": K_FUNCTION,
}

CPP_KEYWORDS = {
    "break": K_KEYWORD, "case": K_KEYWORD, "catch": K_KEYWORD,
    "continue": K_KEYWORD, "default": K_KEYWORD, "do": K_KEYWORD,
    "else": K_KEYWORD, "for": K_KEYWORD, "goto": K_KEYWORD,
    "if": K_KEYWORD, "return": K_KEYWORD, "switch": K_KEYWORD,
    "throw": K_KEYWORD, "try": K_KEYWORD, "while": K_KEYWORD,
    "alignas": K_KEYWORD, "alignof": K_KEYWORD, "asm": K_KEYWORD,
    "auto": K_KEYWORD, "class": K_KEYWORD, "concept": K_KEYWORD,
    "const": K_KEYWORD, "consteval": K_KEYWORD, "constexpr": K_KEYWORD,
    "constinit": K_KEYWORD, "const_cast": K_KEYWORD,
    "decltype": K_KEYWORD, "delete": K_KEYWORD,
    "dynamic_cast": K_KEYWORD, "enum": K_KEYWORD, "explicit": K_KEYWORD,
    "export": K_KEYWORD, "extern": K_KEYWORD, "final": K_KEYWORD,
    "friend": K_KEYWORD, "inline": K_KEYWORD, "mutable": K_KEYWORD,
    "namespace": K_KEYWORD, "new": K_KEYWORD, "noexcept": K_KEYWORD,
    "operator": K_KEYWORD, "override": K_KEYWORD,
    "private": K_KEYWORD, "protected": K_KEYWORD, "public": K_KEYWORD,
    "register": K_KEYWORD, "reinterpret_cast": K_KEYWORD,
    "requires": K_KEYWORD, "sizeof": K_KEYWORD, "static": K_KEYWORD,
    "static_assert": K_KEYWORD, "static_cast": K_KEYWORD,
    "struct": K_KEYWORD, "template": K_KEYWORD, "this": K_KEYWORD,
    "thread_local": K_KEYWORD, "typedef": K_KEYWORD, "typeid": K_KEYWORD,
    "typename": K_KEYWORD, "union": K_KEYWORD, "using": K_KEYWORD,
    "virtual": K_KEYWORD, "volatile": K_KEYWORD,
    "co_await": K_KEYWORD, "co_return": K_KEYWORD, "co_yield": K_KEYWORD,
    "import": K_KEYWORD, "module": K_KEYWORD,
    "and": K_KEYWORD, "and_eq": K_KEYWORD, "bitand": K_KEYWORD,
    "bitor": K_KEYWORD, "compl": K_KEYWORD, "not": K_KEYWORD,
    "not_eq": K_KEYWORD, "or": K_KEYWORD, "or_eq": K_KEYWORD,
    "xor": K_KEYWORD, "xor_eq": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "nullptr": K_CONST,
    "NULL": K_CONST,
    "bool": K_TYPE, "char": K_TYPE, "char8_t": K_TYPE,
    "char16_t": K_TYPE, "char32_t": K_TYPE, "double": K_TYPE,
    "float": K_TYPE, "int": K_TYPE, "long": K_TYPE, "short": K_TYPE,
    "signed": K_TYPE, "unsigned": K_TYPE, "void": K_TYPE,
    "wchar_t": K_TYPE, "size_t": K_TYPE, "ssize_t": K_TYPE,
    "ptrdiff_t": K_TYPE, "intptr_t": K_TYPE, "uintptr_t": K_TYPE,
}

HAXE_KEYWORDS = {
    "abstract": K_KEYWORD, "break": K_KEYWORD, "case": K_KEYWORD,
    "cast": K_KEYWORD, "catch": K_KEYWORD, "class": K_KEYWORD,
    "continue": K_KEYWORD, "default": K_KEYWORD, "do": K_KEYWORD,
    "dynamic": K_KEYWORD, "else": K_KEYWORD, "enum": K_KEYWORD,
    "extends": K_KEYWORD, "extern": K_KEYWORD, "final": K_KEYWORD,
    "for": K_KEYWORD, "function": K_KEYWORD, "if": K_KEYWORD,
    "implements": K_KEYWORD, "import": K_KEYWORD, "inline": K_KEYWORD,
    "interface": K_KEYWORD, "macro": K_KEYWORD, "new": K_KEYWORD,
    "operator": K_KEYWORD, "overload": K_KEYWORD, "override": K_KEYWORD,
    "package": K_KEYWORD, "private": K_KEYWORD, "public": K_KEYWORD,
    "return": K_KEYWORD, "static": K_KEYWORD, "super": K_KEYWORD,
    "switch": K_KEYWORD, "this": K_KEYWORD, "throw": K_KEYWORD,
    "trace": K_KEYWORD, "try": K_KEYWORD, "typedef": K_KEYWORD,
    "untyped": K_KEYWORD, "using": K_KEYWORD, "var": K_KEYWORD,
    "while": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "null": K_CONST,
    "Int": K_TYPE, "Float": K_TYPE, "Bool": K_TYPE, "String": K_TYPE,
    "Void": K_TYPE, "Dynamic": K_TYPE, "Array": K_TYPE, "Map": K_TYPE,
    "Null": K_TYPE, "Any": K_TYPE,
}

AS3_KEYWORDS = {
    "package": K_KEYWORD, "import": K_KEYWORD, "class": K_KEYWORD,
    "interface": K_KEYWORD, "extends": K_KEYWORD, "implements": K_KEYWORD,
    "public": K_KEYWORD, "private": K_KEYWORD, "protected": K_KEYWORD,
    "internal": K_KEYWORD, "static": K_KEYWORD, "final": K_KEYWORD,
    "override": K_KEYWORD, "native": K_KEYWORD, "dynamic": K_KEYWORD,
    "function": K_KEYWORD, "var": K_KEYWORD, "const": K_KEYWORD,
    "new": K_KEYWORD, "delete": K_KEYWORD, "typeof": K_KEYWORD,
    "instanceof": K_KEYWORD, "is": K_KEYWORD, "as": K_KEYWORD,
    "in": K_KEYWORD, "if": K_KEYWORD, "else": K_KEYWORD, "for": K_KEYWORD,
    "each": K_KEYWORD, "while": K_KEYWORD, "do": K_KEYWORD,
    "switch": K_KEYWORD, "case": K_KEYWORD, "default": K_KEYWORD,
    "break": K_KEYWORD, "continue": K_KEYWORD, "return": K_KEYWORD,
    "throw": K_KEYWORD, "try": K_KEYWORD, "catch": K_KEYWORD,
    "finally": K_KEYWORD, "this": K_KEYWORD, "super": K_KEYWORD,
    "null": K_CONST, "true": K_CONST, "false": K_CONST,
    "void": K_TYPE, "int": K_TYPE, "uint": K_TYPE, "Number": K_TYPE,
    "Boolean": K_TYPE, "String": K_TYPE, "Object": K_TYPE,
    "Array": K_TYPE, "Vector": K_TYPE,
}

HLSL_KEYWORDS = {
    "cbuffer": K_KEYWORD, "tbuffer": K_KEYWORD, "struct": K_KEYWORD,
    "return": K_KEYWORD, "if": K_KEYWORD, "else": K_KEYWORD,
    "for": K_KEYWORD, "while": K_KEYWORD, "do": K_KEYWORD,
    "switch": K_KEYWORD, "case": K_KEYWORD, "break": K_KEYWORD,
    "continue": K_KEYWORD, "discard": K_KEYWORD,
    "true": K_CONST, "false": K_CONST,
    "void": K_TYPE, "float": K_TYPE, "float2": K_TYPE, "float3": K_TYPE,
    "float4": K_TYPE, "float4x4": K_TYPE, "half": K_TYPE, "double": K_TYPE,
    "int": K_TYPE, "uint": K_TYPE, "bool": K_TYPE, "matrix": K_TYPE,
    "vector": K_TYPE, "Texture2D": K_TYPE, "Texture3D": K_TYPE,
    "TextureCube": K_TYPE, "SamplerState": K_TYPE,
    "SamplerComparisonState": K_TYPE,
    "in": K_KEYWORD, "out": K_KEYWORD, "inout": K_KEYWORD,
    "uniform": K_KEYWORD, "static": K_KEYWORD, "const": K_KEYWORD,
}

CMAKE_KEYWORDS = {
    "if": K_KEYWORD, "else": K_KEYWORD, "elseif": K_KEYWORD,
    "endif": K_KEYWORD, "foreach": K_KEYWORD, "endforeach": K_KEYWORD,
    "while": K_KEYWORD, "endwhile": K_KEYWORD, "function": K_KEYWORD,
    "endfunction": K_KEYWORD, "macro": K_KEYWORD, "endmacro": K_KEYWORD,
    "break": K_KEYWORD, "continue": K_KEYWORD, "return": K_KEYWORD,
    "include": K_KEYWORD, "block": K_KEYWORD, "endblock": K_KEYWORD,
    "set": K_KEYWORD, "unset": K_KEYWORD, "list": K_KEYWORD,
    "string": K_KEYWORD, "math": K_KEYWORD, "message": K_KEYWORD,
    "project": K_KEYWORD, "cmake_minimum_required": K_KEYWORD,
    "cmake_policy": K_KEYWORD, "cmake_parse_arguments": K_KEYWORD,
    "add_executable": K_KEYWORD, "add_library": K_KEYWORD,
    "add_subdirectory": K_KEYWORD, "target_link_libraries": K_KEYWORD,
    "target_include_directories": K_KEYWORD,
    "target_compile_definitions": K_KEYWORD,
    "target_compile_options": K_KEYWORD, "target_sources": K_KEYWORD,
    "find_package": K_KEYWORD, "install": K_KEYWORD, "option": K_KEYWORD,
    "configure_file": K_KEYWORD, "file": K_KEYWORD,
    "execute_process": K_KEYWORD, "add_custom_command": K_KEYWORD,
    "add_custom_target": K_KEYWORD, "enable_testing": K_KEYWORD,
    "add_test": K_KEYWORD, "set_target_properties": K_KEYWORD,
    "get_target_property": K_KEYWORD, "mark_as_advanced": K_KEYWORD,
    "include_directories": K_KEYWORD, "link_directories": K_KEYWORD,
    "link_libraries": K_KEYWORD, "source_group": K_KEYWORD,
    "set_property": K_KEYWORD, "get_property": K_KEYWORD,
    "on": K_CONST, "off": K_CONST, "true": K_CONST, "false": K_CONST,
    "yes": K_CONST, "no": K_CONST, "ignore": K_CONST,
    "notfound": K_CONST, "required": K_CONST, "quiet": K_CONST,
    "private": K_KEYWORD, "public": K_KEYWORD, "interface": K_KEYWORD,
    "static": K_KEYWORD, "shared": K_KEYWORD, "module": K_KEYWORD,
}

WINSCP_KEYWORDS = {
    "option": K_KEYWORD, "open": K_KEYWORD, "close": K_KEYWORD,
    "exit": K_KEYWORD, "bye": K_KEYWORD, "cd": K_KEYWORD,
    "lcd": K_KEYWORD, "pwd": K_KEYWORD, "ls": K_KEYWORD,
    "get": K_KEYWORD, "put": K_KEYWORD, "mv": K_KEYWORD,
    "cp": K_KEYWORD, "rm": K_KEYWORD, "mkdir": K_KEYWORD,
    "rmdir": K_KEYWORD, "chmod": K_KEYWORD, "call": K_KEYWORD,
    "synchronize": K_KEYWORD, "keepuptodate": K_KEYWORD,
    "script": K_KEYWORD, "include": K_KEYWORD, "echo": K_KEYWORD,
    "pause": K_KEYWORD, "session": K_KEYWORD, "hostkey": K_KEYWORD,
    "batch": K_KEYWORD, "confirm": K_KEYWORD, "transfer": K_KEYWORD,
    "abort": K_KEYWORD, "timeout": K_KEYWORD,
    "reconnecttime": K_KEYWORD, "rawsettings": K_KEYWORD,
    "off": K_CONST, "on": K_CONST, "automatic": K_CONST,
    "binary": K_CONST, "ascii": K_CONST, "text": K_CONST,
    "remote": K_CONST, "local": K_CONST, "resume": K_CONST,
    "mirror": K_CONST, "delete": K_CONST, "nopreservetime": K_CONST,
    "nopermissions": K_CONST, "permissions": K_CONST,
    "sftp": K_TYPE, "scp": K_TYPE, "ftp": K_TYPE, "ftps": K_TYPE,
}

SH_KEYWORDS = {
    "if": K_KEYWORD, "then": K_KEYWORD, "elif": K_KEYWORD,
    "else": K_KEYWORD, "fi": K_KEYWORD, "case": K_KEYWORD,
    "esac": K_KEYWORD, "for": K_KEYWORD, "while": K_KEYWORD,
    "until": K_KEYWORD, "do": K_KEYWORD, "done": K_KEYWORD,
    "function": K_KEYWORD, "in": K_KEYWORD, "select": K_KEYWORD,
    "local": K_KEYWORD, "export": K_KEYWORD, "readonly": K_KEYWORD,
    "declare": K_KEYWORD, "typeset": K_KEYWORD, "unset": K_KEYWORD,
    "return": K_KEYWORD, "break": K_KEYWORD, "continue": K_KEYWORD,
    "time": K_KEYWORD,
}

SWIFT_KEYWORDS = {
    "associatedtype": K_KEYWORD, "class": K_KEYWORD, "deinit": K_KEYWORD,
    "enum": K_KEYWORD, "extension": K_KEYWORD, "fileprivate": K_KEYWORD,
    "func": K_KEYWORD, "import": K_KEYWORD, "init": K_KEYWORD,
    "inout": K_KEYWORD, "internal": K_KEYWORD, "let": K_KEYWORD,
    "open": K_KEYWORD, "operator": K_KEYWORD, "private": K_KEYWORD,
    "precedencegroup": K_KEYWORD, "protocol": K_KEYWORD,
    "public": K_KEYWORD, "rethrows": K_KEYWORD, "static": K_KEYWORD,
    "struct": K_KEYWORD, "subscript": K_KEYWORD, "typealias": K_KEYWORD,
    "var": K_KEYWORD, "break": K_KEYWORD, "case": K_KEYWORD,
    "catch": K_KEYWORD, "continue": K_KEYWORD, "default": K_KEYWORD,
    "defer": K_KEYWORD, "do": K_KEYWORD, "else": K_KEYWORD,
    "fallthrough": K_KEYWORD, "for": K_KEYWORD, "guard": K_KEYWORD,
    "if": K_KEYWORD, "in": K_KEYWORD, "repeat": K_KEYWORD,
    "return": K_KEYWORD, "switch": K_KEYWORD, "throw": K_KEYWORD,
    "throws": K_KEYWORD, "try": K_KEYWORD, "where": K_KEYWORD,
    "while": K_KEYWORD, "as": K_KEYWORD, "is": K_KEYWORD,
    "async": K_KEYWORD, "await": K_KEYWORD, "actor": K_KEYWORD,
    "any": K_KEYWORD, "some": K_KEYWORD, "self": K_KEYWORD,
    "Self": K_KEYWORD, "super": K_KEYWORD, "convenience": K_KEYWORD,
    "dynamic": K_KEYWORD, "final": K_KEYWORD, "indirect": K_KEYWORD,
    "lazy": K_KEYWORD, "mutating": K_KEYWORD, "nonmutating": K_KEYWORD,
    "optional": K_KEYWORD, "override": K_KEYWORD, "required": K_KEYWORD,
    "weak": K_KEYWORD, "unowned": K_KEYWORD, "nonisolated": K_KEYWORD,
    "isolated": K_KEYWORD, "borrowing": K_KEYWORD, "consuming": K_KEYWORD,
    "distributed": K_KEYWORD,
    "true": K_CONST, "false": K_CONST, "nil": K_CONST,
    "Int": K_TYPE, "Int8": K_TYPE, "Int16": K_TYPE, "Int32": K_TYPE,
    "Int64": K_TYPE, "UInt": K_TYPE, "UInt8": K_TYPE, "UInt16": K_TYPE,
    "UInt32": K_TYPE, "UInt64": K_TYPE, "Double": K_TYPE,
    "Float": K_TYPE, "Float80": K_TYPE, "Bool": K_TYPE,
    "String": K_TYPE, "Character": K_TYPE, "Array": K_TYPE,
    "Dictionary": K_TYPE, "Set": K_TYPE, "Optional": K_TYPE,
    "Any": K_TYPE, "AnyObject": K_TYPE, "Void": K_TYPE, "Never": K_TYPE,
    "Error": K_TYPE, "Result": K_TYPE, "Codable": K_TYPE,
    "Hashable": K_TYPE, "Equatable": K_TYPE, "Comparable": K_TYPE,
    "Identifiable": K_TYPE, "Sendable": K_TYPE,
}

GIT_REBASE_KEYWORDS = {
    "pick": K_KEYWORD, "squash": K_KEYWORD, "fixup": K_KEYWORD,
    "reword": K_KEYWORD, "edit": K_KEYWORD, "drop": K_KEYWORD,
    "exec": K_KEYWORD, "break": K_KEYWORD, "label": K_KEYWORD,
    "reset": K_KEYWORD, "merge": K_KEYWORD,
}

DOCKER_KEYWORDS = {
    "from": K_KEYWORD, "run": K_KEYWORD, "cmd": K_KEYWORD,
    "label": K_KEYWORD, "expose": K_KEYWORD, "env": K_KEYWORD,
    "add": K_KEYWORD, "copy": K_KEYWORD, "entrypoint": K_KEYWORD,
    "volume": K_KEYWORD, "user": K_KEYWORD, "workdir": K_KEYWORD,
    "arg": K_KEYWORD, "onbuild": K_KEYWORD, "stopsignal": K_KEYWORD,
    "healthcheck": K_KEYWORD, "shell": K_KEYWORD, "as": K_KEYWORD,
}

MAKE_KEYWORDS = {
    "ifeq": K_KEYWORD, "ifneq": K_KEYWORD, "ifdef": K_KEYWORD,
    "ifndef": K_KEYWORD, "else": K_KEYWORD, "endif": K_KEYWORD,
    "include": K_KEYWORD, "define": K_KEYWORD, "endef": K_KEYWORD,
    "export": K_KEYWORD, "unexport": K_KEYWORD, "override": K_KEYWORD,
}

NGINX_KEYWORDS = {
    "on": K_CONST, "off": K_CONST, "yes": K_CONST, "no": K_CONST,
    "none": K_CONST, "all": K_CONST, "auto": K_CONST, "any": K_CONST,
    "default": K_CONST,
}

APACHE_KEYWORDS = {
    "on": K_CONST, "off": K_CONST, "all": K_CONST, "none": K_CONST,
    "any": K_CONST, "granted": K_CONST, "denied": K_CONST,
    "default": K_CONST, "optional": K_CONST, "disabled": K_CONST,
    "enabled": K_CONST, "strict": K_CONST, "unsafe": K_CONST,
}

SAMBA_KEYWORDS = {
    "yes": K_CONST, "no": K_CONST, "auto": K_CONST, "true": K_CONST,
    "false": K_CONST,
}

SYSTEMD_KEYWORDS = {
    "yes": K_CONST, "no": K_CONST, "on": K_CONST, "off": K_CONST,
    "true": K_CONST, "false": K_CONST, "auto": K_CONST,
}

SSH_KEYWORDS = {
    "yes": K_CONST, "no": K_CONST, "ask": K_CONST, "auto": K_CONST,
    "any": K_CONST, "none": K_CONST, "all": K_CONST, "force": K_CONST,
}

SV_TYPES = {
    "bit", "byte", "chandle", "event", "int", "integer", "interconnect",
    "logic", "longint", "real", "realtime", "reg", "shortint", "shortreal",
    "string", "struct", "time", "union", "var", "void", "enum", "typedef",
    "wire", "tri", "tri0", "tri1", "triand", "trior", "trireg", "wand",
    "wor", "supply0", "supply1", "uwire", "signed", "unsigned", "packed",
    "automatic", "static", "const", "virtual", "pure", "extern", "local",
    "protected", "rand", "randc", "genvar",
}

SV_KEYWORDS = {k: K_KEYWORD for k in """
accept_on alias always always_comb always_ff always_latch and assert
assign assume before begin bind bins binsof break buf bufif0 bufif1 case
casex casez cell checker class clocking cmos config constraint context
continue cover covergroup coverpoint cross deassign default defparam
design disable dist do edge else end endcase endchecker endclass
endclocking endconfig endfunction endgenerate endgroup endinterface
endmodule endpackage endprimitive endprogram endproperty endspecify
endsequence endtable endtask eventually expect export extends final
first_match for force foreach forever fork function generate global highz0
highz1 if iff ifnone ignore_bins illegal_bins implements implies import
incdir include initial inout input inside instance interface intersect
join join_any join_none large let liblist library localparam
macromodule matches medium modport module nand negedge nettype new
nexttime nmos nor noshowcancelled not notif0 notif1 or output package
parameter pmos posedge primitive priority program property pulldown
pullup pull0 pull1 pulsestyle_ondetect pulsestyle_onevent randcase
randsequence rcmos ref reject_on release repeat restrict return rnmos
rpmos rtran rtranif0 rtranif1 s_always s_eventually s_nexttime s_until
s_until_with scalared sequence showcancelled small solve specify
specparam strong strong0 strong1 super sync_accept_on sync_reject_on
table tagged task this throughout timeprecision timeunit tran tranif0
tranif1 type unique unique0 until until_with untyped use vectored wait
wait_order weak weak0 weak1 while wildcard with within xnor xor
""".split()}
SV_KEYWORDS.update({k: K_TYPE for k in sorted(SV_TYPES)})
SV_KEYWORDS.update({"null": K_CONST, "this": K_CONST, "super": K_CONST,
                    "true": K_CONST, "false": K_CONST})

TCL_KEYWORDS = {k: K_KEYWORD for k in """
if then else elseif for foreach while switch case default break continue
return proc namespace try catch finally throw error uplevel upvar global
variable set unset incr expr eval source package interp trace after vwait
update bind
""".split()}
TCL_KEYWORDS.update({k: K_FUNCTION for k in """
lappend lindex linsert list llength lrange lreplace lsearch lsort lset
dict array string regexp regsub format scan open close read gets puts
file glob exec clock info split join concat append subst binary encoding
fconfigure socket exit
""".split()})

SURFER_KEYWORDS = {
    "Signed": K_CONST, "Unsigned": K_CONST, "Decimal": K_CONST,
    "Analog": K_CONST, "Step": K_CONST, "Interpolated": K_CONST,
    "Hexadecimal": K_CONST, "Binary": K_CONST, "Octal": K_CONST,
    "ASCII": K_CONST, "Edge": K_CONST, "Scroll": K_CONST,
    "on": K_CONST, "off": K_CONST, "true": K_CONST, "false": K_CONST,
}

LANGS = [
    {
        "name": "JSON", "kind": LANG_JSON, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"', "keywords": {"true": K_CONST, "false": K_CONST,
                                     "null": K_CONST},
    },
    {
        "name": "JS", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"\'`', "keywords": JS_KEYWORDS,
    },
    {
        "name": "TS", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"\'`', "keywords": {**JS_KEYWORDS, **TS_EXTRA},
    },
    {
        "name": "CSS", "kind": LANG_CSS, "flags": F_ICASE,
        "line_comments": [], "block": ("/*", "*/"),
        "quotes": '"\'', "keywords": CSS_AT_RULES,
    },
    {
        "name": "MD", "kind": LANG_MD, "flags": 0,
        "line_comments": [], "block": None, "quotes": "",
        "keywords": {},
    },
    {
        "name": "CS", "kind": LANG_CS, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"\'', "keywords": CS_KEYWORDS,
    },
    {
        "name": "PS", "kind": LANG_PS, "flags": 0,
        "line_comments": ["#"], "block": ("<#", "#>"),
        "quotes": '"\'', "keywords": PS_KEYWORDS,
    },
    {
        "name": "HTML", "kind": LANG_HTML, "flags": 0,
        "line_comments": [], "block": ("<!--", "-->"),
        "quotes": '"\'', "keywords": {},
    },
    {
        "name": "XML", "kind": LANG_XML, "flags": 0,
        "line_comments": [], "block": ("<!--", "-->"),
        "quotes": '"\'', "keywords": {},
    },
    {
        "name": "INI", "kind": LANG_INI, "flags": 0,
        "line_comments": [";", "#"], "block": None,
        "quotes": '"\'', "keywords": {},
    },
    {
        "name": "BAT", "kind": LANG_BAT, "flags": F_ICASE,
        "line_comments": ["::", "rem"], "block": None,
        "quotes": '"', "keywords": BAT_KEYWORDS,
    },
    {
        "name": "CSV", "kind": LANG_CSV, "flags": 0,
        "line_comments": [], "block": None,
        "quotes": '"', "keywords": {},
    },
    {
        "name": "SCSV", "kind": LANG_CSV_SEMI, "flags": 0,
        "line_comments": [], "block": None,
        "quotes": '"', "keywords": {},
    },
    {
        "name": "TSV", "kind": LANG_CSV_TAB, "flags": 0,
        "line_comments": [], "block": None,
        "quotes": '', "keywords": {},
    },
    {
        "name": "PHP", "kind": LANG_PHP, "flags": 0,
        "line_comments": ["//", "#"], "block": ("/*", "*/"),
        "quotes": '"\'', "keywords": PHP_KEYWORDS,
    },
    {
        "name": "YAML", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": '"\'', "keywords": YAML_KEYWORDS,
    },
    {
        "name": "SHADERLAB", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"', "keywords": SHADERLAB_KEYWORDS,
    },
    {
        "name": "HLSL", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"', "keywords": HLSL_KEYWORDS,
    },
    {
        "name": "HAXE", "kind": LANG_PLAIN, "flags": F_PREPROC,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"\'', "keywords": HAXE_KEYWORDS,
    },
    {
        "name": "AS3", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"\'', "keywords": AS3_KEYWORDS,
    },
    {
        "name": "CPP", "kind": LANG_PLAIN, "flags": F_PREPROC,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"\'', "keywords": CPP_KEYWORDS,
    },
    {
        "name": "PYTHON", "kind": LANG_PLAIN, "flags": F_TRIPLE,
        "line_comments": ["#"], "block": None,
        "quotes": '"\'', "keywords": PYTHON_KEYWORDS,
    },
    {
        "name": "REG", "kind": LANG_REG, "flags": 0,
        "line_comments": [";"], "block": None,
        "quotes": '"', "keywords": {},
    },
    {
        "name": "CMAKE", "kind": LANG_CMAKE, "flags": F_ICASE,
        "line_comments": ["#"], "block": None,
        "quotes": '"', "keywords": CMAKE_KEYWORDS,
    },
    {
        "name": "WINSCP", "kind": LANG_WINSCP, "flags": F_ICASE,
        "line_comments": ["#"], "block": None,
        "quotes": '"\'', "keywords": WINSCP_KEYWORDS,
    },
    {
        "name": "SH", "kind": LANG_SH, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": '"\'', "keywords": SH_KEYWORDS,
    },
    {
        "name": "SWIFT", "kind": LANG_SWIFT, "flags": F_TRIPLE,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": '"', "keywords": SWIFT_KEYWORDS,
    },
    {
        "name": "DIFF", "kind": LANG_DIFF, "flags": 0,
        "line_comments": [], "block": None,
        "quotes": '', "keywords": {},
    },
    {
        "name": "GIT_COMMIT", "kind": LANG_GIT_COMMIT, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": '', "keywords": {},
    },
    {
        "name": "GIT_REBASE", "kind": LANG_GIT_REBASE, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": '', "keywords": GIT_REBASE_KEYWORDS,
    },
    {
        "name": "DOCKER", "kind": LANG_DOCKER, "flags": F_ICASE,
        "line_comments": ["#"], "block": None,
        "quotes": '"\'', "keywords": DOCKER_KEYWORDS,
    },
    {
        "name": "MAKE", "kind": LANG_MAKE, "flags": F_ICASE,
        "line_comments": ["#"], "block": None,
        "quotes": "\"'", "keywords": MAKE_KEYWORDS,
    },
    {
        "name": "NGINX", "kind": LANG_CONF, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": "\"'", "keywords": NGINX_KEYWORDS,
    },
    {
        "name": "APACHE", "kind": LANG_CONF, "flags": F_ICASE | F_ANGLE,
        "line_comments": ["#"], "block": None,
        "quotes": "\"", "keywords": APACHE_KEYWORDS,
    },
    {
        "name": "SAMBA", "kind": LANG_INI, "flags": F_ICASE,
        "line_comments": [";", "#"], "block": None,
        "quotes": "\"'", "keywords": SAMBA_KEYWORDS,
    },
    {
        "name": "SYSTEMD", "kind": LANG_INI, "flags": F_ICASE,
        "line_comments": [";", "#"], "block": None,
        "quotes": "\"'", "keywords": SYSTEMD_KEYWORDS,
    },
    {
        "name": "SSH", "kind": LANG_CONF, "flags": F_ICASE,
        "line_comments": ["#"], "block": None,
        "quotes": "\"", "keywords": SSH_KEYWORDS,
    },
    {
        "name": "SYSTEMVERILOG", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["//"], "block": ("/*", "*/"),
        "quotes": "\"", "keywords": SV_KEYWORDS,
    },
    {
        "name": "TCL", "kind": LANG_SH, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": "\"", "keywords": TCL_KEYWORDS,
    },
    {
        "name": "SURFER", "kind": LANG_CONF, "flags": 0,
        "line_comments": ["#"], "block": None,
        "quotes": "\"", "keywords": SURFER_KEYWORDS,
    },
    {
        "name": "LSDYNA", "kind": LANG_DECK, "flags": 0,
        "line_comments": [], "block": None,
        "quotes": "\"", "keywords": {},
    },
    {
        "name": "LSPREPOST", "kind": LANG_DECK, "flags": F_CMD,
        "line_comments": [], "block": None,
        "quotes": "\"", "keywords": {},
    },
    {
        "name": "LATEX", "kind": LANG_PLAIN, "flags": 0,
        "line_comments": ["%"], "block": None,
        "quotes": "", "keywords": {},
    },
]


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def fnv(s):
    h = 2166136261
    for b in s.encode("utf-8"):
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def build_table(keywords, icase):
    size = 8
    while size < 2 * len(keywords):
        size *= 2
    slots = [None] * size
    mask = size - 1
    for word, kind in keywords.items():
        key = word.lower() if icase else word
        h = fnv(key) & mask
        while slots[h] is not None:
            h = (h + 1) & mask
        slots[h] = (key, kind)
    return slots, mask
