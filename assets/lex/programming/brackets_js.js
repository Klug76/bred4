// Bracket check: ${ } in templates, { } [ ] ( ) in code; no pairs in this comment or strings.
const value = 42;
const label = "string with { braces } and ( parens )";
const block = /* comment { brace } ( paren ) */ value;
const template = `value ${value} plus ${(value + 1) * 2}`;
const nested = { a: [1, 2], b: (3 + 4), c: `${value}` };
function demo(arg) {
    return arg ? { ok: true } : null;
}
const longLine = `start ${value} then ${nested({ a: [1, 2] })} and ${(value + 1) * (value + 2)} end`;
