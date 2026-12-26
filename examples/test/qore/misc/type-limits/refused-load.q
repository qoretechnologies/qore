#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# compiled by refused-types.qtest: closures of the top-level code, of a function and of a constant, and a function
# without a closure

%modern

const Add = int sub (int x) { return x + 1; };

int sub withClosure(int x) {
    code f = int sub (int y) { return x + y; };
    return f(1);
}

hashdecl Value<T> { T v; }

# it has a type of its own to make when it is called first
int sub plain(int x) {
    hash<Value<int>> h({"v": x});
    return h.v + 1;
}

string sub attempt(code f) {
    try {
        return sprintf("%y", f());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

int count = 1;
code top = int sub (int x) {
    code inner = int sub () { return x + count; };
    return inner();
};
printf("%s %s %s %s %s\n", attempt(int sub () { return top(1); }), attempt(int sub () { return withClosure(1); }),
    attempt(int sub () { return plain(1); }), attempt(int sub () { return plain(1); }),
    attempt(int sub () { return Add(1); }));
