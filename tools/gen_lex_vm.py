#!/usr/bin/env python3
"""Compile the vendored TextMate grammars into tier-A blobs.

Input : tools/grammars/<lang>/*.tmLanguage.json
Output: src/core/lex/types/brd_lex_vm_blob_<lang>.c (checked in)

Each language becomes one raw-deflate stream (level 9) over a packed
little-endian image: a fixed header with counts/offsets followed by the
grammar arrays, fields packed without C padding. brd_lex_vm_grammar()
inflates the stream lazily at first attach. "--check" inflates the
checked-in blob and compares the raw image, so it does not depend on the
zlib version.

The pipeline is the r6 probe's (tmparse + GrammarBuild). Wave 1 emits
JSON, INI, BAT and CSV; wave 2 adds HTML, JS, CSS, XML, Markdown and PHP
(nested grammars are inlined into the root language's table); later waves
add the remaining built-in languages, including shell and Swift.

Usage:
  python -I tools/gen_lex_vm.py --all
  python -I tools/gen_lex_vm.py --lang json
  python -I tools/gen_lex_vm.py --all --check
"""

import collections
import json
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import tmparse as tm

ROOT = os.path.dirname(HERE)
GRAMMARS = os.path.join(HERE, "grammars")
OUT_DIR = os.path.join(ROOT, "src", "core", "lex", "types")

sys.setrecursionlimit(100000)

NOPUSH = 0xFFFFFFFF
RULE_WS_RUN = 0x80         # rule may be skipped after a failure inside a run
ASSERT_IDS = {
    "bol": 1, "eol": 2, "wordb": 3, "nwordb": 4,
    "text_start": 5, "text_end": 6, "gstart": 7,
}
MAX_CAPS = 63              # capture slots per program (groups)
SUB_DEPTH = 4              # subroutine expansion depth
MAX_LB = 32                # bounded lookbehind bytes
LB_UNBOUNDED = 0xFFFF      # line-bounded lookbehind sentinel (ins.mask)
MAX_NFA = 400000           # per-rule state cap
MAX_STATE_DEPTH = 128
MAX_INCLUDE_DEPTH = 512

# Selectable root languages. Each language is built in its own GrammarBuild,
# so its tables are self-contained; external includes are inlined and need no
# cross-target index remapping.
LANGS = [
    ("json", "json", "JSON.tmLanguage.json", "source.json"),
    ("ini", "ini", "ini.tmLanguage.json", "source.ini"),
    ("bat", "bat", "batchfile.tmLanguage.json", "source.batchfile"),
    ("html", "html", "html.tmLanguage.json", "text.html.basic"),
    ("js", "javascript", "JavaScript.tmLanguage.json", "source.js"),
    ("css", "css", "css.tmLanguage.json", "source.css"),
    ("xml", "xml", "xml.tmLanguage.json", "text.xml"),
    ("md", "markdown-basics", "markdown.tmLanguage.json",
     "text.html.markdown"),
    ("php", "php", "html.tmLanguage.json", "text.html.php"),
    ("ts", "typescript-basics", "TypeScript.tmLanguage.json", "source.ts"),
    ("cs", "csharp", "csharp.tmLanguage.json", "source.cs"),
    ("ps", "powershell", "powershell.tmLanguage.json", "source.powershell"),
    ("yaml", "yaml", "yaml.tmLanguage.json", "source.yaml"),
    ("shaderlab", "shaderlab", "shaderlab.tmLanguage.json",
     "source.shaderlab"),
    ("hlsl", "hlsl", "hlsl.tmLanguage.json", "source.hlsl"),
    ("haxe", "haxe", "haxe.tmLanguage.json", "source.hx"),
    ("as3", "as3", "AS3.tmLanguage.json", "source.actionscript.3"),
    ("cpp", "cpp", "cpp.tmLanguage.json", "source.cpp"),
    ("python", "python", "MagicPython.tmLanguage.json", "source.python"),
    ("reg", "reg", "reg.tmLanguage.json", "source.reg"),
    ("cmake", "cmake", "CMake.tmLanguage.json", "source.cmake"),
    ("sh", "sh", "shell-unix-bash.tmLanguage.json", "source.shell"),
    ("swift", "swift", "swift.tmLanguage.json", "source.swift"),
    ("diff", "diff", "diff.tmLanguage.json", "source.diff"),
    ("git_commit", "git-base", "git-commit.tmLanguage.json",
     "text.git-commit"),
    ("git_rebase", "git-base", "git-rebase.tmLanguage.json",
     "text.git-rebase"),
    ("docker", "docker", "docker.tmLanguage.json", "source.dockerfile"),
    ("make", "make", "make.tmLanguage.json", "source.makefile"),
    ("systemverilog", "systemverilog", "systemverilog.tmLanguage.json",
     "source.systemverilog"),
    ("tcl", "tcl", "tcl.tmLanguage.json", "source.tcl"),
    ("latex", "latex", "LaTeX.tmLanguage.json", "text.tex.latex"),
]

# Not emitted into C yet (A5): compiled on demand to report skip/backref
# statistics without touching the checked-in wave-1 tables.
PROBE_LANGS = {
    "md": ("markdown-basics", "markdown.tmLanguage.json",
           "text.html.markdown"),
    "php": ("php", "html.tmLanguage.json", "text.html.php"),
    "html": ("html", "html.tmLanguage.json", "text.html.basic"),
    "js": ("javascript", "JavaScript.tmLanguage.json", "source.js"),
    "css": ("css", "css.tmLanguage.json", "source.css"),
    "xml": ("xml", "xml.tmLanguage.json", "text.xml"),
    "ts": ("typescript-basics", "TypeScript.tmLanguage.json", "source.ts"),
    "cs": ("csharp", "csharp.tmLanguage.json", "source.cs"),
    "ps": ("powershell", "powershell.tmLanguage.json", "source.powershell"),
    "yaml": ("yaml", "yaml.tmLanguage.json", "source.yaml"),
    "shaderlab": ("shaderlab", "shaderlab.tmLanguage.json",
                  "source.shaderlab"),
    "hlsl": ("hlsl", "hlsl.tmLanguage.json", "source.hlsl"),
    "haxe": ("haxe", "haxe.tmLanguage.json", "source.hx"),
    "as3": ("as3", "AS3.tmLanguage.json", "source.actionscript.3"),
    "cpp": ("cpp", "cpp.tmLanguage.json", "source.cpp"),
    "python": ("python", "MagicPython.tmLanguage.json", "source.python"),
    "reg": ("reg", "reg.tmLanguage.json", "source.reg"),
    "cmake": ("cmake", "CMake.tmLanguage.json", "source.cmake"),
    "sh": ("sh", "shell-unix-bash.tmLanguage.json", "source.shell"),
    "swift": ("swift", "swift.tmLanguage.json", "source.swift"),
    "diff": ("diff", "diff.tmLanguage.json", "source.diff"),
    "git_commit": ("git-base", "git-commit.tmLanguage.json",
                   "text.git-commit"),
    "git_rebase": ("git-base", "git-rebase.tmLanguage.json",
                   "text.git-rebase"),
    "docker": ("docker", "docker.tmLanguage.json", "source.dockerfile"),
    "make": ("make", "make.tmLanguage.json", "source.makefile"),
}

SCOPE_ALIASES = {
    "text.html.derivative": "text.html.basic",
}


def scope_class(name):
    """Same mapping as r3/r5, so oracle comparisons are comparable."""
    n = (name or "").lower()
    if n.startswith("invalid"):
        return 15
    if n.startswith("comment"):
        return 1
    if n.startswith("punctuation.definition.comment"):
        return 1
    if n.startswith("entity.section"):
        return 12
    if n.startswith("support.function.regname"):
        return 13
    # Markdown link titles and targets are one entity; the generic string
    # and markup rules below would split them into two colours.
    if n.startswith(("string.other.link", "markup.underline.link",
                     "constant.other.reference.link")):
        return 8
    if n.startswith("string"):
        return 2
    if n.startswith("keyword.operator"):
        return 10
    if n.startswith("keyword"):
        return 3
    if n.startswith("storage.modifier") and not n.startswith(
            ("storage.modifier.pointer", "storage.modifier.reference",
             "storage.modifier.array", "storage.modifier.lambda")):
        return 3
    if n.startswith(("storage.type.$0", "storage.type.$1")):
        return 3
    if n.startswith("storage.type.namespace"):
        return 3
    if n.startswith(("storage.type.extern", "storage.type.asm",
                     "storage.type.decltype")):
        return 3
    if n.startswith("storage.type.template") and not n.startswith(
            "storage.type.template.argument"):
        return 3
    if n.startswith(("storage.type.record", "storage.type.delegate",
                     "storage.type.event", "storage.type.operator",
                     "storage.type.accessor")):
        return 3
    if n.startswith("storage.type.type"):
        return 3
    if n.startswith("storage.type.internaldeclaration"):
        return 1
    if n.startswith(("storage.type.class", "storage.type.struct",
                     "storage.type.union", "storage.type.enum",
                     "storage.type.interface", "storage.type.trait",
                     "storage.type.function", "storage.type.const",
                     "storage.type.modifier")):
        return 3
    if n.startswith("constant.numeric"):
        return 4
    if n.startswith("constant"):
        return 5
    if n.startswith(("storage.type", "entity.name.type", "support.type",
                     "entity.name.class", "storage")):
        return 6
    if n.startswith("entity.other.inherited-class"):
        return 6
    if n.startswith(("entity.name.namespace", "entity.name.scope-resolution")):
        return 6
    if n.startswith("support.constant"):
        return 5
    if n.startswith("support.class"):
        return 6
    if n.startswith("support.other.attribute"):
        return 13
    # LaTeX wraps whole environments (itemize, tikz, ...) in
    # meta.function.environment; that scope is structural, not a function.
    if n.startswith("meta.function.environment"):
        return 0
    if n.startswith(("entity.name.function", "support.function",
                     "meta.function")):
        return 7
    if n.startswith(("variable", "entity.name.variable", "support.variable")):
        return 8
    if n.startswith("punctuation"):
        return 9
    if n.startswith("entity.name.tag") or n.startswith("meta.tag"):
        return 12
    if n.startswith("entity.other.attribute-name"):
        return 13
    if n.startswith(("markup.heading", "meta.heading")):
        return 3
    if n.startswith("markup.inline.raw"):
        return 2
    if n.startswith("markup"):
        return 14
    if n.startswith(("meta.preprocessor", "keyword.control.preprocessor")):
        return 11
    return 0


def scope_list_class(name):
    """Class of the last non-zero scope in a space-separated compound.

    TextMate scopes are stacks of dot-names; a grammar rule may pack several
    into one `name` string ("string.json support.type.property-name.json").
    The oracle colours by the innermost mapped scope, so the last non-zero
    part wins."""
    best = 0
    for part in (name or "").split():
        if part.startswith(("meta.embedded.line",
                            "meta.embedded.expression")):
            best = 0
            continue
        c = scope_class(part)
        if c:
            best = c
    return best


_SELECTOR_TOKEN = re.compile(
    r"[LR]:|[A-Za-z0-9_.:][A-Za-z0-9_.:-]*|[,\|\-()]")


def _scope_prefix_match(scope, selector):
    if not scope:
        return False
    if scope == selector:
        return True
    n = len(selector)
    return len(scope) > n and scope.startswith(selector) and scope[n] == "."


def simple_selector_trigger(tokens):
    """Single-scope selector (`L:scope`) or None for a complex expression."""
    if any(tok in ("-", "(", ")", "|", ",") for tok in tokens):
        return None
    scopes = [tok for tok in tokens if tok not in ("L:", "R:")]
    return scopes[0] if len(scopes) == 1 else None


def scope_names(value):
    if not isinstance(value, str):
        return ()
    return tuple(value.split())


def best_scope_class(node, depth=0):
    """Class of the rule's own span: `name` only.

    `contentName` belongs to the content between begin/end delimiters and
    must not paint the delimiters; captures are sub-spans and must not paint
    the whole match (TextMate semantics)."""
    if not isinstance(node, dict):
        return 0
    v = node.get("name")
    if isinstance(v, str) and v:
        return scope_list_class(v)
    return 0


def capture_own_class(node):
    """Class of a capture entry's own scope, ignoring nested patterns."""
    if not isinstance(node, dict):
        return 0
    for key in ("name", "contentName"):
        v = node.get(key)
        if isinstance(v, str) and v:
            c = scope_list_class(v)
            if c:
                return c
    return 0


def content_class(node):
    cn = node.get("contentName")
    if isinstance(cn, str) and cn:
        c = scope_list_class(cn)
        if c:
            return c
        if any(p.startswith(("meta.embedded.line", "meta.embedded.expression"))
               for p in cn.split()):
            return 0xFF   # explicit plain: embedded code is not the outer string
    n = node.get("name")
    if isinstance(n, str):
        return scope_list_class(n)
    return 0


def capture_scope_class(node, depth=0):
    """Class for a capture entry: `name` first, then nested patterns.

    A capture may carry no name but `patterns` that push scopes over its
    span; the oracle then paints the capture through those inner scopes."""
    if depth > 8 or not isinstance(node, dict):
        return 0
    for key in ("name", "contentName"):
        v = node.get(key)
        if isinstance(v, str) and v:
            c = scope_list_class(v)
            if c:
                return c
    for key in ("captures", "beginCaptures", "endCaptures", "whileCaptures"):
        caps = node.get(key)
        if isinstance(caps, dict):
            for v in caps.values():
                c = capture_scope_class(v, depth + 1)
                if c:
                    return c
    pats = node.get("patterns")
    if isinstance(pats, list):
        for v in pats:
            c = capture_scope_class(v, depth + 1)
            if c:
                return c
    return 0


def capture_classes(node, key):
    caps = node.get(key)
    out = {}
    if not isinstance(caps, dict):
        return out
    for k, v in caps.items():
        try:
            idx = int(k)
        except (TypeError, ValueError):
            continue
        if idx < 0 or not isinstance(v, dict):
            continue
        c = capture_scope_class(v)
        if c:
            out[idx] = c
    return out


NO_SUB = 0xFFFF
WHOLE_MATCH = 1
SUBSTATE_FLAG = 2


def cap_entries(classes, remap):
    """Map `captures` (kind, sub_state) onto capmap entries.  Group 0 is the
    whole match: it keeps slot 0 and is flagged so emit_map uses the match
    span instead of a saved position."""
    out = []
    for orig, (kind, sub) in classes.items():
        subf = SUBSTATE_FLAG if sub != NO_SUB else 0
        if orig == 0:
            out.append((0, kind, WHOLE_MATCH | subf, sub))
        elif orig in remap:
            out.append((remap[orig], kind, subf, sub))
    return out


def collect_backrefs(node, out):
    if isinstance(node, tm.BackRef):
        out.add(node.slot)
    elif isinstance(node, tm.Cat) or isinstance(node, tm.Alt):
        for x in node.items:
            collect_backrefs(x, out)
    elif isinstance(node, tm.Rep):
        collect_backrefs(node.item, out)
    elif isinstance(node, (tm.Grp, tm.Cap, tm.Look, tm.Absent)):
        collect_backrefs(node.item, out)


def has_node(node, cls):
    if isinstance(node, cls):
        return True
    if isinstance(node, (tm.Cat, tm.Alt)):
        return any(has_node(x, cls) for x in node.items)
    if isinstance(node, tm.Rep):
        return has_node(node.item, cls)
    if isinstance(node, (tm.Grp, tm.Cap, tm.Look, tm.Absent)):
        return has_node(node.item, cls)
    return False


def byte_atom(node):
    """True when the atom consumes exactly one byte (mask-like)."""
    if isinstance(node, (tm.Any, tm.Cls)):
        return True
    return isinstance(node, tm.Lit) and node.cp <= 0xFF


def poss_guard(node):
    """Rewrite X{min,inf}+ (single-byte X) as X{min} X* (?!X).

    The VM has no atomic groups, so a possessive repeat is compiled as a
    greedy one and keeps a continuation thread alive on every byte of the
    run.  On indented lines that continuation is a huge declaration or
    comment alternation, which made the cost grow with indent^2.  For a
    one-byte atom the guarded loop is equivalent: it may only leave the run
    where X cannot continue."""
    if isinstance(node, tm.Rep):
        item = poss_guard(node.item)
        if node.poss and node.max is None and not node.lazy \
                and byte_atom(item):
            head = [item] * node.min
            return tm.Cat(head + [tm.Rep(item, 0, None),
                                  tm.Look("la", True, item)])
        return tm.Rep(item, node.min, node.max, node.lazy, node.poss)
    if isinstance(node, tm.Cat):
        return tm.Cat([poss_guard(x) for x in node.items])
    if isinstance(node, tm.Alt):
        return tm.Alt([poss_guard(x) for x in node.items])
    if isinstance(node, tm.Grp):
        return tm.Grp(poss_guard(node.item))
    if isinstance(node, tm.Cap):
        return tm.Cap(poss_guard(node.item), node.idx, node.name)
    if isinstance(node, tm.Look):
        return tm.Look(node.kind, node.neg, poss_guard(node.item))
    if isinstance(node, tm.Absent):
        return tm.Absent(poss_guard(node.item))
    return node


def canonical_possessive(node):
    """(?:X+)?+ / (?:X*)?+ over a single-byte atom is X*+.

    Canonicalizing before ws_run_safe lets the rule carry RULE_WS_RUN: the
    memo predicate only understands a direct possessive run, while the
    guarded form poss_guard emits later is a greedy loop plus lookahead."""
    if isinstance(node, tm.Rep):
        item = canonical_possessive(node.item)
        if node.poss and node.max == 1 and node.min == 0 and not node.lazy:
            inner = _unwrap(item)
            if isinstance(inner, tm.Rep) and not inner.lazy \
                    and inner.max is None and inner.min in (0, 1) \
                    and byte_atom(inner.item):
                return tm.Rep(inner.item, 0, None, False, True)
        return tm.Rep(item, node.min, node.max, node.lazy, node.poss)
    if isinstance(node, tm.Cat):
        return tm.Cat([canonical_possessive(x) for x in node.items])
    if isinstance(node, tm.Alt):
        return tm.Alt([canonical_possessive(x) for x in node.items])
    if isinstance(node, tm.Grp):
        return tm.Grp(canonical_possessive(node.item))
    if isinstance(node, tm.Cap):
        return tm.Cap(canonical_possessive(node.item), node.idx, node.name)
    if isinstance(node, tm.Look):
        return tm.Look(node.kind, node.neg, canonical_possessive(node.item))
    if isinstance(node, tm.Absent):
        return tm.Absent(canonical_possessive(node.item))
    return node


WS_RUN_BITS = (1 << 0x09) | (1 << 0x20)


def _unwrap(node):
    while isinstance(node, (tm.Grp, tm.Cap)):
        node = node.item
    return node


def _first_ast(node):
    if isinstance(node, tm.Lit):
        return (1 << node.cp) if node.cp < 256 else tm.ALL_BYTES
    if isinstance(node, tm.Cls):
        return tm.cls_mask(node.ranges, node.neg)
    if isinstance(node, tm.Any):
        return tm.ALL_BYTES & ~(1 << 10)
    if isinstance(node, tm.Cat):
        m = 0
        for x in node.items:
            m |= _first_ast(x)
            if tm.width(x)[0] != 0:
                break
        return m
    if isinstance(node, tm.Alt):
        m = 0
        for x in node.items:
            m |= _first_ast(x)
        return m
    if isinstance(node, tm.Rep):
        return _first_ast(node.item)
    if isinstance(node, (tm.Assert, tm.Look)):
        return 0
    return tm.ALL_BYTES


def _possessive_ws_run(node):
    if not (isinstance(node, tm.Rep) and node.poss and node.max is None
            and not node.lazy):
        return False
    item = _unwrap(node.item)
    return (isinstance(item, tm.Cls)
            and (tm.cls_mask(item.ranges, item.neg) & WS_RUN_BITS)
            == WS_RUN_BITS)


def ws_run_safe_seq(items, depth=0):
    if not items or depth > 600:
        return False
    node = _unwrap(items[0])
    rest = items[1:]
    if _possessive_ws_run(node):
        return True
    if isinstance(node, tm.Cat):
        return ws_run_safe_seq(list(node.items) + rest, depth + 1)
    if isinstance(node, tm.Alt):
        return all(ws_run_safe_seq([x] + rest, depth + 1)
                   for x in node.items)
    if isinstance(node, tm.Rep):
        if node.max == 0:
            return ws_run_safe_seq(rest, depth + 1)
        if node.min:
            return ws_run_safe_seq([node.item] + rest, depth + 1)
        return (ws_run_safe_seq(rest, depth + 1)
                and ws_run_safe_seq([node.item] + rest, depth + 1))
    if isinstance(node, (tm.Assert, tm.Look)):
        return ws_run_safe_seq(rest, depth + 1)
    if isinstance(node, (tm.Lit, tm.Cls, tm.Any)):
        return not (_first_ast(node) & WS_RUN_BITS)
    return False


def ws_run_safe(node):
    """True when a failed attempt at the first byte of a space/tab run implies
    failure at every later byte of that run: every alternative either consumes
    the whole run possessively (its continuation then sees the run end, which
    is the same for all starts) or stops before a run byte.  The VM skips such
    rules once they failed inside a run."""
    return ws_run_safe_seq([node])


def literal_seq(node):
    """Bytes of a plain literal alternative, None when the node is not one."""
    while isinstance(node, tm.Grp):
        node = node.item
    if isinstance(node, tm.Lit):
        return (node.cp,) if node.cp <= 0xFF else None
    if isinstance(node, tm.Cat):
        out = ()
        for x in node.items:
            s = literal_seq(x)
            if s is None:
                return None
            out += s
        return out
    return None


class LitTrie:
    __slots__ = ("kids", "accept", "min_alt")

    def __init__(self, min_alt):
        self.kids = {}
        self.accept = -1
        self.min_alt = min_alt

    def add(self, seq, alt):
        node = self
        for b in seq:
            nxt = node.kids.get(b)
            if nxt is None:
                nxt = LitTrie(alt)
                node.kids[b] = nxt
            elif alt < nxt.min_alt:
                nxt.min_alt = alt
            node = nxt
        if node.accept < 0 or alt < node.accept:
            node.accept = alt


class UnsupportedRule(Exception):
    pass


class Grammar:
    def __init__(self, scope, data, path):
        self.scope = scope
        self.data = data
        self.path = path
        self.repo = data.get("repository") or {}
        self.patterns = data.get("patterns") or []
        self.injections = data.get("injections") or {}


class Registry:
    def __init__(self):
        self.by_scope = {}

    def load_dir(self, root):
        for dirpath, _dirs, files in os.walk(root):
            for name in files:
                if not name.endswith(".json"):
                    continue
                path = os.path.join(dirpath, name)
                try:
                    with open(path, encoding="utf-8") as f:
                        data = json.load(f)
                except (OSError, ValueError):
                    continue
                scope = data.get("scopeName")
                if not scope:
                    continue
                self.by_scope.setdefault(scope, Grammar(scope, data, path))

    def get(self, scope):
        scope = SCOPE_ALIASES.get(scope, scope)
        return self.by_scope.get(scope)


class Frag:
    __slots__ = ("start", "outs")

    def __init__(self, start, outs):
        self.start = start
        self.outs = outs


class Builder:
    """Patch-list Thompson construction with save/backref/look edges."""

    def __init__(self, stats=None):
        self.subs = []          # (nfa, start, accept)
        self.stats = stats if stats is not None else collections.Counter()

    def _empty(self, nfa):
        s = nfa.state()
        return Frag(s, [(s, -1)])

    def _consume(self, nfa, edge):
        s = nfa.state()
        nfa.edges[s].append(edge)
        return Frag(s, [(s, 0)])

    def _patch(self, nfa, outs, target):
        for st, slot in outs:
            if slot < 0:
                nfa.eps(st, target)
            else:
                kind, arg, _old = nfa.edges[st][slot]
                nfa.edges[st][slot] = (kind, arg, target)

    def _cat(self, nfa, frags):
        if not frags:
            return self._empty(nfa)
        cur = frags[0]
        for nxt in frags[1:]:
            self._patch(nfa, cur.outs, nxt.start)
            cur = Frag(cur.start, nxt.outs)
        return cur

    def finish(self, nfa, frag):
        end = nfa.state()
        self._patch(nfa, frag.outs, end)
        return frag.start, end

    def _trie_child(self, nfa, byte, node):
        if nfa.count > MAX_NFA:
            raise UnsupportedRule("state-cap")
        f = self._consume(nfa, ("byte", tm.mask(byte, byte), None))
        if not node.kids:
            return f
        sub = self._trie_node(nfa, node)
        self._patch(nfa, f.outs, sub.start)
        return Frag(f.start, sub.outs)

    def _trie_node(self, nfa, node):
        conts = []
        if node.accept >= 0:
            conts.append((node.accept, -1, None))
        for byte, kid in node.kids.items():
            conts.append((kid.min_alt, byte, kid))
        if not node.kids:
            return self._empty(nfa)
        conts.sort(key=lambda c: c[0])
        if len(conts) == 1:
            return self._trie_child(nfa, conts[0][1], conts[0][2])
        s = nfa.state()
        outs = []
        for _alt, byte, kid in conts:
            if byte < 0:
                slot = len(nfa.edges[s])
                nfa.eps(s, -1)
                outs.append((s, slot))
            else:
                f = self._trie_child(nfa, byte, kid)
                nfa.eps(s, f.start)
                outs.extend(f.outs)
        return Frag(s, outs)

    def build(self, nfa, node):
        if nfa.count > MAX_NFA:
            raise UnsupportedRule("state-cap")
        if isinstance(node, tm.Cat):
            return self._cat(nfa, [self.build(nfa, x) for x in node.items])
        if isinstance(node, tm.Lit):
            return self._consume(nfa,
                                 ("byte", tm.mask(node.cp, node.cp), None))
        if isinstance(node, tm.Cls):
            return self._consume(nfa,
                                 ("byte", tm.cls_mask(node.ranges, node.neg),
                                  None))
        if isinstance(node, tm.Any):
            return self._consume(nfa, ("byte",
                                       tm.ALL_BYTES & ~tm.mask(10, 10), None))
        if isinstance(node, tm.Alt):
            if not node.items:
                return self._empty(nfa)
            seqs = [literal_seq(x) for x in node.items]
            if len(seqs) >= 2 and all(s is not None for s in seqs):
                root = LitTrie(0)
                for i, seq in enumerate(seqs):
                    root.add(seq, i)
                return self._trie_node(nfa, root)
            s = nfa.state()
            outs = []
            for item in node.items:
                f = self.build(nfa, item)
                nfa.eps(s, f.start)
                outs.extend(f.outs)
            return Frag(s, outs)
        if isinstance(node, tm.Grp):
            return self.build(nfa, node.item)
        if isinstance(node, tm.Cap):
            start = self._consume(nfa, ("save", node.idx * 2, None))
            mid = self.build(nfa, node.item)
            self._patch(nfa, start.outs, mid.start)
            end = self._consume(nfa, ("save", node.idx * 2 + 1, None))
            self._patch(nfa, mid.outs, end.start)
            return Frag(start.start, end.outs)
        if isinstance(node, tm.Assert):
            return self._consume(nfa, ("assert", node.kind, None))
        if isinstance(node, tm.BackRef):
            return self._consume(nfa, ("backref", (node.slot,
                                                   node.external), None))
        if isinstance(node, tm.SubCall):
            raise UnsupportedRule("subroutine-residual")
        if isinstance(node, tm.Look):
            mn, mx = tm.width(node.item)
            if node.kind == "lb":
                if mx is None:
                    mx = LB_UNBOUNDED
                elif mx > MAX_LB:
                    raise UnsupportedRule("lb-width-%d" % mx)
                simple = lb_item(node.item)
                if simple is not None:
                    w, m1, m2, m3, start_alt, need_start = simple
                    return self._consume(nfa,
                                         ("lbsimple", (node.neg, w, m1, m2,
                                                       m3, start_alt,
                                                       need_start), None))
                seqs = lb_seq(node.item)
                if seqs is not None:
                    return self._consume(
                        nfa, ("lbset", (node.neg, tuple(seqs)), None))
            sub = tm.Nfa()
            f = self.build(sub, node.item)
            a, b = self.finish(sub, f)
            sid = len(self.subs)
            self.subs.append((sub, a, b))
            return self._consume(nfa, ("look", (node.kind, node.neg, sid,
                                                mx if node.kind == "lb" else 0),
                                       None))
        if isinstance(node, tm.Absent):
            expanded = tm.Rep(tm.Cat([tm.Look("la", True, node.item),
                                      tm.Any()]), 0, None)
            return self.build(nfa, expanded)
        if isinstance(node, tm.Rep):
            mn, mx = node.min, node.max
            if mx is not None and mx - mn > 32:
                mx = mn + 32
                self.stats["repeat_clamped"] += 1
            lazy = node.lazy

            # The VM explores SPLIT targets in edge order and stops at the
            # first match in priority order, so a lazy repeat adds the exit
            # edge before the loop edge.
            def opt(item):
                s = nfa.state()
                f = self.build(nfa, item)
                if lazy:
                    e = nfa.state()
                    nfa.eps(s, e)
                    nfa.eps(s, f.start)
                    return Frag(s, f.outs + [(e, -1)])
                nfa.eps(s, f.start)
                return Frag(s, f.outs + [(s, -1)])

            if mx is None:
                if mn == 0:
                    s = nfa.state()
                    f = self.build(nfa, node.item)
                    if lazy:
                        e = nfa.state()
                        nfa.eps(s, e)
                        nfa.eps(s, f.start)
                        self._patch(nfa, f.outs, s)
                        return Frag(s, [(e, -1)])
                    nfa.eps(s, f.start)
                    self._patch(nfa, f.outs, s)
                    return Frag(s, [(s, -1)])
                head = self._cat(nfa, [self.build(nfa, node.item)
                                       for _ in range(mn)])
                loop = self.build(nfa, node.item)
                s = nfa.state()
                if lazy:
                    e = nfa.state()
                    nfa.eps(s, e)
                    nfa.eps(s, loop.start)
                    self._patch(nfa, head.outs, s)
                    self._patch(nfa, loop.outs, s)
                    return Frag(head.start, [(e, -1)])
                nfa.eps(s, loop.start)
                self._patch(nfa, head.outs, s)
                self._patch(nfa, loop.outs, s)
                return Frag(head.start, [(s, -1)])
            parts = [self.build(nfa, node.item) for _ in range(mn)]
            parts.extend(opt(node.item) for _ in range(mx - mn))
            return self._cat(nfa, parts)
        if isinstance(node, XmlEmptyTag):
            return self._consume(nfa, ("xmlempty", node.slot, None))
        if isinstance(node, tm.Unsupported):
            raise UnsupportedRule(node.reason)
        raise UnsupportedRule("ast-" + type(node).__name__)


def binarize(nfa):
    st = 0
    while st < nfa.count:
        edges = nfa.edges[st]
        if len(edges) > 2:
            if any(k != "eps" for k, _a, _t in edges):
                raise UnsupportedRule("mixed-edges")
            targets = [t for _k, _a, t in edges]
            nfa.edges[st] = []
            while len(targets) > 2:
                a = targets.pop(0)
                b = targets.pop(0)
                ns = nfa.state()
                nfa.eps(ns, a)
                nfa.eps(ns, b)
                targets.append(ns)
            for t in targets:
                nfa.eps(st, t)
        st += 1


def first_mask(nfa, start, subs=None, visiting=()):
    """First-byte set for a match starting at `start`.

    Returns (words, unconstrained). Unconstrained means a MATCH is
    reachable over zero-width edges without constraining the byte at the
    start position; the set is then ALL. A positive lookahead contributes
    its sub-program's first set only when that sub-program is not nullable;
    a negative lookahead (and a backref) leaves the byte unconstrained.
    """
    words = [0] * 8
    stack = [start]
    seen = set()
    while stack:
        st = stack.pop()
        if st in seen:
            continue
        seen.add(st)
        if not nfa.edges[st]:
            return [0xFFFFFFFF] * 8, True
        for kind, arg, tgt in nfa.edges[st]:
            if kind == "byte":
                for w in range(8):
                    words[w] |= (arg >> (32 * w)) & 0xFFFFFFFF
            elif kind in ("eps", "save", "assert", "lbsimple", "lbset",
                          "xmlempty"):
                stack.append(tgt)
            elif kind == "look":
                if arg[0] == "lb":
                    stack.append(tgt)
                    continue
                sid = arg[2]
                if arg[1] or subs is None or sid >= len(subs) \
                        or sid in visiting:
                    return [0xFFFFFFFF] * 8, False
                sub = subs[sid]
                sw, unc = first_mask(sub[0], sub[1], subs, visiting + (sid,))
                if unc:
                    stack.append(tgt)
                else:
                    for w in range(8):
                        words[w] |= sw[w]
            else:
                return [0xFFFFFFFF] * 8, False
    if not any(words):
        return [0xFFFFFFFF] * 8, False
    return words, False


def can_match_empty(code, start, length):
    """True when MATCH is reachable without consuming a byte."""
    end = start + length
    if start >= end:
        return False
    stack = [start]
    seen = set()
    while stack:
        pc = stack.pop()
        if pc in seen or pc < start or pc >= end:
            continue
        seen.add(pc)
        op, _arg, _m, a, b = code[pc]
        if op == 6:
            return True
        if op == 1:
            continue
        if op == 2:
            stack.append(a)
            stack.append(b)
        elif op in (5, 9, 10):
            stack.append(b)
        else:
            stack.append(a)
    return False


def min_consumed(code, start, length):
    """Lower bound on bytes consumed before MATCH (0 = unknown)."""
    end = start + length
    if start >= end:
        return 0
    inf = 1 << 30
    dist = {start: 0}
    dq = collections.deque([start])
    best = inf
    while dq:
        pc = dq.popleft()
        d = dist[pc]
        if d >= best:
            continue
        op, _arg, _m, a, b = code[pc]
        if op == 6:
            best = d
            continue
        if op == 2:
            nxt = ((a, 0), (b, 0))
        elif op == 1:
            nxt = ((a, 1),)
        elif op in (5, 9, 10):
            nxt = ((b, 0),)
        else:
            nxt = ((a, 0),)
        for t, w in nxt:
            if t < start or t >= end:
                return 0
            nd = d + w
            if nd < dist.get(t, inf):
                dist[t] = nd
                if w:
                    dq.append(t)
                else:
                    dq.appendleft(t)
    if best == inf:
        return 0
    return best if best < 0xFFFF else 0xFFFF


def last_mask(nfa, start, accept):
    """(words, nullable) for the possible last consumed byte.

    words is None when the program can match empty or contains a backref
    (the byte set is then unknown); both cases mean 'no prefilter'."""
    preds = [[] for _ in range(nfa.count)]
    for st in range(nfa.count):
        for kind, _arg, tgt in nfa.edges[st]:
            if kind not in ("byte", "backref"):
                preds[tgt].append(st)
    back = {accept}
    stack = [accept]
    while stack:
        st = stack.pop()
        for p in preds[st]:
            if p not in back:
                back.add(p)
                stack.append(p)
    if start in back:
        return None, True
    words = [0] * 8
    for st in range(nfa.count):
        for kind, arg, tgt in nfa.edges[st]:
            if tgt not in back:
                continue
            if kind == "backref":
                return None, False
            if kind == "byte":
                for w in range(8):
                    words[w] |= (arg >> (32 * w)) & 0xFFFFFFFF
    if not any(words):
        return None, False
    return words, False


def _fold_letter(node):
    """Lowercase byte of a (?i:) single-letter class, else None."""
    if not isinstance(node, tm.Cls) or node.neg:
        return None
    rs = sorted(node.ranges)
    if len(rs) != 2:
        return None
    (a0, a1), (b0, b1) = rs
    if a0 != a1 or b0 != b1 or b0 - a0 != 0x20:
        return None
    if not (0x41 <= a0 <= 0x5A and 0x61 <= b0 <= 0x7A):
        return None
    return b0


def _cls_single_byte(node):
    if isinstance(node, tm.Lit):
        if node.cp > 0xFF:
            return None
        b = node.cp
        return b + 0x20 if 0x41 <= b <= 0x5A else b
    if isinstance(node, tm.Cls):
        if node.neg:
            return None
        rs = sorted(node.ranges)
        if len(rs) == 1 and rs[0][0] == rs[0][1] and rs[0][0] <= 0xFF:
            b = rs[0][0]
            return b + 0x20 if 0x41 <= b <= 0x5A else b
        return _fold_letter(node)
    return None


def _alias_literal(node):
    if isinstance(node, (tm.Grp, tm.Cap)):
        return _alias_literal(node.item)
    b = _cls_single_byte(node)
    if b is not None:
        return bytes([b])
    if isinstance(node, tm.Cat):
        out = b""
        for x in node.items:
            part = _alias_literal(x)
            if part is None:
                return None
            out += part
        return out or None
    return None


def _alias_gate(node):
    if isinstance(node, (tm.Grp, tm.Cap)):
        return _alias_gate(node.item)
    b = _cls_single_byte(node)
    if b is not None:
        return bytes([b])
    if isinstance(node, tm.Cat):
        out = b""
        for x in node.items:
            part = _alias_literal(x)
            if part is None:
                out += _alias_gate(x)
                break
            out += part
        return out
    return b""


def _alias_need(node, limit=255):
    if isinstance(node, (tm.Grp, tm.Cap)):
        return _alias_need(node.item, limit)
    if isinstance(node, (tm.Lit, tm.Cls, tm.Any)):
        return 1
    if isinstance(node, tm.Cat):
        total = 0
        for x in node.items:
            total += _alias_need(x, limit)
            if total >= limit:
                return limit
        return total
    if isinstance(node, tm.Alt):
        if not node.items:
            return 0
        return min(_alias_need(x, limit) for x in node.items)
    if isinstance(node, tm.Rep):
        return min(limit, node.min * _alias_need(node.item, limit))
    return 0


def _unwrap_grp(node):
    while isinstance(node, tm.Grp):
        node = node.item
    return node


def _ws_class_mask(node):
    if isinstance(node, tm.Cls) and not node.neg \
            and node.ranges == tm.SIMPLE_ESC["s"]:
        return tm.cls_mask(node.ranges, False)
    return None


def _not_bt_mask():
    return tm.ALL_BYTES & ~tm.mask(0x60, 0x60)


def fence_signature(begin_t, bslots, needed, begin_refs):
    """Exact markdown fence-begin shape, or None.

    The family path re-implements the prefix/tail scan and fills only the
    indent/fence capture slots, so anything it cannot reproduce exactly
    stays a normal rule.
    """
    if begin_refs or set(needed) != {2, 3}:
        return None
    if not isinstance(begin_t, tm.Cat) or len(begin_t.items) != 5:
        return None
    items = begin_t.items
    anchor = _unwrap_grp(items[0])
    if not isinstance(anchor, tm.Alt) or len(anchor.items) != 2:
        return None
    kinds = sorted(x.kind for x in anchor.items if isinstance(x, tm.Assert))
    if kinds != ["bol", "gstart"]:
        return None
    indent = items[1]
    if not isinstance(indent, tm.Cap) or not isinstance(indent.item, tm.Rep):
        return None
    rep = indent.item
    if rep.min != 0 or rep.max is not None:
        return None
    ws = _ws_class_mask(rep.item)
    if ws is None:
        return None
    fence = items[2]
    if not isinstance(fence, tm.Cap) or not isinstance(fence.item, tm.Alt):
        return None
    runs = []
    for alt in fence.item.items:
        if not isinstance(alt, tm.Rep) or alt.max is not None \
                or alt.min < 1 or not isinstance(alt.item, tm.Lit):
            return None
        if alt.item.cp not in (0x60, 0x7E):
            return None
        runs.append((alt.item.cp, alt.min))
    if len(runs) != 2 or runs[0][0] == runs[1][0] \
            or runs[0][1] != runs[1][1]:
        return None
    post = items[3]
    if not isinstance(post, tm.Rep) or post.min != 0 or post.max is not None \
            or _ws_class_mask(post.item) != ws:
        return None
    base = {
        "ws": ws, "fence": tuple(runs), "min_fence": runs[0][1],
        "tail_cls": _not_bt_mask(), "indent_slot": indent.idx,
        "fence_slot": fence.idx, "unknown": False, "tail": 0, "aliases": [],
    }
    if not (1 <= indent.idx < 64 and 1 <= fence.idx < 64):
        return None
    tail_cls = base["tail_cls"]
    tail_mask = ws
    for ch in ":,{?":
        tail_mask |= 1 << ord(ch)
    body = _unwrap_grp(items[4])
    if isinstance(body, tm.Look):
        if body.kind != "la" or body.neg:
            return None
        sub = _unwrap_grp(body.item)
        if not isinstance(sub, tm.Cat) or len(sub.items) != 2:
            return None
        end = sub.items[1]
        if not isinstance(end, tm.Assert) or end.kind != "eol":
            return None
        opt = sub.items[0]
        if not isinstance(opt, tm.Rep) or opt.min != 0 or opt.max != 1:
            return None
        inner = _unwrap_grp(opt.item)
        if not isinstance(inner, tm.Rep) or inner.min != 0 \
                or inner.max is not None or not isinstance(inner.item, tm.Cls):
            return None
        if tm.cls_mask(inner.item.ranges, inner.item.neg) != tail_cls:
            return None
        base["unknown"] = True
        # No tail group; the shared mask keeps the family contract uniform.
        base["tail"] = tail_mask
        return base
    if not isinstance(body, tm.Cat) or len(body.items) != 3:
        return None
    lang = _unwrap_grp(body.items[0])
    if isinstance(lang, tm.Alt):
        alts = lang.items
    else:
        alts = [lang]
    if not alts:
        return None
    opt = body.items[1]
    if not isinstance(opt, tm.Rep) or opt.min != 0 or opt.max != 1:
        return None
    tail = _unwrap_grp(opt.item)
    if not isinstance(tail, tm.Cat) or len(tail.items) != 2:
        return None
    sep = _unwrap_grp(tail.items[0])
    rest = tail.items[1]
    if not isinstance(rest, tm.Rep) or rest.min != 0 or rest.max is not None \
            or not isinstance(rest.item, tm.Cls):
        return None
    if tm.cls_mask(rest.item.ranges, rest.item.neg) != tail_cls:
        return None
    if not isinstance(sep, tm.Alt):
        return None
    seen = set()
    for x in sep.items:
        if isinstance(x, tm.Rep) and x.min >= 1 and x.max is None \
                and _ws_class_mask(x.item) == ws:
            seen.add("ws")
        elif isinstance(x, tm.Lit) and x.cp <= 0xFF \
                and chr(x.cp) in ":,{?":
            seen.add(chr(x.cp))
        else:
            return None
    if seen != {"ws", ":", ",", "{", "?"}:
        return None
    for alt in alts:
        lit = _alias_literal(alt)
        if lit is not None:
            base["aliases"].append(("lit", lit))
        else:
            base["aliases"].append(
                ("special", _alias_gate(alt), _alias_need(alt)))
    base["tail"] = tail_mask
    return base


def bol_only(node):
    if isinstance(node, tm.Assert):
        return node.kind in ("bol", "text_start")
    if isinstance(node, tm.Cat):
        return bool(node.items) and bol_only(node.items[0])
    if isinstance(node, tm.Alt):
        return bool(node.items) and all(bol_only(x) for x in node.items)
    if isinstance(node, (tm.Grp, tm.Cap)):
        return bol_only(node.item)
    if isinstance(node, tm.Rep):
        return node.min > 0 and bol_only(node.item)
    return False


def lit_bytes(node):
    if isinstance(node, tm.Lit) and node.cp < 0x100:
        return bytes([node.cp])
    if isinstance(node, tm.Cat):
        out = b""
        for item in node.items:
            b = lit_bytes(item)
            if b is None:
                return None
            out += b
        return out
    if isinstance(node, (tm.Grp, tm.Cap)):
        return lit_bytes(node.item)
    return None


def simple_of(node):
    if isinstance(node, (tm.Grp, tm.Cap)):
        return simple_of(node.item)
    if isinstance(node, tm.Rep) and not node.lazy:
        item = node.item
        while isinstance(item, (tm.Grp, tm.Cap)):
            item = item.item
        if isinstance(item, tm.Cls):
            mask = tm.cls_mask(item.ranges, item.neg)
        elif isinstance(item, tm.Any):
            mask = tm.ALL_BYTES & ~tm.mask(10, 10)
        else:
            mask = None
        if mask is not None:
            mx = 0 if node.max is None else min(node.max, 0xFFFF)
            return ("run", mask, node.min, mx)
    b = lit_bytes(node)
    if b is not None:
        return ("lit", b)
    if isinstance(node, tm.Cls):
        return ("cls", tm.cls_mask(node.ranges, node.neg))
    if isinstance(node, tm.Any):
        return ("cls", tm.ALL_BYTES & ~tm.mask(10, 10))
    return None


def lb_item(node):
    """(width, mask1, mask2, mask3, start_alt, need_start) for a lookbehind
    fragment that can be checked by direct byte compares, or None.

    start_alt: one alternative is the zero-width line-start anchor;
    need_start: the whole sequence must begin at the line start (^prefix)."""
    if isinstance(node, (tm.Grp, tm.Cap)):
        return lb_item(node.item)
    if isinstance(node, tm.Lit) and node.cp < 0x100:
        return (1, tm.mask(node.cp, node.cp), 0, 0, False, False)
    if isinstance(node, tm.Cls):
        return (1, tm.cls_mask(node.ranges, node.neg), 0, 0, False, False)
    if isinstance(node, tm.Any):
        return (1, tm.ALL_BYTES & ~tm.mask(10, 10), 0, 0, False, False)
    if isinstance(node, tm.Assert) and node.kind == "bol":
        return (0, 0, 0, 0, False, True)
    if isinstance(node, tm.Cat):
        width = 0
        masks = [0, 0, 0]
        need_start = False
        for i, x in enumerate(node.items):
            r = lb_item(x)
            if r is None:
                return None
            w, m1, m2, m3, sa, ns = r
            if sa or ns:
                if i != 0:
                    return None
                if sa:
                    return None          # only a top-level Alt may carry this
                need_start = True
                continue
            if width + w > 3:
                return None
            for k, m in enumerate((m1, m2, m3)):
                if k < w:
                    masks[width + k] = m
            width += w
        return (width, masks[0], masks[1], masks[2], False, need_start)
    if isinstance(node, tm.Alt):
        results = []
        for x in node.items:
            r = lb_item(x)
            if r is None:
                return None
            results.append(r)
        if len(results) == 1:
            return results[0]
        starts = [r for r in results if r[0] == 0 and r[5]]
        others = [r for r in results if not (r[0] == 0 and r[5])]
        if starts:
            if len(starts) != 1 or any(r[0] != 1 or r[4] or r[5]
                                       for r in others):
                return None
            m = 0
            for r in others:
                m |= r[1]
            return (1, m, 0, 0, True, False)
        if any(r[0] != 1 or r[4] or r[5] for r in results):
            return None
        m = 0
        for r in results:
            m |= r[1]
        return (1, m, 0, 0, False, False)
    if isinstance(node, tm.Rep):
        if node.max is None or node.min != node.max:
            return None
        n = node.min
        if n < 1 or n > 3:
            return None
        r = lb_item(node.item)
        if r is None or r[0] != 1 or r[4] or r[5]:
            return None
        return (n, r[1], r[1] if n >= 2 else 0, r[1] if n >= 3 else 0,
                False, False)
    return None


MAX_LBSEQ_WIDTH = 16
MAX_LBSEQ_ALTS = 48


def lb_seq(node, depth=0):
    """Expand a lookbehind item into fixed-width byte alternatives.

    Each alternative is (width, anchor_offset, masks): `anchor_offset` is the
    byte position inside the alternative that must equal the line start, or
    None.  Covers alternations of literals/classes and bounded repeats; the
    runtime checks these backwards from the current position without a
    sub-program or a width loop."""
    if depth > 10:
        return None
    if isinstance(node, (tm.Grp, tm.Cap)):
        return lb_seq(node.item, depth + 1)
    if isinstance(node, tm.Lit) and node.cp < 0x100:
        return [(1, None, (tm.mask(node.cp, node.cp),))]
    if isinstance(node, tm.Cls):
        return [(1, None, (tm.cls_mask(node.ranges, node.neg),))]
    if isinstance(node, tm.Any):
        return [(1, None, (tm.ALL_BYTES & ~tm.mask(10, 10),))]
    if isinstance(node, tm.Assert) and node.kind == "bol":
        return [(0, 0, ())]
    if isinstance(node, tm.Cat):
        out = [(0, None, ())]
        for item in node.items:
            r = lb_seq(item, depth + 1)
            if r is None:
                return None
            new = []
            for w1, a1, m1 in out:
                for w2, a2, m2 in r:
                    if a1 is not None and a2 is not None:
                        return None
                    w = w1 + w2
                    if w > MAX_LBSEQ_WIDTH:
                        continue
                    a = a1 if a1 is not None else (
                        a2 + w1 if a2 is not None else None)
                    new.append((w, a, m1 + m2))
                    if len(new) > MAX_LBSEQ_ALTS:
                        return None
            out = new
            if not out:
                return None
        return out
    if isinstance(node, tm.Alt):
        out = []
        for item in node.items:
            r = lb_seq(item, depth + 1)
            if r is None:
                return None
            out.extend(r)
            if len(out) > MAX_LBSEQ_ALTS:
                return None
        return out
    if isinstance(node, tm.Rep):
        if node.max is None:
            return None
        item = lb_seq(node.item, depth + 1)
        if item is None:
            return None
        out = [(0, None, ())] if node.min == 0 else []
        cur = [(0, None, ())]
        for cnt in range(1, node.max + 1):
            new = []
            for w1, a1, m1 in cur:
                for w2, a2, m2 in item:
                    if a1 is not None and a2 is not None:
                        return None
                    w = w1 + w2
                    if w > MAX_LBSEQ_WIDTH:
                        continue
                    a = a1 if a1 is not None else (
                        a2 + w1 if a2 is not None else None)
                    new.append((w, a, m1 + m2))
                    if len(new) > MAX_LBSEQ_ALTS:
                        return None
            cur = new
            if cnt >= node.min:
                out.extend(cur)
                if len(out) > MAX_LBSEQ_ALTS:
                    return None
        return out
    return None


def flatten_caps(node):
    if isinstance(node, (tm.Grp, tm.Cap)):
        return flatten_caps(node.item)
    if isinstance(node, tm.Cat):
        out = []
        for x in node.items:
            out.extend(flatten_caps(x))
        return out
    return [node]


def analyze_xml_end(ast):
    """Recognize </tag ... > (tag from the begin capture) as a direct
    matcher; returns the begin capture slot or None."""
    flat = flatten_caps(ast)
    if len(flat) != 5:
        return None
    a, b, br, rep, c = flat
    if not (isinstance(a, tm.Lit) and a.cp == ord("<")):
        return None
    if not (isinstance(b, tm.Lit) and b.cp == ord("/")):
        return None
    if not (isinstance(br, tm.BackRef) and br.external):
        return None
    if not (isinstance(rep, tm.Rep) and rep.min == 0 and rep.max is None):
        return None
    item = rep.item
    while isinstance(item, (tm.Grp, tm.Cap)):
        item = item.item
    if not isinstance(item, tm.Cls):
        return None
    if not (isinstance(c, tm.Lit) and c.cp == ord(">")):
        return None
    return br.slot


class XmlEmptyTag:
    __slots__ = ("slot",)

    def __init__(self, slot):
        self.slot = slot


def analyze_xml_empty_tag(node):
    """Recognize the XML `(?=(\\s[^>]*)?></\\2>)` lookahead; returns the
    backreference slot or None."""
    if not isinstance(node, tm.Look) or node.kind != "la" or node.neg:
        return None
    item = node.item
    while isinstance(item, (tm.Grp, tm.Cap)):
        item = item.item
    if not isinstance(item, tm.Cat):
        return None
    parts = item.items
    idx = 0
    if parts and isinstance(parts[0], tm.Rep) and parts[0].min == 0 \
            and parts[0].max == 1:
        inner = parts[0].item
        while isinstance(inner, (tm.Grp, tm.Cap)):
            inner = inner.item
        if not isinstance(inner, tm.Cat) or len(inner.items) != 2:
            return None
        if not isinstance(inner.items[0], tm.Cls):
            return None
        if not (isinstance(inner.items[1], tm.Rep)
                and inner.items[1].min == 0 and inner.items[1].max is None):
            return None
        idx = 1
    rest = parts[idx:]
    if len(rest) != 5:
        return None
    gt, lt, slash, ref, gt2 = rest
    if not (isinstance(gt, tm.Lit) and gt.cp == ord(">")
            and isinstance(lt, tm.Lit) and lt.cp == ord("<")
            and isinstance(slash, tm.Lit) and slash.cp == ord("/")
            and isinstance(ref, tm.BackRef) and not ref.external
            and isinstance(gt2, tm.Lit) and gt2.cp == ord(">")):
        return None
    return ref.slot


def _unwrap(node):
    while isinstance(node, (tm.Grp, tm.Cap)):
        node = node.item
    return node


NAME_CHARS = frozenset(
    b"-_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:")
NAME_MASK = 0
for _b in NAME_CHARS:
    NAME_MASK |= tm.mask(_b, _b)


def name_chars_only(node):
    if isinstance(node, tm.Lit):
        return node.cp in NAME_CHARS
    if isinstance(node, tm.Cls):
        return tm.cls_mask(node.ranges, node.neg) & ~NAME_MASK == 0
    if isinstance(node, tm.Cat):
        return all(name_chars_only(x) for x in node.items)
    if isinstance(node, tm.Alt):
        return all(name_chars_only(x) for x in node.items)
    if isinstance(node, (tm.Grp, tm.Cap)):
        return name_chars_only(node.item)
    if isinstance(node, tm.Rep):
        return name_chars_only(node.item)
    return False


def analyze_xml_no_content_begin(ast):
    """`(<)((?:name(:))?local)(?=...></\\2>)` after transform: a literal
    '<', a name part, and the specialized empty-tag lookahead."""
    items = ast.items if isinstance(ast, tm.Cat) else [ast]
    if len(items) != 3:
        return None
    head, name, tail = items
    h = _unwrap(head)
    if not (isinstance(h, tm.Lit) and h.cp == ord("<")):
        return None
    if not isinstance(tail, XmlEmptyTag):
        return None
    if not name_chars_only(name):
        return None
    mn, _mx = tm.width(name)
    return mn >= 1


def newline_dot(node):
    if isinstance(node, tm.Any):
        return tm.Cls([(0, 9), (11, 0xFF)])
    if isinstance(node, tm.Cat):
        return tm.Cat([newline_dot(x) for x in node.items])
    if isinstance(node, tm.Alt):
        return tm.Alt([newline_dot(x) for x in node.items])
    if isinstance(node, tm.Rep):
        return tm.Rep(newline_dot(node.item), node.min, node.max,
                      node.lazy, node.poss)
    if isinstance(node, (tm.Grp, tm.Cap)):
        return type(node)(newline_dot(node.item),
                          *(([node.idx, node.name]) if isinstance(node, tm.Cap)
                            else []))
    if isinstance(node, tm.Look):
        return tm.Look(node.kind, node.neg, newline_dot(node.item))
    if isinstance(node, tm.Absent):
        return tm.Absent(newline_dot(node.item))
    return node


def transform(node, slots, ext_slots, offset, external_mode):
    if isinstance(node, tm.Cap):
        item = transform(node.item, slots, ext_slots, offset, external_mode)
        if node.idx in slots:
            return tm.Cap(item, offset + slots[node.idx], node.name)
        return tm.Grp(item)
    if isinstance(node, tm.BackRef):
        if external_mode:
            # Group 0 is the begin match itself; the VM stores it in the
            # frame's ext atom under slot 0 as well (ext_capture scans
            # every bit of ext_mask, including bit 0).
            if node.slot == 0:
                return tm.BackRef(slot=0, external=True)
            if node.slot not in ext_slots:
                raise UnsupportedRule("ext-ref-missing")
            return tm.BackRef(slot=ext_slots[node.slot], external=True)
        if node.slot not in slots:
            raise UnsupportedRule("int-ref-missing")
        return tm.BackRef(slot=slots[node.slot], external=False)
    if isinstance(node, tm.Cat):
        return tm.Cat([transform(x, slots, ext_slots, offset, external_mode)
                       for x in node.items])
    if isinstance(node, tm.Alt):
        return tm.Alt([transform(x, slots, ext_slots, offset, external_mode)
                       for x in node.items])
    if isinstance(node, tm.Rep):
        return tm.Rep(transform(node.item, slots, ext_slots, offset,
                                external_mode),
                      node.min, node.max, node.lazy, node.poss)
    if isinstance(node, tm.Grp):
        return tm.Grp(transform(node.item, slots, ext_slots, offset,
                                external_mode))
    if isinstance(node, tm.Look):
        if node.kind == "la" and not node.neg and not external_mode:
            tag_slot = analyze_xml_empty_tag(node)
            if tag_slot is not None and tag_slot in slots:
                return XmlEmptyTag(slots[tag_slot])
        return tm.Look(node.kind, node.neg,
                       transform(node.item, slots, ext_slots, offset,
                                 external_mode))
    if isinstance(node, tm.Absent):
        return tm.Absent(transform(node.item, slots, ext_slots, offset,
                                   external_mode))
    if isinstance(node, tm.SubCall):
        raise UnsupportedRule("subroutine-residual")
    return node


def plan_slots(needed):
    needed = {x for x in needed if x and x > 0}
    if len(needed) > MAX_CAPS - 1:
        raise UnsupportedRule("caps-over-%d" % len(needed))
    return {orig: i + 1 for i, orig in enumerate(sorted(needed))}


class ProgramInfo:
    __slots__ = ("start", "len", "accept", "first", "simple_kind",
                 "simple_len", "simple_max", "simple_arg", "bol",
                 "has_caps", "has_backref", "cap_count", "kind", "note",
                 "last_mask_plus1", "ws_run", "min_len")

    def __init__(self):
        self.start = 0
        self.len = 0
        self.accept = 0
        self.first = [0] * 8
        self.simple_kind = 0
        self.simple_len = 0
        self.simple_max = 0
        self.simple_arg = 0
        self.bol = 0
        self.has_caps = 0
        self.has_backref = 0
        self.cap_count = 0
        self.kind = "main"
        self.note = ""
        self.last_mask_plus1 = 0
        self.ws_run = 0
        self.min_len = 0


class GrammarBuild:
    def __init__(self, registry, no_captures=False):
        self.registry = registry
        self.no_captures = no_captures
        self.code = []          # (op, arg, mask, a, b)
        self.masks = []
        self.mask_idx = {}
        self.strs = []
        self.str_idx = {}
        self.progs = []         # ProgramInfo
        self.rules = []         # (prog, push, kind, flags, map_off, map_len)
        self.states = []        # dict
        self.capmaps = []       # (slot, kind)
        self.lbsets = []        # (alt_first, alt_count)
        self.lbalts = []        # (width, anchor, mask_first)
        self.lbmask_ids = []    # u16 mask ids per alternative byte
        self.lbset_cache = {}
        self.tries = []         # Trie objects (VM + bench)
        self.trie_cache = {}
        self.trie_progs = []    # (trie, lbset, tail_mask, flags)
        self.fence_families = []
        self.fence_specials = []    # (rule_off, gate_str_id, gate_len, need)
        self.fence_trie_cache = {}
        self.fence_special_cache = {}
        self.fence_sig = {}         # id(begin node) -> fence_signature() dict
        self.xml_begin_infos = []   # (g1..g5 slots or 0xFF)
        self.xml_begin_cache = {}
        self.state_cache = {}
        self.parse_cache = {}
        self.prog_cache = {}
        self.begin_cache = {}
        self.capmap_cache = {}
        self.stats = collections.Counter()
        self.skip_reasons = collections.Counter()
        self.skip_patterns = collections.Counter()
        self.external_missing = collections.Counter()
        self.approx = collections.Counter()
        self.global_skip = collections.Counter()
        self.injections = []
        self.root_before = []
        self.root_after = []

    def mask_id(self, m):
        idx = self.mask_idx.get(m)
        if idx is None:
            if len(self.masks) > 0xFFFF:
                raise UnsupportedRule("mask-id")
            idx = len(self.masks)
            self.mask_idx[m] = idx
            self.masks.append(m)
        return idx

    def str_id(self, data):
        idx = self.str_idx.get(data)
        if idx is None:
            idx = len(self.strs)
            self.str_idx[data] = idx
            self.strs.append(data)
        return idx

    def parse(self, pattern, external_ok=False):
        key = (pattern, external_ok)
        if key in self.parse_cache:
            return self.parse_cache[key]
        p = tm.Parser(pattern, external_ok=external_ok)
        ast = p.parse()
        if isinstance(ast, tm.Unsupported):
            self.parse_cache[key] = None
            return None
        self.parse_cache[key] = (ast, p)
        return ast, p

    def _add_capmap(self, entries):
        key = tuple(sorted(entries))
        cached = self.capmap_cache.get(key)
        if cached is not None:
            return cached
        off = len(self.capmaps)
        self.capmaps.extend(key)
        res = (off, len(key))
        self.capmap_cache[key] = res
        return res

    def add_lbset(self, alts):
        cached = self.lbset_cache.get(alts)
        if cached is not None:
            return cached
        first = len(self.lbalts)
        tail_mask = 0
        has_zero = False
        for width, anchor, masks in alts:
            mfirst = len(self.lbmask_ids)
            for m in masks:
                mid = self.mask_id(m)
                if mid > 0xFFFF:
                    raise UnsupportedRule("lb-mask-id")
                self.lbmask_ids.append(mid)
            self.lbalts.append(
                (width, 0xFF if anchor is None else anchor, mfirst))
            if width == 0:
                has_zero = True
            else:
                tail_mask |= masks[-1]
        idx = len(self.lbsets)
        self.lbsets.append((first, len(alts)
                            | (0x8000 if has_zero else 0),
                            self.mask_id(tail_mask) if not has_zero else 0))
        self.lbset_cache[alts] = idx
        return idx

    def add_trie(self, words, icase):
        key = (tuple(words), bool(icase))
        cached = self.trie_cache.get(key)
        if cached is not None:
            return cached
        idx = len(self.tries)
        self.tries.append(Trie(words))
        self.trie_cache[key] = idx
        return idx

    def emit_trie_program(self, desc, note):
        words = list(desc["words"])
        if desc["icase"]:
            words = [w.lower() for w in words]
        trie_id = self.add_trie(words, desc["icase"])
        lbset = 0xFFFFFFFF
        flags = 0
        if desc["icase"]:
            flags |= 1
        if desc["opt_backslash"]:
            flags |= 2
        if desc["lead_wb"]:
            flags |= 4
        if desc["tail_wb"]:
            flags |= 8
        if desc["tail_eol"]:
            flags |= 16
        if desc["tail_neg"]:
            flags |= 32
        if desc["lb"] is not None:
            seqs = lb_seq(desc["lb"].item)
            if seqs is None:
                return None
            lbset = self.add_lbset(tuple(seqs))
            if desc["lb"].neg:
                flags |= 64
        tail_mask = 0xFFFFFFFF
        if desc["tail_mask"] is not None:
            tail_mask = self.mask_id(desc["tail_mask"])
        idx = len(self.trie_progs)
        self.trie_progs.append((trie_id, lbset, tail_mask, flags))
        p = ProgramInfo()
        p.kind = "trie"
        p.note = "t:" + note[:72]
        p.simple_kind = 4
        p.simple_arg = idx
        p.first = trie_first_mask(words, desc["icase"], desc["opt_backslash"])
        p.min_len = 1
        self.progs.append(p)
        return len(self.progs) - 1

    def emit_program(self, ast, cap_count, note="", stats=None):
        ast = canonical_possessive(ast)
        ws_run = ws_run_safe(ast)
        has_backref = has_node(ast, tm.BackRef)
        has_look = has_node(ast, tm.Look)
        has_absent = has_node(ast, tm.Absent)
        can_simple = (cap_count == 0 and not has_backref and not has_look
                      and not has_absent)
        if (simple_of(ast) if can_simple else None) is None:
            ast = poss_guard(ast)
            has_look = has_node(ast, tm.Look)
        b = Builder(stats)
        nfa = tm.Nfa()
        try:
            frag = b.build(nfa, ast)
            start, end = b.finish(nfa, frag)
            binarize(nfa)
        except UnsupportedRule as e:
            raise
        base_prog = len(self.progs)
        for i in range(1 + len(b.subs)):
            p = ProgramInfo()
            p.kind = "lb" if i else "main"
            if i:
                # Lookaround sub-programs see the outer capture chain and may
                # refer to it (named groups used inside lookaheads).
                p.has_caps = 1
            if note:
                p.note = note[:72] + (" [lb]" if i else "")
            self.progs.append(p)
        self._emit(nfa, start, end, base_prog, base_prog + 1, b.subs)
        for i, (snfa, ss, se) in enumerate(b.subs):
            binarize(snfa)
            self._emit(snfa, ss, se, base_prog + 1 + i, base_prog + 1,
                       b.subs)
        p = self.progs[base_prog]
        p.has_caps = 1 if (cap_count > 0 or has_backref) else 0
        p.has_backref = 1 if has_backref else 0
        p.cap_count = cap_count
        p.ws_run = ws_run
        sm = None
        if cap_count == 0 and not has_backref and not has_look and not has_absent:
            sm = simple_of(ast)
        if sm:
            if sm[0] == "lit":
                p.simple_kind = 1
                p.simple_len = len(sm[1])
                p.simple_arg = self.str_id(sm[1])
            elif sm[0] == "cls":
                p.simple_kind = 2
                p.simple_len = 1
                p.simple_arg = self.mask_id(sm[1])
            else:
                p.simple_kind = 3
                p.simple_len = sm[2]
                p.simple_max = sm[3]
                p.simple_arg = self.mask_id(sm[1])
        p.bol = 1 if bol_only(ast) else 0
        if not any(p.first):
            p.simple_kind |= 0x80      # nullable / zero-width program
        return base_prog

    def _emit(self, nfa, start, accept, prog_id, sub_base, subs=None):
        base = len(self.code)
        entry = [0] * nfa.count
        for st in range(nfa.count):
            entry[st] = len(self.code)
            self.code.append(None)
            edges = nfa.edges[st]
            if not edges:
                self.code[entry[st]] = (6, 0, 0, 0, 0)          # MATCH
            elif len(edges) == 1:
                kind, arg, tgt = edges[0]
                if kind == "byte":
                    self.code[entry[st]] = (1, 0, self.mask_id(arg), tgt, 0)
                elif kind == "eps":
                    self.code[entry[st]] = (3, 0, 0, tgt, 0)    # JMP
                elif kind == "assert":
                    self.code[entry[st]] = (4, ASSERT_IDS.get(arg, 0),
                                            0, tgt, 0)
                elif kind == "look":
                    kd, neg, sid, mx = arg
                    op_kind = (1 if kd == "la" else 3) + (1 if neg else 0)
                    self.code[entry[st]] = (5, op_kind, mx,
                                            sub_base + sid, tgt)
                elif kind == "lbsimple":
                    neg, w, m1, m2, m3, start_alt, need_start = arg
                    ids = [self.mask_id(m1), self.mask_id(m2), self.mask_id(m3)]
                    if any(x > 1023 for x in ids):
                        raise UnsupportedRule("lb-mask-id")
                    packed = (ids[0] << 20) | (ids[1] << 10) | ids[2]
                    flags = (1 if neg else 0) | (2 if start_alt else 0) \
                          | (4 if need_start else 0)
                    self.code[entry[st]] = (9, flags, w, packed, tgt)
                elif kind == "lbset":
                    neg, alts = arg
                    idx = self.add_lbset(alts)
                    self.code[entry[st]] = (10, 1 if neg else 0, idx, 0, tgt)
                elif kind == "xmlempty":
                    self.code[entry[st]] = (11, arg, 0, tgt, 0)
                elif kind == "save":
                    self.code[entry[st]] = (7, arg, 0, tgt, 0)
                elif kind == "backref":
                    slot, external = arg
                    self.code[entry[st]] = (8, slot,
                                            1 if external else 0, tgt, 0)
                else:
                    raise UnsupportedRule("edge-" + kind)
            elif len(edges) == 2 and all(k == "eps" for k, _a, _t in edges):
                t0 = edges[0][2]
                t1 = edges[1][2]
                self.code[entry[st]] = (2, 0, 0, t0, t1)        # SPLIT
            else:
                raise UnsupportedRule("state-edges")
        for pc in range(base, len(self.code)):
            op, arg, m, a, b = self.code[pc]
            if op in (1, 3, 4, 7, 8, 11):
                a = entry[a]
            elif op in (5, 9, 10):
                b = entry[b]
            elif op == 2:
                a = entry[a]
                b = entry[b]
            self.code[pc] = (op, arg, m, a, b)
        p = self.progs[prog_id]
        p.start = base
        p.len = len(self.code) - base
        p.accept = entry[accept]
        p.first = first_mask(nfa, start, subs)[0]
        p.min_len = min_consumed(self.code, p.start, p.len)
        if can_match_empty(self.code, p.start, p.len):
            p.simple_kind |= 0x80
        if prog_id >= sub_base:
            lm, nullable = last_mask(nfa, start, accept)
            if nullable:
                p.simple_kind |= 0x80
            if lm is not None:
                mval = 0
                for w in range(8):
                    mval |= lm[w] << (32 * w)
                p.last_mask_plus1 = self.mask_id(mval) + 1
            p.has_backref = 1 if any(
                k == "backref" for st in range(nfa.count)
                for k, _a, _t in nfa.edges[st]) else 0

    def add_rule(self, prog, push, kind, map_entries, flags, rules,
                 fence=None):
        off, n = self._add_capmap(map_entries)
        if self.progs[prog].ws_run:
            flags |= RULE_WS_RUN
        idx = len(rules)
        rules.append((prog, push, kind, flags, off, n, fence))
        return idx

    def capture_state(self, pats, ctx, root, depth, flags):
        key = ("cap", id(pats), ctx.scope, root.scope, ("inj", flags))
        try:
            sid = self.make_state(key, pats, ctx, root, depth + 1,
                                  flags=flags)
        except UnsupportedRule:
            self.skip_reasons["capture-state"] += 1
            return NO_SUB
        if sid < 0:
            return NO_SUB
        st = self.states[sid]
        if st is None:
            return sid           # recursive capture state still compiling
        if st["count"] == 0:
            return NO_SUB
        return sid

    def capture_entries(self, node, key, ctx, root, depth, flags):
        caps = node.get(key)
        return self.capture_map(caps, ctx, root, depth, flags)

    def capture_map(self, caps, ctx, root, depth, flags):
        out = {}
        if not isinstance(caps, dict):
            return out
        for k, v in caps.items():
            try:
                idx = int(k)
            except (TypeError, ValueError):
                continue
            if idx < 0 or not isinstance(v, dict):
                continue
            kind = capture_own_class(v)
            sub = NO_SUB
            pats = v.get("patterns")
            if isinstance(pats, list) and pats:
                cap_flags = self.advance_flags(
                    flags, scope_names(v.get("name"))
                    + scope_names(v.get("contentName")))
                sub = self.capture_state(pats, ctx, root, depth, cap_flags)
            if sub == NO_SUB:
                kind = capture_scope_class(v)
            if kind or sub != NO_SUB:
                out[idx] = (kind, sub)
        return out

    def add_match(self, node, ctx, root, depth, rules, flags):
        pattern = node["match"]
        parsed = self.parse(pattern)
        if parsed is None:
            self.skip_reasons["match-parse"] += 1
            return False
        ast, parser = parsed
        stats = collections.Counter()
        ast = tm.expand_subroutines(ast, parser.caps, SUB_DEPTH, stats)
        ast = newline_dot(tm.to_bytes(ast))
        refs = set()
        collect_backrefs(ast, refs)
        cap_flags = self.advance_flags(
            flags, scope_names(node.get("name")))
        cmap = {} if self.no_captures else \
            self.capture_entries(node, "captures", ctx, root, depth,
                                 cap_flags)
        if not cmap and not refs:
            desc = trie_of(ast)
            if desc is not None:
                tkey = ("t", pattern)
                prog = self.prog_cache.get(tkey)
                if prog is None:
                    try:
                        prog = self.emit_trie_program(desc, pattern)
                    except UnsupportedRule:
                        prog = None
                    if prog is not None:
                        self.prog_cache[tkey] = prog
                if prog is not None:
                    self.add_rule(prog, NOPUSH, best_scope_class(node), [],
                                  2, rules)
                    return True
        try:
            slots = plan_slots(set(cmap) | refs)
            key = ("m", pattern, tuple(sorted(slots.items())))
            prog = self.prog_cache.get(key)
            if prog is None:
                ast = transform(ast, slots, None, 0, False)
                prog = self.emit_program(ast, len(slots), "m:" + pattern,
                                         stats)
                self.prog_cache[key] = prog
        except UnsupportedRule as e:
            self.skip_reasons[str(e)] += 1
            self.skip_patterns[str(e) + " | " + pattern[:200]] += 1
            return False
        entries = cap_entries(cmap, slots)
        self.add_rule(prog, NOPUSH, best_scope_class(node), entries, 2, rules)
        for k, v in stats.items():
            self.approx[k] += v
        return True

    def add_begin(self, node, ctx, root, depth, rules, flags):
        if "end" not in node and "while" not in node:
            self.skip_reasons["begin-no-end"] += 1
            return False
        if depth > MAX_STATE_DEPTH:
            self.skip_reasons["state-depth"] += 1
            return False
        begin_flags = self.advance_flags(
            flags, scope_names(node.get("name")))
        body_flags = self.advance_flags(
            begin_flags, scope_names(node.get("contentName")))
        state_key = ("begin", id(node), root.scope, ("inj", body_flags))
        bkey = state_key
        if bkey in self.begin_cache:
            cached = self.begin_cache[bkey]
            if cached is None:
                return True          # begin/end still compiling
            if len(cached) == 2:     # ("fail", depth the build gave up at)
                if cached[1] is None or depth >= cached[1]:
                    return False
                del self.begin_cache[bkey]   # a shallower path may fit
            else:
                prog, state, kind, entries = cached
                if state is None:
                    state = self.state_cache.get(state_key)
                if state is not None:
                    self.add_rule(prog, state, kind, entries, 1, rules,
                                  self.fence_sig.get(id(node)))
                return True
        self.begin_cache[bkey] = None
        b_parsed = self.parse(node["begin"])
        if b_parsed is None:
            self.begin_cache.pop(bkey, None)
            self.skip_reasons["begin-parse"] += 1
            return False
        begin_ast, b_parser = b_parsed
        end_ast = None
        while_ast = None
        if "end" in node:
            e_parsed = self.parse(node["end"], external_ok=True)
            if e_parsed is None:
                self.begin_cache.pop(bkey, None)
                self.skip_reasons["end-parse"] += 1
                return False
            end_ast = e_parsed[0]
        if "while" in node:
            w_parsed = self.parse(node["while"], external_ok=True)
            if w_parsed is None:
                self.begin_cache.pop(bkey, None)
                self.skip_reasons["while-parse"] += 1
                return False
            while_ast = w_parsed[0]

        stats = collections.Counter()
        begin_ast = tm.expand_subroutines(begin_ast, b_parser.caps,
                                          SUB_DEPTH, stats)
        begin_ast = newline_dot(tm.to_bytes(begin_ast))
        begin_refs = set()
        collect_backrefs(begin_ast, begin_refs)
        end_refs = set()
        while_refs = set()
        if end_ast is not None:
            end_ast = newline_dot(tm.to_bytes(end_ast))
            collect_backrefs(end_ast, end_refs)
        if while_ast is not None:
            while_ast = newline_dot(tm.to_bytes(while_ast))
            collect_backrefs(while_ast, while_refs)

        if self.no_captures:
            bmap, emap, wmap = {}, {}, {}
        else:
            caps = node.get("captures")
            bmap = self.capture_map(node.get("beginCaptures", caps), ctx,
                                    root, depth, begin_flags)
            emap = self.capture_map(node.get("endCaptures", caps), ctx, root,
                                    depth, body_flags)
            wmap = self.capture_map(node.get("whileCaptures", caps), ctx,
                                    root, depth, body_flags)
        try:
            needed = set(bmap) | begin_refs | end_refs | while_refs
            bslots = plan_slots(needed)
            n = len(bslots)
            eslots = plan_slots(set(emap))
            wslots = plan_slots(set(wmap))
            if n + max(len(eslots), len(wslots)) > MAX_CAPS - 1:
                raise UnsupportedRule("caps-over-context")
        except UnsupportedRule as e:
            self.begin_cache.pop(bkey, None)
            self.skip_reasons[str(e)] += 1
            self.skip_patterns[str(e) + " | " +
                               str(node.get("begin", ""))[:200]] += 1
            return False

        try:
            begin_t = transform(begin_ast, bslots, None, 0, False)
            begin_prog = self.emit_program(begin_t, n,
                                           "b:" + str(node.get("begin", "")),
                                           stats)
            self.fence_sig[id(node)] = fence_signature(begin_t, bslots,
                                                       needed, begin_refs)
            if self.no_captures and not end_refs and not while_refs \
                    and begin_refs <= {2} \
                    and analyze_xml_no_content_begin(begin_t):
                bp = self.progs[begin_prog]
                bp.simple_kind = 6
                bp.simple_len = 0
                bp.simple_max = 0
                bp.simple_arg = 0
            elif not self.no_captures and not end_refs and not while_refs \
                    and begin_refs <= {2} \
                    and analyze_xml_no_content_begin(begin_t):
                info = tuple(bslots.get(g, 0xFF) for g in range(1, 6))
                info_id = self.xml_begin_cache.get(info)
                if info_id is None:
                    info_id = len(self.xml_begin_infos)
                    self.xml_begin_infos.append(info)
                    self.xml_begin_cache[info] = info_id
                bp = self.progs[begin_prog]
                bp.simple_kind = 7
                bp.simple_len = 0
                bp.simple_max = 0
                bp.simple_arg = info_id
            end_prog = -1
            if end_ast is not None:
                end_t = transform(end_ast, eslots, bslots, n, True)
                end_prog = self.emit_program(
                    end_t, n + len(eslots), "e:" + str(node.get("end", "")),
                    stats)
                xml_slot = analyze_xml_end(end_t)
                if xml_slot is not None:
                    p = self.progs[end_prog]
                    p.simple_kind = 5
                    p.simple_arg = xml_slot
                    p.simple_len = 0
                    p.simple_max = 1 if "(?i)" in str(node.get("end", "")) else 0
            while_prog = -1
            if while_ast is not None:
                while_t = transform(while_ast, wslots, bslots, n, True)
                while_prog = self.emit_program(
                    while_t, n + len(wslots),
                    "w:" + str(node.get("while", "")), stats)
            ext_refs = set()
            if end_ast is not None:
                collect_backrefs(end_t, ext_refs)
            if while_ast is not None:
                collect_backrefs(while_t, ext_refs)
            ext_mask = 0
            for slot in ext_refs:
                if slot > 63:
                    raise UnsupportedRule("ext-slot-%d" % slot)
                ext_mask |= 1 << slot
            if bin(ext_mask).count("1") > 8:
                raise UnsupportedRule("ext-slots")
        except UnsupportedRule as e:
            self.begin_cache.pop(bkey, None)
            self.skip_reasons[str(e)] += 1
            self.skip_patterns[str(e) + " | " +
                               str(node.get("begin", ""))[:200] +
                               " ... " + str(node.get("end", ""))[:120]] += 1
            return False

        eentries = cap_entries(emap, {o: n + s for o, s in eslots.items()})
        wentries = cap_entries(wmap, {o: n + s for o, s in wslots.items()})
        end_map_off, end_map_n = self._add_capmap(eentries)
        while_map_off, while_map_n = self._add_capmap(wentries)
        base_kind = content_class(node)
        end_kind = best_scope_class(node)
        end_last = 1 if node.get("applyEndPatternLast") else 0
        bentries = cap_entries(bmap, bslots)
        kind = best_scope_class(node)
        self.begin_cache[bkey] = (begin_prog, None, kind, bentries)
        state = self.make_state(
            state_key,
            node.get("patterns") or [], ctx, root, depth + 1,
            end_prog=end_prog, while_prog=while_prog,
            end_kind=end_kind, base_kind=base_kind,
            cap_base=n, end_map=(end_map_off, end_map_n),
            while_map=(while_map_off, while_map_n), end_last=end_last,
            ext_mask=ext_mask, flags=body_flags)
        if state < 0:
            self.begin_cache[bkey] = ("fail", depth)
            return False
        self.begin_cache[bkey] = (begin_prog, state, kind, bentries)
        if os.environ.get("R6_ADD") == str(state):
            print("ADD", state, "begin", repr(node.get("begin"))[:60],
                  "end", repr(node.get("end"))[:60],
                  "ctx", ctx.scope, "rules_len", len(rules))
        self.add_rule(begin_prog, state, kind, bentries, 1, rules,
                      self.fence_sig.get(id(node)))
        for k, v in stats.items():
            self.approx[k] += v
        return True

    def resolve_include(self, inc, ctx, root):
        if inc == "$self":
            return ctx, None, ctx.patterns
        if inc == "$base":
            return root, None, root.patterns
        if inc.startswith("#"):
            name = inc[1:]
            return ctx, name, ctx.repo.get(name)
        if "#" in inc:
            scope, frag = inc.split("#", 1)
            target = self.registry.get(scope)
            if target is None:
                self.external_missing[scope] += 1
                return None, None, None
            return target, frag, target.repo.get(frag)
        target = self.registry.get(inc)
        if target is None:
            self.external_missing[inc] += 1
            return None, None, None
        return target, None, target.patterns

    def add_patterns(self, patterns, ctx, root, rules, seen, stack, depth,
                     flags, include_depth=0):
        if include_depth > MAX_INCLUDE_DEPTH:
            self.skip_reasons["include-depth"] += 1
            return
        for item in patterns:
            if not isinstance(item, dict):
                continue
            if "include" in item:
                inc = item["include"]
                target, frag, payload = self.resolve_include(inc, ctx, root)
                if target is None:
                    continue
                self_key = (target.scope, frag)
                if self_key in seen:
                    continue
                seen.add(self_key)
                if payload is None:
                    self.skip_reasons["include-missing-" + str(inc)] += 1
                    continue
                self_inc = inc in ("$self", "$base")
                if frag is None and not self_inc and target.scope in stack:
                    self.stats["include-cycle"] += 1
                    continue
                new_stack = stack
                if frag is None and not self_inc:
                    new_stack = stack + (target.scope,)
                if isinstance(payload, dict) and "patterns" in payload and \
                        not any(k in payload for k in ("match", "begin")):
                    self.add_patterns(payload["patterns"], target, root,
                                      rules, seen, new_stack, depth, flags,
                                      include_depth + 1)
                elif isinstance(payload, list):
                    self.add_patterns(payload, target, root, rules, seen,
                                      new_stack, depth, flags,
                                      include_depth + 1)
                elif isinstance(payload, dict):
                    if "match" in payload:
                        self.add_match(payload, target, root, depth, rules,
                                       flags)
                    elif "begin" in payload:
                        self.add_begin(payload, target, root, depth, rules,
                                       flags)
                    elif "patterns" in payload:
                        self.add_patterns(payload["patterns"], target, root,
                                          rules, seen, new_stack, depth, flags,
                                          include_depth + 1)
                continue
            if "match" in item:
                self.add_match(item, ctx, root, depth, rules, flags)
                continue
            if "begin" in item:
                self.add_begin(item, ctx, root, depth, rules, flags)
                continue
            if "patterns" in item:
                self.add_patterns(item["patterns"], ctx, root, rules, seen,
                                  stack, depth, flags, include_depth + 1)
                continue
            # while-only entries are not contexts on their own
            if "while" in item:
                self.skip_reasons["while-alone"] += 1

    def compile_injections(self, injections):
        self.injections = []
        self.root_before = []
        self.root_after = []
        for selector, spec in injections.items():
            pats = spec.get("patterns") if isinstance(spec, dict) else None
            if not isinstance(pats, list):
                continue
            tokens = _SELECTOR_TOKEN.findall(selector)
            trigger = simple_selector_trigger(tokens)
            if trigger is not None:
                self.injections.append({
                    "selector": selector,
                    "patterns": pats,
                    "priority": -1 if "L:" in selector else 1,
                    "trigger": trigger,
                })
            else:
                target = (self.root_before if "L:" in selector
                          else self.root_after)
                target.append(pats)

    def init_flags(self, root_scope):
        return tuple(_scope_prefix_match(root_scope, inj["trigger"])
                     for inj in self.injections)

    def advance_flags(self, flags, scopes):
        if not self.injections:
            return ()
        out = []
        for inj, active in zip(self.injections, flags):
            local = any(_scope_prefix_match(scope, inj["trigger"])
                        for scope in scopes)
            out.append(active or local)
        return tuple(out)

    def matched_injections(self, flags):
        before = []
        after = []
        for inj, active in zip(self.injections, flags):
            if active:
                (before if inj["priority"] < 0 else after).append(
                    inj["patterns"])
        return before, after

    def make_state(self, key, patterns, ctx, root, depth, end_prog=-1,
                   while_prog=-1, end_kind=0, base_kind=0, cap_base=0,
                   end_map=(0, 0), while_map=(0, 0), end_last=0,
                   ext_mask=0, flags=()):
        cached = self.state_cache.get(key)
        if cached is not None:
            return cached
        if depth > MAX_STATE_DEPTH:
            self.skip_reasons["state-depth"] += 1
            return -1
        idx = len(self.states)
        self.state_cache[key] = idx
        self.states.append(None)
        rules = []
        base_ctx = ctx if key[0] == "root" else root
        stack = (ctx.scope,) if key[0] in ("root", "cap") else ()
        before, after = self.matched_injections(flags)
        if key[0] == "root":
            before = self.root_before + before
            after = after + self.root_after
        for pats in before:
            self.add_patterns(pats, root, root, rules, set(), stack, depth,
                              flags)
            self.stats["injections"] += 1
        self.add_patterns(patterns, ctx, base_ctx, rules, set(), stack, depth,
                          flags)
        for pats in after:
            self.add_patterns(pats, root, root, rules, set(), stack, depth,
                              flags)
            self.stats["injections"] += 1
        if os.environ.get("R6_STATE") == str(idx):
            print("STATE", idx, key, "ctx", ctx.scope, "root", root.scope,
                  "patterns", len(patterns), "count", len(rules),
                  "rules", [(x[2], x[3], x[1]) for x in rules[:12]])
        first = len(self.rules)
        self.build_fence_families(rules, first)
        self.rules.extend(rules)
        self.states[idx] = {
            "first": first, "count": len(rules),
            "end_prog": end_prog, "while_prog": while_prog,
            "end_kind": end_kind, "base_kind": base_kind,
            "cap_base": cap_base,
            "end_map": end_map, "while_map": while_map,
            "end_last": end_last, "ext_mask": ext_mask,
        }
        self.stats["states"] += 1
        return idx

    def build_fence_families(self, rules, base):
        i = 0
        n = len(rules)
        while i < n:
            if rules[i][6] is None:
                i += 1
                continue
            j = i + 1
            while j < n and rules[j][6] is not None:
                j += 1
            self.build_fence_family(rules, i, j, base)
            i = j

    def build_fence_family(self, rules, lo, hi, base):
        if hi - lo < 2:
            return
        sigs = [rules[k][6] for k in range(lo, hi)]
        sig = sigs[0]
        fixed = (sig["ws"], sig["fence"], sig["tail"], sig["tail_cls"],
                 sig["indent_slot"], sig["fence_slot"])
        unknown = 0xFFFF
        for k, s in enumerate(sigs):
            if (s["ws"], s["fence"], s["tail"], s["tail_cls"],
                    s["indent_slot"], s["fence_slot"]) != fixed:
                return
            if s["unknown"]:
                if unknown != 0xFFFF or k != hi - lo - 1:
                    return
                unknown = k
        keep = (1 << sig["indent_slot"]) | (1 << sig["fence_slot"])
        for k in range(lo, hi):
            push = rules[k][1]
            if push == NOPUSH:
                return
            st = self.states[push]
            if st is None or (st["ext_mask"] & ~keep):
                return
        words = []
        seen = set()
        specials = []
        special_seen = set()
        for k in range(lo, hi):
            off = k - lo
            s = rules[k][6]
            if s["unknown"]:
                continue
            for alt in s["aliases"]:
                if alt[0] == "lit":
                    if alt[1] in seen:
                        continue
                    seen.add(alt[1])
                    words.append((alt[1], off))
                else:
                    key = (off, alt[1], alt[2])
                    if key not in special_seen:
                        special_seen.add(key)
                        specials.append(key)
        tkey = (tuple(w for w, _o in words), tuple(o for _w, o in words))
        trie = self.fence_trie_cache.get(tkey)
        if trie is None:
            trie = len(self.tries)
            self.tries.append(Trie([w for w, _o in words],
                                   [o for _w, o in words]))
            self.fence_trie_cache[tkey] = trie
        skey = tuple(specials)
        spec = self.fence_special_cache.get(skey)
        if spec is None:
            spec = (len(self.fence_specials), len(specials))
            for (off, gate, need) in specials:
                self.fence_specials.append(
                    (off, self.str_id(gate), len(gate), need))
            self.fence_special_cache[skey] = spec
        fam = len(self.fence_families)
        p = ProgramInfo()
        p.kind = "fence"
        p.note = "f:%d" % (base + lo)
        p.simple_kind = 8
        p.simple_arg = fam
        p.first = _mask_words(sig["ws"] | (1 << sig["fence"][0][0])
                              | (1 << sig["fence"][1][0]))
        p.min_len = sig["min_fence"]
        p.has_caps = 1
        self.progs.append(p)
        prog = len(self.progs) - 1
        leader = rules[lo]
        self.fence_families.append({
            "rule_first": base + lo, "rule_count": hi - lo,
            "trie": trie, "special_first": spec[0],
            "special_count": spec[1], "unknown_off": unknown,
            "indent_slot": sig["indent_slot"],
            "fence_slot": sig["fence_slot"],
            "ws": self.mask_id(sig["ws"]), "tail": self.mask_id(sig["tail"]),
            "forbid": self.mask_id(tm.ALL_BYTES & ~sig["tail_cls"]),
            "orig_prog": leader[0],
            "fence_a": sig["fence"][0][0], "fence_b": sig["fence"][1][0],
            "min_fence": sig["min_fence"],
        })
        rules[lo] = (prog, leader[1], leader[2], leader[3], leader[4],
                     leader[5], None)

    def build_root(self, grammar, root=None):
        root = root or grammar
        self.compile_injections(grammar.injections)
        flags = self.init_flags(grammar.scope)
        key = ("root", grammar.scope, ("inj", flags))
        return self.make_state(key, grammar.patterns, grammar, root, 0,
                               flags=flags)

    def compute_state_masks(self):
        def or_first(dst, src):
            if not any(src):
                dst[:] = [0xFFFFFFFF] * 8
                return
            for w in range(8):
                dst[w] |= src[w]

        for s in self.states:
            sf = [0] * 8
            for ri in range(s["first"], s["first"] + s["count"]):
                prog = self.rules[ri][0]
                p = self.progs[prog]
                or_first(sf, p.first)
            stop = list(sf)
            if s["end_prog"] >= 0:
                or_first(stop, self.progs[s["end_prog"]].first)
            # `while` runs only at the line start, so it cannot begin a match
            # after the first byte; excluding it keeps the run skip effective.
            s["fmask"] = sf
            s["stopmask"] = stop

    def reachable(self, start):
        seen = set()
        q = [start]
        while q:
            si = q.pop()
            if si in seen:
                continue
            seen.add(si)
            s = self.states[si]
            for ri in range(s["first"], s["first"] + s["count"]):
                push = self.rules[ri][1]
                if push != NOPUSH and push not in seen:
                    q.append(push)
        return seen


# ── trie for the three huge literal alternations ──────────────────────────


def lit_seq(node):
    if isinstance(node, tm.Lit):
        return bytes([node.cp]) if node.cp < 0x100 else None
    if isinstance(node, tm.Cat):
        out = b""
        for x in node.items:
            b = lit_seq(x)
            if b is None:
                return None
            out += b
        return out
    if isinstance(node, (tm.Grp, tm.Cap)):
        return lit_seq(node.item)
    if isinstance(node, tm.Cls):
        if len(node.ranges) == 1 and node.ranges[0][0] == node.ranges[0][1]:
            return bytes([node.ranges[0][0]])
    return None


MAX_WORDS = 20000
MAX_WORD_LEN = 32


def enum_literals(node, depth=0):
    """Enumerate the finite byte language of a regex fragment.  Returns []
    when the fragment is not literal (asserts, backrefs, unbounded loops).
    Bounded by MAX_WORDS/MAX_WORD_LEN; truncated enumerations are reported
    by the caller through the word count."""
    if depth > 12:
        return []
    if isinstance(node, tm.Lit):
        return [bytes([node.cp])] if node.cp < 0x100 else []
    if isinstance(node, tm.Cls):
        out = []
        for lo, hi in node.ranges:
            if hi - lo > 32:
                return []
            for b in range(lo, hi + 1):
                out.append(bytes([b]))
                if len(out) > MAX_WORDS:
                    return out
        return out
    if isinstance(node, tm.Any):
        return []
    if isinstance(node, tm.Cat):
        out = [b""]
        for item in node.items:
            opts = enum_literals(item, depth + 1)
            if not opts:
                return []
            new = []
            for a in out:
                for b in opts:
                    if len(a) + len(b) <= MAX_WORD_LEN:
                        new.append(a + b)
                        if len(new) > MAX_WORDS:
                            return new
            out = new
        return out
    if isinstance(node, tm.Alt):
        out = []
        for item in node.items:
            out.extend(enum_literals(item, depth + 1))
            if len(out) > MAX_WORDS:
                return out
        return out
    if isinstance(node, (tm.Grp, tm.Cap)):
        return enum_literals(node.item, depth + 1)
    if isinstance(node, tm.Rep):
        if node.max is None:
            return []
        n = min(node.max, 8)
        opts = enum_literals(node.item, depth + 1)
        if not opts:
            return []
        out = []
        cur = [b""]
        for cnt in range(1, n + 1):
            new = []
            for a in cur:
                for b in opts:
                    if len(a) + len(b) <= MAX_WORD_LEN:
                        new.append(a + b)
                        if len(new) > MAX_WORDS:
                            return out + new
            cur = new
            if cnt >= node.min:
                out.extend(cur)
        return out
    return []


MAX_TRIE_WORDS = 20000
MAX_TRIE_WORD_LEN = 40


def _fold_cls_bytes(ranges, neg):
    """Enumerate a class for trie words.  A case-closed class (letters with
    both cases present) is collapsed to lower case and flagged as folded."""
    if neg:
        return None
    bs = set()
    for lo, hi in ranges:
        if hi - lo > 64 or hi > 0xFF:
            return None
        bs.update(range(lo, hi + 1))
    upper = {b for b in bs if 0x41 <= b <= 0x5A}
    lower = {b for b in bs if 0x61 <= b <= 0x7A}
    if upper or lower:
        if any(b + 32 not in bs for b in upper) or \
                any(b - 32 not in bs for b in lower):
            return [(bytes([b]), 2) for b in sorted(bs)]
        bs = {b + 32 if 0x41 <= b <= 0x5A else b for b in bs}
        return [(bytes([b]), 1) for b in sorted(bs)]
    return [(bytes([b]), 0) for b in sorted(bs)]


def enum_words_folded(node, depth=0):
    """Enumerate a literal alternation as trie words, preserving order.

    Returns a list of (bytes, kind) where kind is 0 (no letters), 1 (letters
    came from case-folded classes) or 2 (plain literals).  None if the node
    is not a finite literal language or the language is too large."""
    if depth > 12:
        return None
    if isinstance(node, (tm.Grp, tm.Cap)):
        return enum_words_folded(node.item, depth + 1)
    if isinstance(node, tm.Lit):
        if node.cp > 0xFF:
            return None
        kind = 2 if (0x41 <= node.cp <= 0x5A or 0x61 <= node.cp <= 0x7A) else 0
        return [(bytes([node.cp]), kind)]
    if isinstance(node, tm.Cls):
        return _fold_cls_bytes(node.ranges, node.neg)
    if isinstance(node, tm.Alt):
        out = []
        for item in node.items:
            r = enum_words_folded(item, depth + 1)
            if r is None:
                return None
            out.extend(r)
            if len(out) > MAX_TRIE_WORDS:
                return None
        return out
    if isinstance(node, tm.Cat):
        out = [(b"", 0)]
        for item in node.items:
            r = enum_words_folded(item, depth + 1)
            if r is None:
                return None
            new = []
            for a, ka in out:
                for b, kb in r:
                    if len(a) + len(b) > MAX_TRIE_WORD_LEN:
                        return None
                    kind = ka if ka else kb
                    if ka and kb and ka != kb:
                        return None
                    new.append((a + b, kind))
                    if len(new) > MAX_TRIE_WORDS:
                        return None
            out = new
        return out
    if isinstance(node, tm.Rep):
        if node.max is None or node.min != node.max or node.min < 1:
            return None
        cur = [(b"", 0)]
        for _ in range(node.min):
            r = enum_words_folded(node.item, depth + 1)
            if r is None:
                return None
            new = []
            for a, ka in cur:
                for b, kb in r:
                    if len(a) + len(b) > MAX_TRIE_WORD_LEN:
                        return None
                    kind = ka if ka else kb
                    if ka and kb and ka != kb:
                        return None
                    new.append((a + b, kind))
                    if len(new) > MAX_TRIE_WORDS:
                        return None
            cur = new
        return cur
    return None


def analyze_trie_tail(node):
    """Match `(?=eol|cls)` / `(?!cls)` lookaheads after a literal word."""
    if not isinstance(node, tm.Look) or node.kind != "la":
        return None
    item = _unwrap(node.item)
    eol = False
    mask = None

    def add(x):
        nonlocal eol, mask
        x = _unwrap(x)
        if isinstance(x, tm.Assert) and x.kind == "eol":
            eol = True
            return True
        if isinstance(x, tm.Cls) and not x.neg:
            m = tm.cls_mask(x.ranges, False)
            mask = m if mask is None else (mask | m)
            return True
        return False

    if isinstance(item, tm.Alt):
        if not all(add(x) for x in item.items):
            return None
    elif not add(item):
        return None
    if not eol and mask is None:
        return None
    return mask, eol


def trie_of(ast):
    """Recognize a rule whose consuming part is one large literal
    alternation.  Supported shapes:
      CSS: (?<!x)(words...)(?!class)
      BAT: (?<=^|class)(words...)(?=eol|class)
      PHP: (\\\\)?\\b(words...)\\b
    Returns a descriptor or None."""
    node = _unwrap(ast)
    if not isinstance(node, tm.Cat):
        return None
    items = [x for x in node.items
             if not (isinstance(x, tm.Cat) and not x.items)]
    i = 0
    lb = None
    if i < len(items):
        x = _unwrap(items[i])
        if isinstance(x, tm.Look) and x.kind == "lb":
            lb = x
            i += 1
    opt_bs = False
    if i < len(items):
        x = _unwrap(items[i])
        if isinstance(x, tm.Rep) and x.min == 0 and x.max == 1:
            inner = _unwrap(x.item)
            if isinstance(inner, tm.Lit) and inner.cp == 0x5C:
                opt_bs = True
                i += 1
    lead_wb = False
    if i < len(items):
        x = _unwrap(items[i])
        if isinstance(x, tm.Assert) and x.kind == "wordb":
            lead_wb = True
            i += 1
    if i >= len(items):
        return None
    alt = _unwrap(items[i])
    if not isinstance(alt, tm.Alt):
        return None
    i += 1
    tail_mask = None
    tail_eol = False
    tail_neg = False
    tail_wb = False
    if i < len(items):
        x = _unwrap(items[i])
        if isinstance(x, tm.Assert) and x.kind == "wordb":
            tail_wb = True
            i += 1
        elif isinstance(x, tm.Look) and x.kind == "la":
            t = analyze_trie_tail(x)
            if t is None:
                return None
            tail_mask, tail_eol = t
            tail_neg = x.neg
            i += 1
    if i != len(items):
        return None
    if tail_neg and (tail_eol or tail_mask is None):
        return None
    ew = enum_words_folded(alt)
    if ew is None or len(ew) < 16:
        return None
    kinds = {k for _w, k in ew}
    if 1 in kinds and 2 in kinds:
        return None
    icase = 1 in kinds
    words = []
    seen = set()
    for w, _k in ew:
        if w in seen:
            continue
        seen.add(w)
        words.append(w)
    if not words:
        return None
    return {
        "lb": lb,
        "words": words,
        "icase": icase,
        "opt_backslash": opt_bs,
        "lead_wb": lead_wb,
        "tail_wb": tail_wb,
        "tail_mask": tail_mask,
        "tail_eol": tail_eol,
        "tail_neg": tail_neg,
    }


def trie_first_mask(words, icase, opt_backslash):
    m = 0
    if opt_backslash:
        m |= tm.mask(0x5C, 0x5C)
    for w in words:
        if not w:
            continue
        b = w[0]
        m |= tm.mask(b, b)
        if icase and 0x61 <= b <= 0x7A:
            m |= tm.mask(b - 32, b - 32)
    if not m:
        return [0xFFFFFFFF] * 8
    return [(m >> (32 * i)) & 0xFFFFFFFF for i in range(8)]


class Trie:
    def __init__(self, words, payloads=None):
        self.nodes = [dict()]
        self.term = [0]
        for wi, w in enumerate(words):
            n = 0
            for b in w:
                ch = self.nodes[n].get(b)
                if ch is None:
                    ch = len(self.nodes)
                    self.nodes[n][b] = ch
                    self.nodes.append(dict())
                    self.term.append(0)
                n = ch
            self.term[n] = wi + 1
        if payloads is None:
            self.words = [(len(w), 0) for w in words]
        else:
            self.words = [(len(w), payloads[i])
                          for i, w in enumerate(words)]
        self.node_index = {}
        self.edges = []
        self.node_info = []
        for i in range(len(self.nodes)):
            self.node_index[i] = i
            edge_first = len(self.edges)
            for b in sorted(self.nodes[i]):
                self.edges.append((b, self.nodes[i][b]))
            self.node_info.append((edge_first, len(self.nodes[i]),
                                   self.term[i]))
        self.root = 0


# ── C emission ───────────────────────────────────────────────────────────

BANNER = "/* GENERATED by tools/gen_lex_vm.py — DO NOT EDIT. */"

# Blob image: fixed little-endian header, then field-packed arrays.
BLOB_MAGIC = 0x31584C42  # "BLX1"
BLOB_VERSION = 3
BLOB_FLAGS_LE = 1
BLOB_COUNT_ORDER = ("ins", "prog", "rule", "state", "capmap", "mask",
                    "str_data_len", "str_count", "lbset", "lbalt", "lbmask",
                    "trie", "trie_node", "trie_edge", "trie_word",
                    "trie_prog", "xml_begin", "fence_family", "fence_special")
BLOB_ARRAY_ORDER = ("ins", "progs", "rules", "states", "capmaps", "masks",
                    "str_data", "str_offs", "str_lens", "lbsets", "lbalts",
                    "lbmask_ids", "tries", "trie_nodes", "trie_edges",
                    "trie_words", "trie_progs", "xml_begin",
                    "fence_families", "fence_specials")
BLOB_HEADER_SIZE = 4 + 2 + 2 + 4 + 4 + 4 * len(BLOB_COUNT_ORDER) \
    + 4 * len(BLOB_ARRAY_ORDER)


def _mask_words(m):
    return [(m >> (32 * i)) & 0xFFFFFFFF for i in range(8)]


def _u8(out, v):
    out.append(int(v) & 0xFF)


def _u16(out, v):
    out += struct.pack("<H", int(v) & 0xFFFF)


def _u32(out, v):
    out += struct.pack("<I", int(v) & 0xFFFFFFFF)


def _u64(out, v):
    out += struct.pack("<Q", int(v) & 0xFFFFFFFFFFFFFFFF)


def _pack_ins(code):
    out = bytearray()
    for (op, arg, m, a, b) in code:
        _u8(out, op)
        _u8(out, arg)
        _u16(out, m)
        _u32(out, a)
        _u32(out, b)
    return bytes(out)


def _pack_progs(progs):
    out = bytearray()
    for p in progs:
        _u32(out, p.start)
        _u32(out, p.len)
        _u32(out, p.accept)
        for w in p.first:
            _u32(out, w)
        _u16(out, p.simple_len)
        _u16(out, p.simple_max)
        _u32(out, p.simple_arg)
        _u8(out, p.simple_kind)
        _u8(out, p.bol)
        _u8(out, p.has_caps)
        _u8(out, p.has_backref)
        _u16(out, p.cap_count)
        _u16(out, p.min_len)
        _u32(out, p.last_mask_plus1)
    return bytes(out)


def _pack_rules(rules):
    out = bytearray()
    for (prog, push, kind, flags, moff, mlen, _fence) in rules:
        _u32(out, prog)
        _u32(out, push)
        _u8(out, kind)
        _u8(out, flags)
        _u16(out, mlen)
        _u32(out, moff)
    return bytes(out)


def _pack_states(states):
    out = bytearray()
    for s in states:
        _u32(out, s["first"])
        _u32(out, s["count"])
        _u32(out, s["end_prog"])
        _u32(out, s["while_prog"])
        _u8(out, s["end_kind"])
        _u8(out, s["base_kind"])
        _u8(out, s["end_last"])
        _u8(out, 0)
        _u32(out, s["cap_base"])
        _u32(out, s["end_map"][0])
        _u16(out, s["end_map"][1])
        _u32(out, s["while_map"][0])
        _u16(out, s["while_map"][1])
        _u64(out, s["ext_mask"])
        for w in s["fmask"]:
            _u32(out, w)
        for w in s["stopmask"]:
            _u32(out, w)
    return bytes(out)


def _pack_capmaps(capmaps):
    out = bytearray()
    for (slot, kind, flags, sub) in capmaps:
        _u16(out, slot)
        _u8(out, kind)
        _u8(out, flags)
        _u16(out, sub)
    return bytes(out)


def _pack_masks(masks):
    out = bytearray()
    for m in masks:
        for w in _mask_words(m):
            _u32(out, w)
    return bytes(out)


def _pack_strings(strs):
    data = b"".join(strs)
    offs = bytearray()
    lens = bytearray()
    off = 0
    for s in strs:
        _u32(offs, off)
        _u16(lens, len(s))
        off += len(s)
    return data, bytes(offs), bytes(lens)


def _pack_lbsets(lbsets):
    out = bytearray()
    for (first, count, tail) in lbsets:
        _u32(out, first)
        _u16(out, count)
        _u16(out, tail)
    return bytes(out)


def _pack_lbalts(lbalts):
    out = bytearray()
    for (width, anchor, mask_first) in lbalts:
        _u8(out, width)
        _u8(out, anchor)
        _u16(out, 0)
        _u32(out, mask_first)
    return bytes(out)


def _pack_u16s(values):
    out = bytearray()
    for v in values:
        _u16(out, v)
    return bytes(out)


def _flatten_tries(tries):
    nodes = []
    edges = []
    words = []
    recs = []
    for t in tries:
        nf, ef, wf = len(nodes), len(edges), len(words)
        for (efirst, ecount, term) in t.node_info:
            nodes.append((efirst + ef, ecount, term))
        for (b, child) in t.edges:
            edges.append((b, child + nf))
        words.extend(t.words)
        recs.append((t.root, nf, len(t.node_info), ef, len(t.edges),
                     wf, len(t.words)))
    return recs, nodes, edges, words


def _pack_tries(recs):
    out = bytearray()
    for r in recs:
        for v in r:
            _u32(out, v)
    return bytes(out)


def _pack_trie_nodes(nodes):
    out = bytearray()
    for (efirst, ecount, term) in nodes:
        _u32(out, efirst)
        _u16(out, ecount)
        _u16(out, term)
    return bytes(out)


def _pack_trie_edges(edges):
    out = bytearray()
    for (b, child) in edges:
        _u8(out, b)
        out += b"\x00\x00\x00"
        _u32(out, child)
    return bytes(out)


def _pack_trie_words(words):
    out = bytearray()
    for (ln, payload) in words:
        _u16(out, ln)
        _u16(out, payload)
    return bytes(out)


def _pack_trie_progs(trie_progs):
    out = bytearray()
    for (trie, lbset, tail, flags) in trie_progs:
        _u32(out, trie)
        _u32(out, lbset)
        _u32(out, tail)
        _u8(out, flags)
        out += b"\x00\x00\x00"
    return bytes(out)


def _pack_xml_begin(infos):
    out = bytearray()
    for info in infos:
        for v in info:
            _u8(out, v)
        out += b"\x00\x00\x00"
    return bytes(out)


def _pack_fence_families(families):
    out = bytearray()
    for f in families:
        _u32(out, f["rule_first"])
        _u32(out, f["trie"])
        _u32(out, f["special_first"])
        _u32(out, f["orig_prog"])
        _u32(out, f["ws"])
        _u32(out, f["tail"])
        _u32(out, f["forbid"])
        _u16(out, f["rule_count"])
        _u16(out, f["special_count"])
        _u16(out, f["unknown_off"])
        _u8(out, f["indent_slot"])
        _u8(out, f["fence_slot"])
        _u8(out, f["fence_a"])
        _u8(out, f["fence_b"])
        _u8(out, f["min_fence"])
        out += b"\x00"
    return bytes(out)


def _pack_fence_specials(specials):
    out = bytearray()
    for (rule_off, gate, gate_len, need) in specials:
        _u32(out, gate)
        _u16(out, rule_off)
        _u8(out, gate_len)
        _u8(out, need)
    return bytes(out)


def pack_image(gb, root):
    str_data, str_offs, str_lens = _pack_strings(gb.strs)
    recs, nodes, edges, words = _flatten_tries(gb.tries)
    arrays = {
        "ins": _pack_ins(gb.code),
        "progs": _pack_progs(gb.progs),
        "rules": _pack_rules(gb.rules),
        "states": _pack_states(gb.states),
        "capmaps": _pack_capmaps(gb.capmaps),
        "masks": _pack_masks(gb.masks),
        "str_data": str_data,
        "str_offs": str_offs,
        "str_lens": str_lens,
        "lbsets": _pack_lbsets(gb.lbsets),
        "lbalts": _pack_lbalts(gb.lbalts),
        "lbmask_ids": _pack_u16s(gb.lbmask_ids),
        "tries": _pack_tries(recs),
        "trie_nodes": _pack_trie_nodes(nodes),
        "trie_edges": _pack_trie_edges(edges),
        "trie_words": _pack_trie_words(words),
        "trie_progs": _pack_trie_progs(gb.trie_progs),
        "xml_begin": _pack_xml_begin(gb.xml_begin_infos),
        "fence_families": _pack_fence_families(gb.fence_families),
        "fence_specials": _pack_fence_specials(gb.fence_specials),
    }
    counts = {
        "ins": len(gb.code),
        "prog": len(gb.progs),
        "rule": len(gb.rules),
        "state": len(gb.states),
        "capmap": len(gb.capmaps),
        "mask": len(gb.masks),
        "str_data_len": len(str_data),
        "str_count": len(gb.strs),
        "lbset": len(gb.lbsets),
        "lbalt": len(gb.lbalts),
        "lbmask": len(gb.lbmask_ids),
        "trie": len(recs),
        "trie_node": len(nodes),
        "trie_edge": len(edges),
        "trie_word": len(words),
        "trie_prog": len(gb.trie_progs),
        "xml_begin": len(gb.xml_begin_infos),
        "fence_family": len(gb.fence_families),
        "fence_special": len(gb.fence_specials),
    }

    offsets = {}
    pos = BLOB_HEADER_SIZE
    for name in BLOB_ARRAY_ORDER:
        data = arrays[name]
        if not data:
            offsets[name] = 0
            continue
        pos += (-pos) & 7
        offsets[name] = pos
        pos += len(data)

    image = bytearray(BLOB_HEADER_SIZE)
    for name in BLOB_ARRAY_ORDER:
        data = arrays[name]
        off = offsets[name]
        if not off:
            continue
        if len(image) < off:
            image += b"\x00" * (off - len(image))
        image += data
    struct.pack_into("<IHHII", image, 0, BLOB_MAGIC, BLOB_VERSION,
                     BLOB_FLAGS_LE, len(image), root)
    for i, name in enumerate(BLOB_COUNT_ORDER):
        struct.pack_into("<I", image, 16 + 4 * i, counts[name])
    for i, name in enumerate(BLOB_ARRAY_ORDER):
        struct.pack_into("<I", image,
                         16 + 4 * len(BLOB_COUNT_ORDER) + 4 * i,
                         offsets[name])
    return bytes(image)


def compress_blob(raw):
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(raw) + c.flush()


def render_blob_c(lang_id, blob, raw_size):
    out = [BANNER,
           '#include <stdint.h>',
           '#include "core/lex/brd_lex_vm_blob.h"',
           '',
           'static const unsigned char s_blob[] = {']
    for i in range(0, len(blob), 20):
        out.append("    " + " ".join(f"0x{b:02X}," for b in blob[i:i + 20]))
    out.append('};')
    out.append('')
    out.append(f'const BrdLexVmBlob brd_lex_vm_blob_{lang_id} = {{')
    out.append('    s_blob,')
    out.append('    (uint32_t)sizeof s_blob,')
    out.append(f'    {raw_size}u,')
    out.append('};')
    out.append('')
    return "\n".join(out)


def check_blob_file(path, raw):
    try:
        with open(path, encoding="utf-8", newline="\n") as f:
            text = f.read()
    except OSError:
        return False, "missing"
    m = re.search(r"static const unsigned char s_blob\[\] = \{(.*?)\n\};",
                  text, re.S)
    if not m:
        return False, "no s_blob array"
    comp = bytes(int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]{2})",
                                                m.group(1)))
    try:
        existing = zlib.decompress(comp, wbits=-15)
    except zlib.error as exc:
        return False, f"inflate failed: {exc}"
    if existing != raw:
        return False, (f"image mismatch: checked-in {len(existing)} B, "
                       f"fresh {len(raw)} B")
    m2 = re.search(r"\(uint32_t\)sizeof s_blob,\s*(\d+)u", text)
    if not m2 or int(m2.group(1)) != len(raw):
        return False, "descriptor raw_size mismatch"
    return True, f"{len(comp)} comp / {len(raw)} raw"


def build_one(registry, lang_id, grammar):
    gb = GrammarBuild(registry)
    root = gb.build_root(grammar)
    if root < 0:
        raise SystemExit(f"{lang_id}: root state failed")
    gb.compute_state_masks()
    return gb, root


def report_build(lang_id, gb):
    backrefs = sum(1 for op in gb.code if op[0] == 8)
    external = sum(1 for op in gb.code if op[0] == 8 and (op[2] & 1))
    ext_states = sum(1 for s in gb.states if s.get("ext_mask"))
    whole_caps = sum(1 for (_s, _k, f, _sub) in gb.capmaps
                     if f & WHOLE_MATCH)
    print(f"  states={len(gb.states)} rules={len(gb.rules)} "
          f"progs={len(gb.progs)} ins={len(gb.code)} "
          f"masks={len(gb.masks)} lb={len(gb.lbsets)} "
          f"tries={len(gb.tries)} "
          f"fence={len(gb.fence_families)}/"
          f"{sum(f['rule_count'] for f in gb.fence_families)}")
    print(f"  backrefs={backrefs} external={external} "
          f"ext_states={ext_states} whole_caps={whole_caps}")
    if gb.skip_reasons:
        print(f"  skip={dict(gb.skip_reasons)}")
    if gb.skip_patterns and os.environ.get("LEX_VM_DUMP_SKIP"):
        for key, cnt in gb.skip_patterns.most_common(40):
            print(f"  skip-pattern {cnt:4d} | {key}")
    if gb.external_missing:
        print(f"  external_missing={dict(gb.external_missing)}")
    if gb.approx:
        print(f"  approx={dict(gb.approx)}")


def main():
    args = sys.argv[1:]
    check = "--check" in args
    sel = None
    probe = None
    all_langs = "--all" in args
    if "--lang" in args:
        i = args.index("--lang")
        if i + 1 >= len(args):
            raise SystemExit("--lang needs an id")
        sel = args[i + 1]
    if all_langs and sel is not None:
        raise SystemExit("--all and --lang are mutually exclusive")
    if "--probe" in args:
        i = args.index("--probe")
        if i + 1 >= len(args):
            raise SystemExit("--probe needs an id")
        probe = args[i + 1]

    registry = Registry()
    registry.load_dir(GRAMMARS)

    if probe is not None:
        spec = PROBE_LANGS.get(probe)
        if spec is None:
            raise SystemExit(f"unknown probe language: {probe}")
        gdir, gfile, scope = spec
        grammar = registry.get(scope)
        if grammar is None:
            raise SystemExit(f"{probe}: grammar {scope} not found")
        gb, root = build_one(registry, probe, grammar)
        print(f"{probe}: probe only (not emitted)")
        report_build(probe, gb)
        return

    specs = []
    for lang_id, gdir, gfile, scope in LANGS:
        if sel is not None and sel != lang_id:
            continue
        grammar = registry.get(scope)
        if grammar is None:
            raise SystemExit(f"{lang_id}: grammar {scope} not found")
        specs.append((lang_id, grammar))
    if not specs:
        raise SystemExit(f"unknown language: {sel}")

    failed = False
    for lang_id, grammar in specs:
        gb, root = build_one(registry, lang_id, grammar)
        raw = pack_image(gb, root)
        blob = compress_blob(raw)
        path = os.path.join(OUT_DIR, f"brd_lex_vm_blob_{lang_id}.c")
        if check:
            ok, note = check_blob_file(path, raw)
            status = "up to date" if ok else "OUT OF DATE"
            print(f"{lang_id}: {status} ({note}) {path}")
            failed = failed or not ok
        else:
            text = render_blob_c(lang_id, blob, len(raw))
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            print(f"{lang_id}: wrote {path} "
                  f"({len(blob)} comp / {len(raw)} raw)")
        report_build(lang_id, gb)

    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
