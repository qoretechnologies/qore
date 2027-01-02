#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# runs one operation with a result of 48 MB (nested: 16 MB) in a sandbox with a memory limit of 4 MB and shows by how
# much the peak of the process's memory grew; used by size-memory-limit.qtest

%modern
%no-child-restrictions

const Size = 48 * 1024 * 1024;

int sub get_peak() {
    foreach string line in (new FileLineIterator("/proc/self/status")) {
        if (line =~ /^VmHWM:/) {
            return int((line =~ x/([0-9]+)/)[0]);
        }
    }
    throw "PEAK-ERROR", "no VmHWM line";
}

string op = ARGV[0];
string width = "%" + Size + "s";
string precision = "%." + Size + "f";
string text = strmul("a", 4096);
string part = strmul("b", Size / 4096);
number n = number("1e" + Size);
list<string> l = map "a", xrange(4096);

# one element in each level
auto sub nest(int depth) {
    auto rv = 1;
    for (int i = 0; i < depth; ++i) {
        rv = (rv,);
    }
    return rv;
}
auto deep = nest(4000);
auto levels = nest(800);

hash<string, code> ops = {
    "sprintf": auto sub () { return sprintf(width, "a"); },
    "precision": auto sub () { return sprintf(precision, 1.5); },
    "format": auto sub () { return (1.5).format(Size, ".", ","); },
    "number": auto sub () { return n.toString(); },
    "replace": auto sub () { return replace(text, "a", part); },
    "join": auto sub () { return l.join(part); },
    "random": auto sub () { return get_random_bytes(Size); },
    "list": auto sub () { list v = (1,); v[Size / 8] = 1; return v; },
    "nested": auto sub () { return sprintf("%N", deep); },
    "indent": auto sub () { return sprintf("%60000N", levels); },
    "range": auto sub () { return 0..(Size / 8); },
};
code c = ops{op};

SandboxManager sm();
sm.setMemoryLimit(4 * 1024 * 1024);
Program p(PO_NO_CHILD_PO_RESTRICTIONS);
p.setSandboxManager(sm);
p.parse("%modern\nauto sub call(code c) { return c(); }", "sandboxed");

int before = get_peak();
try {
    p.callFunction("call", c);
    print("ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}
printf("grown: %d\n", get_peak() - before);
