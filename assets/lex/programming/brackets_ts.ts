// Bracket check: ${ } in templates, { } [ ] ( ) in code; no pairs in this comment or strings.
interface Item { id: number; name: string; }
const value: number = 42;
const label: string = "string with { braces } and ( parens )";
const block = /* comment { brace } ( paren ) */ value;
const template = `value ${value} plus ${(value + 1) * 2}`;
const items: Item[] = [{ id: 1, name: "one" }];
const nested = { a: [1, 2], b: (3 + 4), c: `${value}` };
function demo(arg: number): number { return arg ? 1 : 0; }
const longLine = `start ${value} then ${nested({ a: [1, 2] })} and ${(value + 1) * (value + 2)} end`;
