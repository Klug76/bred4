function foo(a) { return foo(a - 1); }
const x = foo(1) + foo(2);
