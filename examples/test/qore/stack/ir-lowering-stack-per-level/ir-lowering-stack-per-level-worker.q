#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (c) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# the worker of ir-lowering-stack-per-level.qtest: lowers functions whose statements of one kind are nested to the
# depths given, in the IR execution mode, in the main thread; the stack that each lowering used is written on stderr by
# the library (QORE_IR_LOWERING_STACK_STATS: "IR-LOWERING-STACK: <name>: <bytes>"), and the results of the calls on
# stdout as "<name>: <result>", then "STATUS: done"
# usage: ir-lowering-stack-per-level-worker.q <depth>...

%modern

#! the code of one level of each kind of statement around the code of the level within it, by kind
/** "%d" is the level, for the names of its variables; each function returns at its first statement when it is called,
    so the nested code is lowered but not executed
*/
const Levels = {
    "block": ("{ ", " }"),
    "if": ("if (x >= 0) { ", " }"),
    "while": ("while (x > 0) { ", " }"),
    "do": ("do { ", " } while (False);"),
    "for": ("for (int i%d = 0; i%d < x; ++i%d) { ", " }"),
    "foreach": ("foreach int i%d in (x) { ", " }"),
    "switch": ("switch (x) { case 1: ", " }"),
    "try": ("try { ", " } catch (hash<ExceptionInfo> e%d) { }"),
};

#! returns the code of a function whose statements of the kind given are nested to the depth given
string sub make_function(string name, string kind, int depth) {
    list<string> level = Levels{kind};
    string code = sprintf("int sub %s(int x) { if (x > 0) { return x; } ", name);
    for (int i = 0; i < depth; ++i) {
        code += replace(level[0], "%d", i.toString());
    }
    code += "++x;";
    for (int i = depth - 1; i >= 0; --i) {
        code += replace(level[1], "%d", i.toString());
    }
    return code + " return x; }\n";
}

list<int> depths = map $1.toInt(), ARGV;
string code = "%modern\n";
list<string> names = ();
foreach string kind in (keys Levels) {
    foreach int depth in (depths) {
        string name = sprintf("%s_%d", kind, depth);
        code += make_function(name, kind, depth);
        names += name;
    }
}

# the functions are lowered at their first call, in this thread
Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
p.setExecMode(EM_AST);
p.parse(code, "ir-lowering-stack-per-level");
p.setExecMode(EM_IR);

foreach string name in (names) {
    printf("%s: %d\n", name, p.callFunction(name, 1));
}
printf("STATUS: done\n");
