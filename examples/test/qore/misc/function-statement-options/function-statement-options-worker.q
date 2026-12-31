#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of function-statement-options.qtest: the statements of a function run with their own parse options, also
# when a parse directive between two of them changes the options; the line of each case has the options that its
# expressions run with: 1 with %negative-offsets, 0 without

# %modern does not allow the options that it implies to be changed
%new-style
%require-types
%strict-args

our string out;

#! records the option that the calling code gives
bool sub rec(bool opt, bool rv = True) {
    out += opt ? "1" : "0";
    return rv;
}

#! returns the option that this function runs with
bool sub own() {
    return Program::hasParseOption("negative-offsets");
}

sub straight() {
    rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
    rec(Program::hasParseOption("negative-offsets"));
    rec(own());
%no-negative-offsets
    rec(Program::hasParseOption("negative-offsets"));
}

# the option is read at run time by the assignment
sub assignment() {
    list<int> l = (1, 2, 3);
    try {
        l[-1] = 7;
    } catch (hash<ExceptionInfo> ex) {
        out += ex.err + " ";
    }
%negative-offsets
    l[-1] = 8;
    out += sprintf("%y", l);
%no-negative-offsets
}

# the options of a statement with a block are those at its end
sub branches(bool cond) {
    if (cond) {
        rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    } else {
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    }
    rec(Program::hasParseOption("negative-offsets"));
}

# the condition runs after the body again, with the options of the loop
sub while_loop() {
    int i;
    while (rec(Program::hasParseOption("negative-offsets"), i < 2)) {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        ++i;
%no-negative-offsets
    }
    rec(Program::hasParseOption("negative-offsets"));
}

sub do_while_loop() {
    int i;
    do {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        ++i;
        if (i == 1) {
            continue;
        }
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    } while (rec(Program::hasParseOption("negative-offsets"), i < 2));
}

sub for_loop() {
    for (int i = 0; rec(Program::hasParseOption("negative-offsets"), i < 2);
            i += rec(Program::hasParseOption("negative-offsets")) ? 1 : 0) {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
    }
    rec(Program::hasParseOption("negative-offsets"));
}

sub foreach_loops() {
    foreach int i in (map rec(Program::hasParseOption("negative-offsets")) ? $1 : 0, (1, 2)) {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
    }
    list<int> l = (1, 2);
    foreach int i in (\l) {
%negative-offsets
        i += Program::hasParseOption("negative-offsets") ? 10 : 20;
        if (i > 11) {
            break;
        }
%no-negative-offsets
    }
    out += sprintf(" %y ", l);
    rec(Program::hasParseOption("negative-offsets"));
}

# the loop variable is stored, and the list written back, with the options of the loop also when the body returns
sub foreach_return(reference<list<auto>> ll, bool leave) {
%negative-offsets
    foreach int i in (\ll[1]) {
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        i += 10;
        if (leave) {
            return;
        }
%negative-offsets
    }
%no-negative-offsets
}

# the same with the options exchanged
sub foreach_return_other(reference<list<auto>> ll, bool leave) {
    foreach int i in (\ll[1]) {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        i += 10;
        if (leave) {
            return;
        }
%no-negative-offsets
    }
}

sub foreach_returns(code c, bool leave) {
    list<auto> ll = ((1, 2), (3, 4));
    try {
        c(\ll, leave);
    } catch (hash<ExceptionInfo> ex) {
        out += ex.err + " ";
    }
    out += sprintf("%y ", ll);
}

sub context_loop() {
    hash<auto> h = {"a": (1, 2, 3)};
    context (h) {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        if (%a == 2) {
            continue;
        }
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    }
    rec(Program::hasParseOption("negative-offsets"));
}

# the stages of the source run between the iterations, with the options of the loop
sub pipeline_loop() {
    foreach int i in (map $1 + (rec(Program::hasParseOption("negative-offsets")) ? 1 : 1), (1, 2, 3, 4), $1 != 2) {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        if (i == 4) {
            continue;
        }
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    }
    rec(Program::hasParseOption("negative-offsets"));
}

sub nested_loops() {
    foreach int i in (1, 2) {
        while (rec(Program::hasParseOption("negative-offsets"))) {
%negative-offsets
            rec(Program::hasParseOption("negative-offsets"));
            break;
%no-negative-offsets
        }
        rec(Program::hasParseOption("negative-offsets"));
    }
}

sub switches(int v) {
    switch (v) {
        case 1:
            rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
        case 2:
            rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
            break;
        default:
            rec(Program::hasParseOption("negative-offsets"));
    }
    rec(Program::hasParseOption("negative-offsets"));
}

sub exceptions() {
    try {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
        throw "X", rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
    } catch (hash<ExceptionInfo> ex) {
        rec(Program::hasParseOption("negative-offsets"));
    }
    rec(Program::hasParseOption("negative-offsets"));
}

# a handler runs with the options of the statement that declares it
sub handlers(bool fail) {
    on_exit rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
    on_exit {
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    }
    on_error rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
    on_success rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
    if (fail) {
        throw "FAIL";
    }
    rec(Program::hasParseOption("negative-offsets"));
}

# each call starts with the options of the function, also a call that the function makes itself
sub recursive(int n) {
    rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
    if (n) {
        recursive(n - 1);
    }
    rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
}

int sub recursive_value(int n) {
    int v = Program::hasParseOption("negative-offsets") ? 1000 : 1;
%negative-offsets
    return n ? v + recursive_value(n - 1) : v;
%no-negative-offsets
}

int sub returned(int i) {
    if (i == 1) {
%negative-offsets
        return i + (rec(Program::hasParseOption("negative-offsets")) ? 1 : 0);
%no-negative-offsets
    }
    return i + (rec(Program::hasParseOption("negative-offsets")) ? 2 : 0);
}

class C {
    public {
        int v;
    }

    constructor() {
        rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
        v = rec(Program::hasParseOption("negative-offsets")) ? 1 : 0;
%no-negative-offsets
    }

    method() {
        rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
        ++v;
    }

    static smethod() {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    }
}

# the body of a closure has options of its own, and the code that makes and calls it keeps its own
sub closures() {
    code c = sub () {
        rec(Program::hasParseOption("negative-offsets"));
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
%no-negative-offsets
    };
    c();
    rec(Program::hasParseOption("negative-offsets"));
}

# closures whose code has other options than all of the code that makes and calls them
sub closure_options() {
    code c = sub () {
%negative-offsets
        rec(Program::hasParseOption("negative-offsets"));
    }
%no-negative-offsets
    ;
    c();
    rec(Program::hasParseOption("negative-offsets"));
    code<bool(bool)> d = bool sub (bool b) {
%negative-offsets
        return rec(Program::hasParseOption("negative-offsets") && b);
    }
%no-negative-offsets
    ;
    d(True);
    rec(Program::hasParseOption("negative-offsets"));
}

int sub closure_value(int i) {
    code<int(int)> c = int sub (int n) {
%negative-offsets
        return n * 10 + (Program::hasParseOption("negative-offsets") ? 1 : 0);
    }
%no-negative-offsets
    ;
    return c(i) * 10 + (Program::hasParseOption("negative-offsets") ? 1 : 0);
}

int sub closure_immediate(int i) {
    return (int sub (int n) {
%negative-offsets
        return n * 10 + (Program::hasParseOption("negative-offsets") ? 1 : 0);
    }
%no-negative-offsets
    )(i) * 10 + (Program::hasParseOption("negative-offsets") ? 1 : 0);
}

int sub closure_capture(int i) {
    int k = i;
    code<int(int)> c = int sub (int n) {
%negative-offsets
        return n * 10 + k + (Program::hasParseOption("negative-offsets") ? 1 : 0);
    }
%no-negative-offsets
    ;
    return c(i) * 10 + (Program::hasParseOption("negative-offsets") ? 1 : 0);
}

#! runs a case, and records the option of this function after it
sub run(string name, code c) {
    out = "";
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        out += " " + ex.err + " ";
    }
    rec(Program::hasParseOption("negative-offsets"));
}

sub main() {
    list<list<auto>> cases = (
        ("straight", sub () { straight(); }),
        ("assignment", sub () { assignment(); }),
        ("branch taken", sub () { branches(True); }),
        ("branch not taken", sub () { branches(False); }),
        ("while", sub () { while_loop(); }),
        ("do while", sub () { do_while_loop(); }),
        ("for", sub () { for_loop(); }),
        ("foreach", sub () { foreach_loops(); }),
        ("foreach with a return", sub () { foreach_returns(\foreach_return(), True); }),
        ("foreach to its end", sub () { foreach_returns(\foreach_return(), False); }),
        ("other foreach with a return", sub () { foreach_returns(\foreach_return_other(), True); }),
        ("other foreach to its end", sub () { foreach_returns(\foreach_return_other(), False); }),
        ("context", sub () { context_loop(); }),
        ("pipeline", sub () { pipeline_loop(); }),
        ("nested loops", sub () { nested_loops(); }),
        ("switch 1", sub () { switches(1); }),
        ("switch 2", sub () { switches(2); }),
        ("switch 3", sub () { switches(3); }),
        ("try", sub () { exceptions(); }),
        ("handlers", sub () { handlers(False); }),
        ("handlers with an exception", sub () { handlers(True); }),
        ("recursive", sub () { recursive(2); }),
        ("recursive value", sub () { out += recursive_value(3) + " "; }),
        ("return 1", sub () { out += returned(1) + " "; }),
        ("return 2", sub () { out += returned(2) + " "; }),
        ("class", sub () { C c(); c.method(); C::smethod(); }),
        ("closure", sub () { closures(); }),
        ("closure options", sub () { closure_options(); }),
        ("closure value", sub () { out += closure_value(2) + " "; }),
        ("closure immediate", sub () { out += closure_immediate(2) + " "; }),
        ("closure capture", sub () { out += closure_capture(2) + " "; }),
    );
    # each case runs often enough to run on every tier; every run gives the same
    foreach list<auto> i in (cases) {
        *string first;
        for (int n = 0; n < 60; ++n) {
            run(i[0], i[1]);
            first = first ?? out;
            if (first != out) {
                printf("%s: run %d: %s\n", i[0], n, out);
                break;
            }
        }
        printf("%s: %s\n", i[0], first);
    }
}

main();
