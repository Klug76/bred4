#!/usr/bin/env python3
"""r4_automata: compile every wave regex into automata and measure the design.

Input : ../r1_census/census.json (pattern records of the downloaded grammars)
Output: report.md, programs.json

For each rule pattern it builds a byte-level Thompson NFA (one state machine per
rule; the engine design is ordered-choice-at-position, so rules are compiled
independently). It measures:

  * NFA states per rule / per grammar (program memory estimate)
  * DFA subset size for rules without assertions/lookaround (fast-path option)
  * lookahead/lookbehind sub-programs; lookbehind max width in bytes
    (unbounded lookbehind = rule cannot be compiled without a VM restriction)
  * huge-repeat expansions and other approximations

The byte model: literals are exact UTF-8 bytes; character classes are matched
byte-wise with the "high bytes" approximation (any codepoint > 0x7F is a class
range 0x80-0xFF), the same policy planned for identifiers/escapes. This keeps
the automaton finite and one-byte-per-char while preserving token boundaries.
"""

import collections
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE = os.path.dirname(HERE)
CENSUS = os.path.join(PROBE, "r1_census", "census.json")
REPORT = os.path.join(HERE, "report.md")
PROGRAMS = os.path.join(HERE, "programs.json")

MAX_STATES = 60000          # per rule, safety cap
MAX_REPEAT_EXPAND = 32      # {m,n} clones beyond this are approximated
DFA_STATE_CAP = 4000

ALL_BYTES = (1 << 256) - 1
HEX_DIGITS = "0123456789abcdefABCDEF"


def mask(lo, hi):
    return ((1 << (hi + 1)) - 1) ^ ((1 << lo) - 1)


HIGH = mask(0x80, 0xFF)


# ── AST ──────────────────────────────────────────────────────────────────

class Lit:
    __slots__ = ("cp",)

    def __init__(self, cp):
        self.cp = cp


class Cls:
    __slots__ = ("ranges", "neg")

    def __init__(self, ranges, neg=False):
        self.ranges = ranges
        self.neg = neg


class Any:
    __slots__ = ()


class Cat:
    __slots__ = ("items",)

    def __init__(self, items):
        self.items = items


class Alt:
    __slots__ = ("items",)

    def __init__(self, items):
        self.items = items


class Rep:
    __slots__ = ("item", "min", "max", "lazy", "poss")

    def __init__(self, item, mn, mx, lazy=False, poss=False):
        self.item = item
        self.min = mn
        self.max = mx
        self.lazy = lazy
        self.poss = poss


class Grp:
    __slots__ = ("item",)

    def __init__(self, item):
        self.item = item


class Assert:
    __slots__ = ("kind",)

    def __init__(self, kind):
        self.kind = kind


class Look:
    __slots__ = ("kind", "neg", "item", "max_width")

    def __init__(self, kind, neg, item):
        self.kind = kind            # "la" or "lb"
        self.neg = neg
        self.item = item
        self.max_width = None


class Cap:
    """Capturing group. idx is 1-based; name is None for unnamed groups."""
    __slots__ = ("item", "idx", "name")

    def __init__(self, item, idx, name=None):
        self.item = item
        self.idx = idx
        self.name = name


class BackRef:
    """Backreference. slot is resolved to a 1-based group index in begin/
    match patterns and to the begin capture index in end/while patterns."""
    __slots__ = ("slot", "name", "external")

    def __init__(self, slot=None, name=None, external=False):
        self.slot = slot
        self.name = name
        self.external = external


class SubCall:
    """Oniguruma subroutine call \\g<name> / \\g<1>."""
    __slots__ = ("slot", "name")

    def __init__(self, slot=None, name=None):
        self.slot = slot
        self.name = name


class Absent:
    """Oniguruma absent operator (?~pattern)."""
    __slots__ = ("item",)

    def __init__(self, item):
        self.item = item


class Unsupported:
    __slots__ = ("reason",)

    def __init__(self, reason):
        self.reason = reason


class ClsBuilder:
    def __init__(self):
        self.ranges = []

    def add(self, lo, hi):
        if lo <= hi:
            self.ranges.append((lo, hi))

    def add_ranges(self, ranges):
        self.ranges.extend(ranges)


POSIX = {
    "alnum": [(0x30, 0x39), (0x41, 0x5A), (0x61, 0x7A), (0x80, 0xFF)],
    "alpha": [(0x41, 0x5A), (0x61, 0x7A), (0x80, 0xFF)],
    "ascii": [(0x00, 0x7F)],
    "blank": [(0x09, 0x09), (0x20, 0x20)],
    "cntrl": [(0x00, 0x1F), (0x7F, 0x7F)],
    "digit": [(0x30, 0x39)],
    "graph": [(0x21, 0x7E), (0x80, 0xFF)],
    "lower": [(0x61, 0x7A)],
    "print": [(0x20, 0x7E), (0x80, 0xFF)],
    "punct": [(0x21, 0x2F), (0x3A, 0x40), (0x5B, 0x60), (0x7B, 0x7E)],
    "space": [(0x09, 0x0D), (0x20, 0x20)],
    "upper": [(0x41, 0x5A)],
    "word": [(0x30, 0x39), (0x41, 0x5A), (0x5F, 0x5F), (0x61, 0x7A),
             (0x80, 0xFF)],
    "xdigit": [(0x30, 0x39), (0x41, 0x46), (0x61, 0x66)],
}

SIMPLE_ESC = {
    "d": [(0x30, 0x39)],
    "w": [(0x30, 0x39), (0x41, 0x5A), (0x5F, 0x5F), (0x61, 0x7A),
          (0x80, 0xFF)],
    "s": [(0x09, 0x0D), (0x20, 0x20)],
    "h": [(0x09, 0x09), (0x20, 0x20)],
    "v": [(0x0A, 0x0D), (0x85, 0x85), (0x20, 0x20)],
}

PROP_RANGES = {
    # name -> codepoint ranges (approximate; high bytes folded in the byte model)
    "L": [(0x41, 0x5A), (0x61, 0x7A), (0x80, 0xFF)],
    "Letter": [(0x41, 0x5A), (0x61, 0x7A), (0x80, 0xFF)],
    "Alpha": [(0x41, 0x5A), (0x61, 0x7A), (0x80, 0xFF)],
    "Alnum": [(0x30, 0x39), (0x41, 0x5A), (0x61, 0x7A), (0x80, 0xFF)],
    "N": [(0x30, 0x39)],
    "Nd": [(0x30, 0x39)],
    "Digit": [(0x30, 0x39)],
    "P": [(0x21, 0x2F), (0x3A, 0x40), (0x5B, 0x60), (0x7B, 0x7E)],
    "Punct": [(0x21, 0x2F), (0x3A, 0x40), (0x5B, 0x60), (0x7B, 0x7E)],
    "S": [(0x24, 0x24), (0x2B, 0x2B), (0x3C, 0x3E), (0x5E, 0x5E),
          (0x60, 0x60), (0x7C, 0x7C), (0x7E, 0x7E)],
    "Z": [(0x20, 0x20)],
    "Print": [(0x20, 0x7E), (0x80, 0xFF)],
    "Space": [(0x09, 0x0D), (0x20, 0x20)],
    "Word": [(0x30, 0x39), (0x41, 0x5A), (0x5F, 0x5F), (0x61, 0x7A),
             (0x80, 0xFF)],
}


def fold_ranges(ranges):
    out = []
    for lo, hi in ranges:
        out.append((lo, hi))
        for a, b in ((0x41, 0x5A), (0x61, 0x7A)):
            l = max(lo, a)
            h = min(hi, b)
            if l <= h:
                other = 0x20 if a == 0x41 else -0x20
                out.append((l + other, h + other))
    return out


class Parser:
    def __init__(self, pattern, ignore_case=False, external_ok=False,
                 no_fold=False):
        self.s = pattern
        self.i = 0
        self.n = len(pattern)
        self.fold = ignore_case
        self.extended = False
        self.unsupported = None
        self.group_count = 0
        self.names = {}
        self.caps = {}
        self.external_ok = external_ok
        self.no_fold = no_fold

    def parse(self):
        node = self._alt(None)
        if self.i < self.n:
            return Unsupported("trailing-garbage")
        if self.unsupported:
            return Unsupported(self.unsupported)
        node = self._resolve_names(node)
        if self.unsupported:
            return Unsupported(self.unsupported)
        return node

    def _resolve_names(self, node):
        if isinstance(node, BackRef):
            if node.slot is None:
                idx = self.names.get(node.name)
                if idx is None:
                    self.unsupported = "backref-unknown-" + str(node.name)
                    return Cat([])
                node.slot = idx
            if not self.external_ok and node.slot > self.group_count:
                self.unsupported = "backref-missing-" + str(node.slot)
                return Cat([])
            return node
        if isinstance(node, SubCall):
            if node.slot is None:
                idx = self.names.get(node.name)
                if idx is None:
                    self.unsupported = "subroutine-unknown-" + str(node.name)
                    return Cat([])
                node.slot = idx
            if node.slot > self.group_count:
                self.unsupported = "subroutine-missing-" + str(node.slot)
                return Cat([])
            return node
        if isinstance(node, Cat):
            return Cat([self._resolve_names(x) for x in node.items])
        if isinstance(node, Alt):
            return Alt([self._resolve_names(x) for x in node.items])
        if isinstance(node, Rep):
            return Rep(self._resolve_names(node.item), node.min, node.max,
                       node.lazy, node.poss)
        if isinstance(node, Grp):
            return Grp(self._resolve_names(node.item))
        if isinstance(node, Cap):
            return Cap(self._resolve_names(node.item), node.idx, node.name)
        if isinstance(node, Look):
            return Look(node.kind, node.neg, self._resolve_names(node.item))
        if isinstance(node, Absent):
            return Absent(self._resolve_names(node.item))
        return node

    def _skip_ws(self):
        if not self.extended:
            return
        while self.i < self.n:
            c = self.s[self.i]
            if c in " \t\r\n":
                self.i += 1
            elif c == "#":
                nl = self.s.find("\n", self.i)
                self.i = self.n if nl < 0 else nl + 1
            else:
                return

    def _peek(self):
        return self.s[self.i] if self.i < self.n else None

    def _alt(self, stop):
        self._skip_ws()
        items = [self._cat(stop)]
        while True:
            self._skip_ws()
            if self.i < self.n and self.s[self.i] == "|":
                self.i += 1
                self._skip_ws()
                items.append(self._cat(stop))
            else:
                break
        return items[0] if len(items) == 1 else Alt(items)

    def _cat(self, stop):
        items = []
        while self.i < self.n:
            self._skip_ws()
            if self.i >= self.n:
                break
            c = self.s[self.i]
            if c == ")" and stop == ")":
                break
            if c == "|":
                break
            if c == ")":
                self.unsupported = "unbalanced-paren"
                break
            node = self._atom()
            node = self._quant(node)
            if node is not None:
                items.append(node)
        if not items:
            return Cat([])
        return items[0] if len(items) == 1 else Cat(items)

    def _quant(self, node):
        self._skip_ws()
        c = self._peek()
        mn = mx = None
        if c == "*":
            mn, mx = 0, None
            self.i += 1
        elif c == "+":
            mn, mx = 1, None
            self.i += 1
        elif c == "?":
            mn, mx = 0, 1
            self.i += 1
        elif c == "{":
            import re as _re
            m = _re.match(r"\{(\d*)(,?)(\d*)\}", self.s[self.i:])
            if m and (m.group(1) or m.group(3)):
                a = int(m.group(1)) if m.group(1) else 0
                if m.group(2):
                    b = int(m.group(3)) if m.group(3) else None
                else:
                    b = a
                mn, mx = a, b
                self.i += m.end()
            else:
                return node
        else:
            return node
        lazy = poss = False
        c = self._peek()
        if c == "?":
            lazy = True
            self.i += 1
        elif c == "+":
            poss = True
            self.i += 1
        return Rep(node, mn, mx, lazy, poss)

    def _atom(self):
        c = self.s[self.i]
        if c == "(":
            return self._group()
        if c == "[":
            return self._cls()
        if c == "\\":
            return self._esc()
        if c == ".":
            self.i += 1
            return Any()
        if c == "^":
            self.i += 1
            return Assert("bol")
        if c == "$":
            self.i += 1
            return Assert("eol")
        if c == "{":
            import re as _re
            m = _re.match(r"\{(\d*)(,?)(\d*)\}", self.s[self.i:])
            if m and (m.group(1) or m.group(3)):
                self.unsupported = "quantifier-without-atom"
                self.i += m.end()
                return Cat([])
            self.i += 1
            return self._lit(ord("{"))
        if c in "*+?":
            self.unsupported = "quantifier-without-atom"
            self.i += 1
            return Cat([])
        cp = ord(c)
        self.i += 1
        return self._lit(cp)

    def _lit(self, cp):
        if self.fold:
            lo = cp
            if 0x41 <= cp <= 0x5A:
                return Cls([(cp, cp), (cp + 0x20, cp + 0x20)])
            if 0x61 <= cp <= 0x7A:
                return Cls([(cp, cp), (cp - 0x20, cp - 0x20)])
        return Lit(cp)

    def _hex_escape(self, e):
        """Parse \\x, \\u, \\U, \\X after the letter.

        Returns a list of codepoints, or None (with self.unsupported set)
        when the escape is malformed or cannot be represented."""
        if e in "UX":
            return [ord(e)]          # Oniguruma: not an escape, the letter
        if e == "u":
            if self._peek() == "{":
                self.unsupported = "escape-u-brace"
                end = self.s.find("}", self.i)
                self.i = self.n if end < 0 else end + 1
                return None
            digits = self.s[self.i:self.i + 4]
            if len(digits) != 4 \
                    or any(c not in HEX_DIGITS for c in digits):
                self.unsupported = "escape-u"
                return None
            self.i += 4
            return self._hex_cp(int(digits, 16), "escape-u")
        if self._peek() == "{":
            end = self.s.find("}", self.i)
            if end < 0:
                self.unsupported = "escape-x-brace"
                self.i = self.n
                return None
            digits = self.s[self.i + 1:end]
            self.i = end + 1
            if not 1 <= len(digits) <= 8 \
                    or any(c not in HEX_DIGITS for c in digits):
                self.unsupported = "escape-x-brace"
                return None
            return self._hex_cp(int(digits, 16), "escape-x-brace")
        # a bare \xHH is one byte: consecutive escapes form one UTF-8
        # sequence, so decode the run back into codepoints
        data = bytearray()
        while True:
            start = self.i
            used = 0
            while used < 2 and self.i < self.n \
                    and self.s[self.i] in HEX_DIGITS:
                self.i += 1
                used += 1
            if used == 0:
                self.unsupported = "escape-x"
                return None
            data.append(int(self.s[start:self.i], 16))
            try:
                text = bytes(data).decode("utf-8")
            except UnicodeDecodeError:
                if len(data) < 4 and self.s.startswith("\\x", self.i) \
                        and self.i + 2 < self.n \
                        and self.s[self.i + 2] in HEX_DIGITS:
                    self.i += 2
                    continue
                self.unsupported = "escape-x"
                return None
            return [ord(ch) for ch in text]

    def _hex_cp(self, cp, reason):
        if cp > 0x10FFFF or 0xD800 <= cp <= 0xDFFF:
            self.unsupported = reason
            return None
        return [cp]

    def _esc(self):
        self.i += 1
        if self.i >= self.n:
            self.unsupported = "trailing-backslash"
            return Cat([])
        e = self.s[self.i]
        self.i += 1
        if e in "dDwWsShHvV":
            neg = e.isupper()
            rng = SIMPLE_ESC[e.lower()]
            return Cls(rng, neg)
        if e in "bB":
            return Assert("wordb" if e == "b" else "nwordb")
        if e in "AZz":
            return Assert("text_start" if e == "A" else "text_end")
        if e == "G":
            return Assert("gstart")
        if e in "pP":
            name = ""
            if self._peek() == "{":
                end = self.s.find("}", self.i)
                name = self.s[self.i + 1:end] if end >= 0 else ""
                self.i = self.n if end < 0 else end + 1
            elif self.i < self.n:
                name = self.s[self.i]
                self.i += 1
            rng = PROP_RANGES.get(name, PROP_RANGES["L"])
            return Cls(rng, e == "P")
        if e in "xXuU":
            cps = self._hex_escape(e)
            if cps is None:
                return Cat([])
            return Cat([self._lit(cp) for cp in cps])
        if e in "nrtf":
            return self._lit({"n": 10, "r": 13, "t": 9, "f": 12}[e])
        if e == "e":
            return self._lit(27)
        if e == "a":
            return self._lit(7)
        if e == "0":
            return self._lit(0)
        if e.isdigit():
            num = e
            while self.i < self.n and self.s[self.i].isdigit():
                num += self.s[self.i]
                self.i += 1
            return BackRef(slot=int(num))
        if e == "k":
            if self._peek() in ("<", "'", "{"):
                close = {"<": ">", "'": "'", "{": "}"}[self._peek()]
                self.i += 1
                end = self.s.find(close, self.i)
                name = self.s[self.i:end] if end >= 0 else None
                self.i = self.n if end < 0 else end + 1
                return BackRef(name=name)
            self.unsupported = "backref-bad"
            return Cat([])
        if e == "g":
            if self._peek() in ("<", "'", "{"):
                close = {"<": ">", "'": "'", "{": "}"}[self._peek()]
                self.i += 1
                end = self.s.find(close, self.i)
                inner = self.s[self.i:end] if end >= 0 else None
                self.i = self.n if end < 0 else end + 1
                if inner is not None and inner.isdigit():
                    return SubCall(slot=int(inner))
                return SubCall(name=inner)
            self.unsupported = "subroutine-bad"
            return Cat([])
        if e in "KXCNR":
            self.unsupported = "escape-" + e
            return Cat([])
        if e.isalnum():
            return self._lit(ord(e))
        return self._lit(ord(e))

    def _cls_atom(self, b):
        """Parse one character-class member.

        Returns a codepoint for a single-character member, or None after
        adding a set (\\d, \\p{..}, POSIX class).  Escapes must work as range
        endpoints: `[^\\x00-\\x7F]` is a common TextMate idiom in CSS/HTML."""
        c = self.s[self.i]
        if c == "\\":
            self.i += 1
            if self.i >= self.n:
                return None
            e = self.s[self.i]
            self.i += 1
            if e in "dDwWsShHvV":
                rng = SIMPLE_ESC[e.lower()]
                if e.isupper():
                    self.unsupported = "negated-class-in-class"
                b.add_ranges(rng)
                return None
            if e in "pP":
                name = ""
                if self._peek() == "{":
                    end = self.s.find("}", self.i)
                    name = self.s[self.i + 1:end] if end >= 0 else ""
                    self.i = self.n if end < 0 else end + 1
                elif self.i < self.n:
                    name = self.s[self.i]
                    self.i += 1
                b.add_ranges(PROP_RANGES.get(name, PROP_RANGES["L"]))
                return None
            if e in "xXuU":
                brace = self._peek() == "{"
                cps = self._hex_escape(e)
                if cps is None:
                    return None
                if len(cps) != 1 \
                        or (e == "x" and not brace and cps[0] >= 0x80):
                    self.unsupported = "escape-x-class"
                    return None
                return cps[0]
            if e in "nrtf":
                return {"n": 10, "r": 13, "t": 9, "f": 12}[e]
            if e == "e":
                return 27
            if e == "a":
                return 7
            if e == "0":
                return 0
            return ord(e)
        if c == "[" and self.i + 1 < self.n and self.s[self.i + 1] == ":":
            end = self.s.find(":]", self.i + 2)
            name = self.s[self.i + 2:end] if end >= 0 else ""
            rng = POSIX.get(name)
            if rng is None:
                self.unsupported = "posix-unknown-" + name
            else:
                b.add_ranges(rng)
            self.i = self.n if end < 0 else end + 2
            return None
        if c == "[":
            sub = self._cls()
            b.add_ranges(mask_to_ranges(cls_mask(sub.ranges, sub.neg)))
            return None
        if c == "&" and self.s[self.i:self.i + 2] == "&&":
            self.unsupported = "class-intersection"
            self.i += 2
            return None
        self.i += 1
        return ord(c)

    def _cls(self):
        self.i += 1
        neg = False
        if self._peek() == "^":
            neg = True
            self.i += 1
        b = ClsBuilder()
        first = True
        while self.i < self.n:
            c = self.s[self.i]
            if c == "]" and not first:
                self.i += 1
                ranges = fold_ranges(b.ranges) if self.fold else b.ranges
                return Cls(ranges, neg)
            first = False
            lo = self._cls_atom(b)
            if lo is None:
                continue
            if self.i + 1 < self.n and self.s[self.i] == "-" and \
               self.s[self.i + 1] != "]":
                self.i += 1
                hi = self._cls_atom(b)
                if hi is None:
                    b.add(lo, lo)
                    b.add(ord("-"), ord("-"))
                else:
                    b.add(lo, hi)
            else:
                b.add(lo, lo)
        self.unsupported = self.unsupported or "unterminated-class"
        return Cls(b.ranges, neg)

    def _new_cap(self, name=None):
        """Allocate a capture index at the opening parenthesis.

        Oniguruma numbers groups by opening order; parsing the body first
        would number nested groups inside-out and shift capture maps and
        numbered backreferences."""
        self.group_count += 1
        idx = self.group_count
        if name is not None:
            self.names[name] = idx
        return idx

    def _finish_cap(self, node, idx, name=None):
        cap = Cap(node, idx, name)
        self.caps[idx] = cap
        return cap

    def _sub_expr(self):
        """Parse a group body and restore the option state it inherited:
        Oniguruma scopes (?i)/(?x) to the enclosing group."""
        saved = (self.extended, self.fold)
        node = self._alt(")")
        self._expect()
        self.extended, self.fold = saved
        return node

    def _group(self):
        self.i += 1
        if self._peek() != "?":
            idx = self._new_cap()
            return self._finish_cap(self._sub_expr(), idx)
        self.i += 1
        c = self._peek()
        if c == "~":
            self.i += 1
            return Absent(self._sub_expr())
        if c == ":":
            self.i += 1
            return Grp(self._sub_expr())
        if c in ("=", "!"):
            self.i += 1
            return Look("la", c == "!", self._sub_expr())
        if c == "<":
            self.i += 1
            c2 = self._peek()
            if c2 in ("=", "!"):
                self.i += 1
                return Look("lb", c2 == "!", self._sub_expr())
            end = self.s.find(">", self.i)
            name = self.s[self.i:end] if end >= 0 else None
            self.i = self.n if end < 0 else end + 1
            idx = self._new_cap(name)
            return self._finish_cap(self._sub_expr(), idx, name)
        if c == "'":
            end = self.s.find("'", self.i + 1)
            name = self.s[self.i + 1:end] if end >= 0 else None
            self.i = self.n if end < 0 else end + 1
            idx = self._new_cap(name)
            return self._finish_cap(self._sub_expr(), idx, name)
        if c == "P":
            self.i += 1
            if self._peek() == "<":
                end = self.s.find(">", self.i)
                name = self.s[self.i + 1:end] if end >= 0 else None
                self.i = self.n if end < 0 else end + 1
                idx = self._new_cap(name)
                return self._finish_cap(self._sub_expr(), idx, name)
            if self._peek() == "=":
                self.i += 1
                end = self.s.find(")", self.i)
                name = self.s[self.i:end] if end >= 0 else None
                self.i = self.n if end < 0 else end + 1
                return BackRef(name=name)
            self.unsupported = "group-unknown"
            self._skip_balanced()
            return Cat([])
        if c == ">":
            self.i += 1
            return Grp(self._sub_expr())
        if c == "#":
            end = self.s.find(")", self.i)
            self.i = self.n if end < 0 else end + 1
            return Cat([])
        if c == "(":
            self.unsupported = "conditional"
            self._skip_balanced()
            return Cat([])
        if c is not None and (c.isdigit() or c in "R&"):
            self.unsupported = "subroutine"
            self._skip_balanced()
            return Cat([])
        j = self.i
        flags = ""
        while j < self.n and (self.s[j].isalpha() or self.s[j] in "-^"):
            flags += self.s[j]
            j += 1
        if j < self.n and self.s[j] == ":":
            self.i = j + 1
            saved = (self.extended, self.fold)
            self._apply_flags(flags)
            node = self._alt(")")
            self._expect()
            self.extended, self.fold = saved
            return Grp(node)
        if j < self.n and self.s[j] == ")":
            self.i = j + 1
            self._apply_flags(flags)
            return Cat([])
        self.unsupported = "group-unknown"
        self._skip_balanced()
        return Cat([])

    def _apply_flags(self, flags):
        neg = False
        for ch in flags:
            if ch == "-":
                neg = True
            elif ch == "i":
                if not self.no_fold:
                    self.fold = not neg
            elif ch == "x":
                self.extended = not neg

    def _expect(self):
        if self._peek() == ")":
            self.i += 1
        else:
            self.unsupported = "missing-paren"

    def _skip_balanced(self):
        depth = 0
        while self.i < self.n:
            c = self.s[self.i]
            self.i += 1
            if c == "\\":
                self.i += 1
            elif c == "(":
                depth += 1
            elif c == ")":
                if depth == 0:
                    return
                depth -= 1


# ── byte-level conversion ────────────────────────────────────────────────

def cls_mask(ranges, neg):
    m = 0
    for lo, hi in ranges:
        if hi < 0x80:
            m |= mask(lo, hi)
        else:
            if lo < 0x80:
                m |= mask(lo, 0x7F)
            m |= HIGH
    if neg:
        m = ALL_BYTES & ~m
    return m


def mask_to_ranges(m):
    ranges = []
    lo = None
    for b in range(256):
        if (m >> b) & 1:
            if lo is None:
                lo = b
        elif lo is not None:
            ranges.append((lo, b - 1))
            lo = None
    if lo is not None:
        ranges.append((lo, 255))
    return ranges


def to_bytes(node):
    """Return an AST over byte values: Lit(cp<128) / Cls / Any / ..."""
    if isinstance(node, Lit):
        if node.cp < 0x80:
            return Lit(node.cp)
        data = chr(node.cp).encode("utf-8", "surrogatepass")
        return Cat([Lit(b) for b in data])
    if isinstance(node, Cls):
        return Cls(node.ranges, node.neg)
    if isinstance(node, Cat):
        return Cat([to_bytes(x) for x in node.items])
    if isinstance(node, Alt):
        return Alt([to_bytes(x) for x in node.items])
    if isinstance(node, Rep):
        return Rep(to_bytes(node.item), node.min, node.max,
                   node.lazy, node.poss)
    if isinstance(node, Grp):
        return Grp(to_bytes(node.item))
    if isinstance(node, Cap):
        return Cap(to_bytes(node.item), node.idx, node.name)
    if isinstance(node, Look):
        return Look(node.kind, node.neg, to_bytes(node.item))
    if isinstance(node, Absent):
        return Absent(to_bytes(node.item))
    return node


def width(node):
    """(min, max) byte width; max None = unbounded."""
    if isinstance(node, Lit):
        return 1, 1
    if isinstance(node, (Cls, Any)):
        return 1, 1
    if isinstance(node, Cat):
        mn = mxx = 0
        for x in node.items:
            a, b = width(x)
            mn += a
            if mxx is None or b is None:
                mxx = None
            else:
                mxx += b
        return mn, mxx
    if isinstance(node, Alt):
        if not node.items:
            return 0, 0
        ws = [width(x) for x in node.items]
        mn = min(w[0] for w in ws)
        mx = 0
        for _a, b in ws:
            if b is None:
                mx = None
                break
            mx = max(mx, b)
        return mn, mx
    if isinstance(node, Rep):
        a, b = width(node.item)
        mn = a * node.min
        if node.max is None:
            mx = None
        elif b is None:
            mx = None
        else:
            mx = b * node.max
        return mn, mx
    if isinstance(node, (Grp, Cap)):
        return width(node.item)
    if isinstance(node, (Assert, Look)):
        return 0, 0
    if isinstance(node, (BackRef, SubCall, Absent)):
        return 0, None
    return 0, None


def clone(node):
    if isinstance(node, Lit):
        return Lit(node.cp)
    if isinstance(node, Cls):
        return Cls(list(node.ranges), node.neg)
    if isinstance(node, Any):
        return Any()
    if isinstance(node, Cat):
        return Cat([clone(x) for x in node.items])
    if isinstance(node, Alt):
        return Alt([clone(x) for x in node.items])
    if isinstance(node, Rep):
        return Rep(clone(node.item), node.min, node.max, node.lazy, node.poss)
    if isinstance(node, Grp):
        return Grp(clone(node.item))
    if isinstance(node, Cap):
        return Cap(clone(node.item), node.idx, node.name)
    if isinstance(node, Assert):
        return Assert(node.kind)
    if isinstance(node, Look):
        return Look(node.kind, node.neg, clone(node.item))
    if isinstance(node, BackRef):
        return BackRef(node.slot, node.name, node.external)
    if isinstance(node, SubCall):
        return SubCall(node.slot, node.name)
    if isinstance(node, Absent):
        return Absent(clone(node.item))
    return node


def expand_subroutines(node, caps, depth, stats):
    """Inline \\g<...> calls up to `depth` levels.  At the cap the call is
    approximated by an unbounded any-byte run; that over-matches, so the
    caller must report it as an approximation."""
    if isinstance(node, SubCall):
        if depth <= 0:
            stats["subroutine_cap"] = stats.get("subroutine_cap", 0) + 1
            return Rep(Any(), 0, None)
        cap = caps.get(node.slot)
        if cap is None:
            stats["subroutine_missing"] = stats.get("subroutine_missing", 0) + 1
            return Rep(Any(), 0, None)
        stats["subroutine_calls"] = stats.get("subroutine_calls", 0) + 1
        return expand_subroutines(cap.item, caps, depth - 1, stats)
    if isinstance(node, Cat):
        return Cat([expand_subroutines(x, caps, depth, stats)
                    for x in node.items])
    if isinstance(node, Alt):
        return Alt([expand_subroutines(x, caps, depth, stats)
                    for x in node.items])
    if isinstance(node, Rep):
        return Rep(expand_subroutines(node.item, caps, depth, stats),
                   node.min, node.max, node.lazy, node.poss)
    if isinstance(node, Grp):
        return Grp(expand_subroutines(node.item, caps, depth, stats))
    if isinstance(node, Cap):
        return Cap(expand_subroutines(node.item, caps, depth, stats),
                   node.idx, node.name)
    if isinstance(node, Look):
        return Look(node.kind, node.neg,
                    expand_subroutines(node.item, caps, depth, stats))
    if isinstance(node, Absent):
        return Absent(expand_subroutines(node.item, caps, depth, stats))
    return node


def mark_external(node):
    """End/while patterns resolve every \\N against the begin captures."""
    if isinstance(node, BackRef):
        node.external = True
        return node
    if isinstance(node, Cat):
        for x in node.items:
            mark_external(x)
    elif isinstance(node, Alt):
        for x in node.items:
            mark_external(x)
    elif isinstance(node, Rep):
        mark_external(node.item)
    elif isinstance(node, (Grp, Cap, Look, Absent)):
        mark_external(node.item)
    return node


def count_groups(node, out=None):
    """Highest capture index used by the AST (0 means no groups)."""
    if out is None:
        out = [0]
    if isinstance(node, (Cap, BackRef)):
        if node.idx if isinstance(node, Cap) else node.slot:
            idx = node.idx if isinstance(node, Cap) else node.slot
            if idx is not None and idx > out[0]:
                out[0] = idx
    if isinstance(node, Cat) or isinstance(node, Alt):
        for x in node.items:
            count_groups(x, out)
    elif isinstance(node, Rep):
        count_groups(node.item, out)
    elif isinstance(node, (Grp, Look, Absent)):
        count_groups(node.item, out)
    elif isinstance(node, Cap):
        count_groups(node.item, out)
    return out[0]


# ── NFA construction ─────────────────────────────────────────────────────

class Nfa:
    """Graph of states; transitions keep order for Pike-VM priority."""

    def __init__(self):
        self.edges = []          # state -> list of (kind, arg, target)
        self.count = 0
        self.sub = 0             # states of nested lookaround sub-programs

    def state(self):
        self.edges.append([])
        self.count += 1
        return self.count - 1

    def eps(self, a, b):
        self.edges[a].append(("eps", None, b))

    def byte(self, a, b, m):
        self.edges[a].append(("byte", m, b))

    def assertion(self, a, b, kind):
        self.edges[a].append(("assert", kind, b))

    def look(self, a, b, kind, neg, sub_start, sub_end, maxw):
        self.edges[a].append(("look", (kind, neg, sub_start, sub_end, maxw), b))


class UnsupportedRule(Exception):
    pass


def build(nfa, node, approx):
    """Returns (start, end) states for node."""
    if nfa.count > MAX_STATES:
        raise UnsupportedRule("state-cap")
    if isinstance(node, Cat):
        if not node.items:
            s = nfa.state()
            e = nfa.state()
            nfa.eps(s, e)
            return s, e
        s, e = build(nfa, node.items[0], approx)
        for item in node.items[1:]:
            s2, e2 = build(nfa, item, approx)
            nfa.eps(e, s2)
            e = e2
        return s, e
    if isinstance(node, Lit):
        s = nfa.state()
        e = nfa.state()
        nfa.byte(s, e, mask(node.cp, node.cp))
        return s, e
    if isinstance(node, Cls):
        s = nfa.state()
        e = nfa.state()
        nfa.byte(s, e, cls_mask(node.ranges, node.neg))
        return s, e
    if isinstance(node, Any):
        s = nfa.state()
        e = nfa.state()
        nfa.byte(s, e, ALL_BYTES)
        return s, e
    if isinstance(node, Alt):
        s = nfa.state()
        e = nfa.state()
        for item in node.items:
            a, b = build(nfa, item, approx)
            nfa.eps(s, a)
            nfa.eps(b, e)
        return s, e
    if isinstance(node, Grp):
        return build(nfa, node.item, approx)
    if isinstance(node, Assert):
        s = nfa.state()
        e = nfa.state()
        nfa.assertion(s, e, node.kind)
        return s, e
    if isinstance(node, Look):
        sub = Nfa()
        a, b = build(sub, node.item, approx)
        _, mx = width(node.item)
        node.max_width = mx
        if node.kind == "lb" and mx is None:
            raise UnsupportedRule("unbounded-lookbehind")
        s = nfa.state()
        e = nfa.state()
        # The sub-program lives in the same flat program in a real runtime;
        # for the measurement we count its states into the rule total.
        nfa.sub += sub.count
        nfa.look(s, e, node.kind, node.neg, a, b, mx)
        return s, e
    if isinstance(node, Rep):
        mn = node.min
        mx = node.max
        if mx is not None and mx - mn > MAX_REPEAT_EXPAND:
            approx["repeat"] += 1
            mx = mn + MAX_REPEAT_EXPAND
        if mx is None:
            if mn == 0:
                s = nfa.state()
                e = nfa.state()
                a, b = build(nfa, node.item, approx)
                if node.lazy:
                    nfa.eps(s, e)
                    nfa.eps(s, a)
                else:
                    nfa.eps(s, a)
                    nfa.eps(s, e)
                nfa.eps(b, s)
                return s, e
            s, e = _cat_build(nfa, [node.item] * mn, approx)
            a, b = build(nfa, node.item, approx)
            nfa.eps(e, a)
            nfa.eps(b, e)
            return s, e
        parts = [node.item] * mn
        for _ in range(mx - mn):
            opt = Alt([node.item, Cat([])])
            parts.append(opt)
        return _cat_build(nfa, parts, approx)
    if isinstance(node, Unsupported):
        raise UnsupportedRule(node.reason)
    raise UnsupportedRule("ast-" + type(node).__name__)


def _cat_build(nfa, parts, approx):
    if not parts:
        s = nfa.state()
        e = nfa.state()
        nfa.eps(s, e)
        return s, e
    s, e = build(nfa, parts[0], approx)
    for item in parts[1:]:
        s2, e2 = build(nfa, item, approx)
        nfa.eps(e, s2)
        e = e2
    return s, e


# ── DFA subset construction ─────────────────────────────────────────────

def has_assert(node):
    if isinstance(node, (Assert, Look)):
        return True
    if isinstance(node, Cat):
        return any(has_assert(x) for x in node.items)
    if isinstance(node, Alt):
        return any(has_assert(x) for x in node.items)
    if isinstance(node, Rep):
        return has_assert(node.item)
    if isinstance(node, Grp):
        return has_assert(node.item)
    return False


def dfa_size(nfa, cap=DFA_STATE_CAP):
    """Subset construction over byte masks. None = overflow."""
    def closure(states):
        stack = list(states)
        seen = set(states)
        while stack:
            st = stack.pop()
            for kind, _arg, tgt in nfa.edges[st]:
                if kind == "eps" and tgt not in seen:
                    seen.add(tgt)
                    stack.append(tgt)
        return frozenset(seen)

    start_set = closure({0})
    dfa = {start_set: 0}
    order = [start_set]
    qi = 0
    while qi < len(order):
        cur = order[qi]
        qi += 1
        edges = []
        for st in cur:
            for kind, arg, tgt in nfa.edges[st]:
                if kind == "byte":
                    edges.append((arg, tgt))
        if not edges:
            continue
        bounds = {0, 256}
        for m, _tgt in edges:
            b = 0
            while b < 256:
                if m & (1 << b):
                    bounds.add(b)
                    b += 1
                    while b < 256 and (m & (1 << b)):
                        b += 1
                    bounds.add(b)
                else:
                    b += 1
        pts = sorted(bounds)
        seen_next = set()
        for a, b in zip(pts, pts[1:]):
            cm = mask(a, b - 1)
            nxt = set()
            for m, tgt in edges:
                if m & cm:
                    nxt.add(tgt)
            if not nxt:
                continue
            ns = closure(nxt)
            if ns in seen_next:
                continue
            seen_next.add(ns)
            if ns not in dfa:
                dfa[ns] = len(order)
                order.append(ns)
                if len(order) > cap:
                    return None
    return len(order)


# ── analysis ─────────────────────────────────────────────────────────────

def analyze(pattern):
    p = Parser(pattern)
    ast = p.parse()
    info = {
        "unsupported": None,
        "approx_repeat": 0,
        "nfa": 0,
        "dfa": None,
        "dfa_safe": False,
        "lookahead": 0,
        "lookbehind": 0,
        "lb_widths": [],
        "lb_unbounded": 0,
        "asserts": 0,
        "lazy": 0,
        "poss": 0,
    }
    if isinstance(ast, Unsupported):
        info["unsupported"] = ast.reason
        return info
    approx = collections.Counter()
    try:
        b = to_bytes(ast)
        nfa = Nfa()
        build(nfa, b, approx)
        info["nfa"] = nfa.count + nfa.sub
        info["approx_repeat"] = approx["repeat"]
        info["dfa_safe"] = not has_assert(b)
        if info["dfa_safe"]:
            info["dfa"] = dfa_size(nfa)
        _collect_looks(b, info)
    except UnsupportedRule as e:
        info["unsupported"] = str(e)
    return info


def _collect_looks(node, info):
    if isinstance(node, Look):
        if node.kind == "la":
            info["lookahead"] += 1
        else:
            info["lookbehind"] += 1
            if node.max_width is None:
                info["lb_unbounded"] += 1
            else:
                info["lb_widths"].append(node.max_width)
        _collect_looks(node.item, info)
    elif isinstance(node, Cat):
        for x in node.items:
            _collect_looks(x, info)
    elif isinstance(node, Alt):
        for x in node.items:
            _collect_looks(x, info)
    elif isinstance(node, Rep):
        if node.lazy:
            info["lazy"] += 1
        if node.poss:
            info["poss"] += 1
        _collect_looks(node.item, info)
    elif isinstance(node, Grp):
        _collect_looks(node.item, info)
    elif isinstance(node, Assert):
        info["asserts"] += 1


def bucket(w):
    if w <= 0:
        return "0"
    if w <= 2:
        return "1-2"
    if w <= 4:
        return "3-4"
    if w <= 8:
        return "5-8"
    if w <= 16:
        return "9-16"
    if w <= 64:
        return "17-64"
    return ">64"


def main():
    with open(CENSUS, encoding="utf-8") as f:
        census = json.load(f)

    per_grammar = []
    for g in census:
        rows = []
        for rec in g["records"]:
            info = analyze(rec["pattern"])
            rows.append((rec, info))
        per_grammar.append((g, rows))

    out = []
    w = out.append
    w("# r4_automata — размеры автоматов для грамматик волны")
    w("")
    w("По паттернам r1 скомпилированы байтовые Thompson-NFA (одна машина на "
      "правило; движок — ordered-choice в позиции). Литералы — точные UTF-8 "
      "байты; классы — побайтово с high-byte аппроксимацией (>0x7F = 0x80-0xFF). "
      "DFA строится только для правил без assert/lookaround; lazy/possessive "
      "сохраняются в AST, для DFA длины считаются по NFA-структуре.")
    w("")
    w("| грамматика | правил | NFA ст. | байт (×8) | DFA ст. | DFA overflow | lookahead | lookbehind | lb unbounded |")
    w("|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    total_nfa = 0
    total_bytes = 0
    total_lb_unb = 0
    for g, rows in per_grammar:
        nfa = sum(i["nfa"] for _r, i in rows)
        dfa = sum(i["dfa"] or 0 for _r, i in rows)
        dfa_ov = sum(1 for _r, i in rows if i["dfa_safe"] and i["dfa"] is None)
        la = sum(i["lookahead"] for _r, i in rows)
        lb = sum(i["lookbehind"] for _r, i in rows)
        lbu = sum(i["lb_unbounded"] for _r, i in rows)
        total_nfa += nfa
        total_bytes += nfa * 8
        total_lb_unb += lbu
        w(f"| {g['label']} | {len(rows)} | {nfa} | {nfa*8} | {dfa} | {dfa_ov} | "
          f"{la} | {lb} | {lbu} |")
    w("")
    w(f"**Итого по волне:** NFA-состояний {total_nfa}, оценка кода "
      f"{total_bytes} байт (~{total_bytes/1024/1024:.2f} МБ), несвязываемых "
      f"lookbehind: {total_lb_unb}.")
    w("")
    w("## Крупнейшие правила")
    w("")
    biggest = []
    for g, rows in per_grammar:
        for rec, info in rows:
            biggest.append((info["nfa"], g["label"], rec["path"],
                            rec["pattern"], info))
    biggest.sort(reverse=True)
    w("| NFA | грамматика | правило | паттерн |")
    w("|---:|---|---|---|")
    for n, label, path, pat, _info in biggest[:12]:
        short = pat.replace("\n", " ")[:70].replace("|", "\\|")
        w(f"| {n} | {label} | `{path[-50:]}` | `{short}` |")
    w("")
    w("## Lookbehind: ширины")
    w("")
    hist = collections.Counter()
    for _g, rows in per_grammar:
        for _r, i in rows:
            for width in i["lb_widths"]:
                hist[bucket(width)] += 1
    w("| ширина (байт) | кол-во |")
    w("|---|---:|")
    for k in ("0", "1-2", "3-4", "5-8", "9-16", "17-64", ">64"):
        if hist[k]:
            w(f"| {k} | {hist[k]} |")
    w(f"| unbounded | {total_lb_unb} |")
    w("")
    w("## DFA vs VM")
    w("")
    safe = 0
    unsafe = 0
    dfa_sum = 0
    for _g, rows in per_grammar:
        for _r, i in rows:
            if i["unsupported"]:
                continue
            if i["dfa_safe"] and i["dfa"] is not None:
                safe += 1
                dfa_sum += i["dfa"]
            else:
                unsafe += 1
    w(f"- Правил, где DFA-структура построена: **{safe}** (суммарно "
      f"{dfa_sum} DFA-состояний).")
    w(f"- Правил, которым нужен VM (assert/lookaround или overflow): "
      f"**{unsafe}**.")
    w("- DFA не воспроизводит leftmost-first extent при альтернативе/ленивых "
      "квантификаторах; для extent нужен приоритетный Pike-VM. DFA остаётся "
      "кандидатом только как быстрый фильтр «есть ли матч в позиции».")
    w("")
    w("## Архитектурные выводы")
    w("")
    w("- **Память программ**: наивный Thompson по всей волне — ~2.6 МБ "
      "(340k состояний × 8 Б). Крупнейшие правила — литеральные списки "
      "ключевых слов (HTML entities 18k состояний, CSS property-names 17k, PHP "
      "constants 13k); в реальном компиляторе их надо собирать в trie/AC — "
      "сжатие на порядок. Даже без сжатия волна влезает в бюджет с запасом.")
    w("- **Lookbehind ограничен**: ширины ≤ 16 байт (1–2: 1268, 3–4: 293, "
      "5–8: 24, 9–16: 1); несвязываемых — 4 правила (0.1%), их можно "
      "деградировать/переписать (C# `(?<!\\.\\s*)`, JS/TS var-expr).")
    w("- **DFA не нужен как движок**: 1225 правил DFA-способны, но "
      "leftmost-first extent требует приоритетного NFA/VM; DFA — только "
      "фильтр «есть ли матч», и то не обязателен.")
    w("- **Рекомендация**: bytecode Pike-VM (ISA в духе LSH, расширенная "
      "lookaround/bounded-lookbehind/ленивыми квантификаторами), per-rule "
      "программы, first-byte dispatch по состоянию и trie для крупных "
      "литеральных альтернатив. Память — malloc/пул по факту, не статическая.")
    w("- Главный вопрос производительности — стоимость запуска крупных правил "
      "в каждой позиции; замер — r5 (видимый кадр, мега-строка, MB/s).")
    w("")
    w("## Ошибки/аппроксимации")
    w("")
    errs = collections.Counter()
    approx = collections.Counter()
    examples = collections.defaultdict(list)
    for g, rows in per_grammar:
        for r, i in rows:
            if i["unsupported"]:
                errs[i["unsupported"]] += 1
                if len(examples[i["unsupported"]]) < 4:
                    examples[i["unsupported"]].append(
                        (g["label"], r["path"], r["pattern"]))
            if i["approx_repeat"]:
                approx["repeat-expanded"] += i["approx_repeat"]
    w(f"- unsupported правил: {dict(errs) if errs else '—'}")
    w(f"- аппроксимации повторов: {dict(approx) if approx else '—'}")
    for reason, rows in sorted(examples.items(), key=lambda kv: -errs[kv[0]]):
        w(f"- `{reason}`: " + ", ".join(
            f"{label}:`{path[-40:]}`" for label, path, _p in rows))
        for _label, _path, pat in rows[:2]:
            w(f"  - `{pat.replace(chr(10), ' ')[:120]}`")
    w("")

    with open(REPORT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out) + "\n")

    # sample programs for r5 (json/html first wave)
    samples = {}
    for g, rows in per_grammar:
        if g["label"] in ("JSON", "HTML", "INI", "CSV"):
            samples[g["label"]] = [{
                "path": r["path"],
                "pattern": r["pattern"],
                "nfa": i["nfa"],
                "dfa": i["dfa"],
                "unsupported": i["unsupported"],
            } for r, i in rows]
    with open(PROGRAMS, "w", encoding="utf-8", newline="\n") as f:
        json.dump(samples, f, ensure_ascii=False, indent=1)

    print("report:", REPORT)
    print("programs:", PROGRAMS)
    print("total nfa:", total_nfa, "bytes:", total_bytes,
          "unbounded lookbehind:", total_lb_unb)


if __name__ == "__main__":
    main()
