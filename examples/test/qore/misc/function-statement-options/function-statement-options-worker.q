#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of function-statement-options.qtest: the statements of a function run with their own parse options, also
# when a parse directive between two of them changes the options; the line of each case has the options that its
# expressions run with: 1 with %strict-parse-errors, 0 without

# %modern sets %strict-parse-errors, but allows it to be switched off
%modern
%no-strict-parse-errors
%disable-warning unreferenced-variable

our string out;

#! records the option that the calling code gives
bool sub rec(bool opt, bool rv = True) {
    out += opt ? "1" : "0";
    return rv;
}

#! returns the option that this function runs with
bool sub own() {
    return Program::hasParseOption("strict-parse-errors");
}

sub straight() {
    rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
    rec(Program::hasParseOption("strict-parse-errors"));
    rec(own());
%no-strict-parse-errors
    rec(Program::hasParseOption("strict-parse-errors"));
}

# the value of an assignment and its target's index are evaluated with the options of the statement
sub assignment() {
    list<int> l = (1, 2, 3);
    l[rec(Program::hasParseOption("strict-parse-errors")) ? 1 : 0]
        = Program::hasParseOption("strict-parse-errors") ? 7 : 8;
%strict-parse-errors
    l[rec(Program::hasParseOption("strict-parse-errors")) ? 2 : 0]
        = Program::hasParseOption("strict-parse-errors") ? 7 : 8;
    out += sprintf("%y", l);
%no-strict-parse-errors
}

# the options of a statement with a block are those at its end
sub branches(bool cond) {
    if (cond) {
        rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    } else {
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

# the condition runs after the body again, with the options of the loop
sub while_loop() {
    int i;
    while (rec(Program::hasParseOption("strict-parse-errors"), i < 2)) {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        ++i;
%no-strict-parse-errors
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

sub do_while_loop() {
    int i;
    do {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        ++i;
        if (i == 1) {
            continue;
        }
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    } while (rec(Program::hasParseOption("strict-parse-errors"), i < 2));
}

sub for_loop() {
    for (int i = 0; rec(Program::hasParseOption("strict-parse-errors"), i < 2);
            i += rec(Program::hasParseOption("strict-parse-errors")) ? 1 : 0) {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

sub foreach_loops() {
    foreach int i in (map rec(Program::hasParseOption("strict-parse-errors")) ? $1 : 0, (1, 2)) {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
    }
    list<int> l = (1, 2);
    foreach int i in (\l) {
%strict-parse-errors
        i += Program::hasParseOption("strict-parse-errors") ? 10 : 20;
        if (i > 11) {
            break;
        }
%no-strict-parse-errors
    }
    out += sprintf(" %y ", l);
    rec(Program::hasParseOption("strict-parse-errors"));
}

# the loop variable is stored, and the list written back, with the options of the loop also when the body returns
sub foreach_return(reference<list<auto>> ll, bool leave) {
%strict-parse-errors
    foreach int i in (\ll[1]) {
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        i += 10;
        if (leave) {
            return;
        }
%strict-parse-errors
    }
%no-strict-parse-errors
}

# the same with the options exchanged
sub foreach_return_other(reference<list<auto>> ll, bool leave) {
    foreach int i in (\ll[1]) {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        i += 10;
        if (leave) {
            return;
        }
%no-strict-parse-errors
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
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        if (%a == 2) {
            continue;
        }
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

# the stages of the source run between the iterations, with the options of the loop
sub pipeline_loop() {
    foreach int i in (map $1 + (rec(Program::hasParseOption("strict-parse-errors")) ? 1 : 1), (1, 2, 3, 4), $1 != 2) {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        if (i == 4) {
            continue;
        }
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

sub nested_loops() {
    foreach int i in (1, 2) {
        while (rec(Program::hasParseOption("strict-parse-errors"))) {
%strict-parse-errors
            rec(Program::hasParseOption("strict-parse-errors"));
            break;
%no-strict-parse-errors
        }
        rec(Program::hasParseOption("strict-parse-errors"));
    }
}

sub switches(int v) {
    switch (v) {
        case 1:
            rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
        case 2:
            rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
            break;
        default:
            rec(Program::hasParseOption("strict-parse-errors"));
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

sub exceptions() {
    try {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
        throw "X", rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
    } catch (hash<ExceptionInfo> ex) {
        rec(Program::hasParseOption("strict-parse-errors"));
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

# a handler runs with the options of the statement that declares it
sub handlers(bool fail) {
    on_exit rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
    on_exit {
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    }
    on_error rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
    on_success rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
    if (fail) {
        throw "FAIL";
    }
    rec(Program::hasParseOption("strict-parse-errors"));
}

# each call starts with the options of the function, also a call that the function makes itself
sub recursive(int n) {
    rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
    if (n) {
        recursive(n - 1);
    }
    rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
}

int sub recursive_value(int n) {
    int v = Program::hasParseOption("strict-parse-errors") ? 1000 : 1;
%strict-parse-errors
    return n ? v + recursive_value(n - 1) : v;
%no-strict-parse-errors
}

int sub returned(int i) {
    if (i == 1) {
%strict-parse-errors
        return i + (rec(Program::hasParseOption("strict-parse-errors")) ? 1 : 0);
%no-strict-parse-errors
    }
    return i + (rec(Program::hasParseOption("strict-parse-errors")) ? 2 : 0);
}

class C {
    public {
        int v;
    }

    constructor() {
        rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
        v = rec(Program::hasParseOption("strict-parse-errors")) ? 1 : 0;
%no-strict-parse-errors
    }

    method() {
        rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
        ++v;
    }

    static smethod() {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    }
}

# the body of a closure has options of its own, and the code that makes and calls it keeps its own
sub closures() {
    code c = sub () {
        rec(Program::hasParseOption("strict-parse-errors"));
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
%no-strict-parse-errors
    };
    c();
    rec(Program::hasParseOption("strict-parse-errors"));
}

# closures whose code has other options than all of the code that makes and calls them
sub closure_options() {
    code c = sub () {
%strict-parse-errors
        rec(Program::hasParseOption("strict-parse-errors"));
    }
%no-strict-parse-errors
    ;
    c();
    rec(Program::hasParseOption("strict-parse-errors"));
    code<bool(bool)> d = bool sub (bool b) {
%strict-parse-errors
        return rec(Program::hasParseOption("strict-parse-errors") && b);
    }
%no-strict-parse-errors
    ;
    d(True);
    rec(Program::hasParseOption("strict-parse-errors"));
}

int sub closure_value(int i) {
    code<int(int)> c = int sub (int n) {
%strict-parse-errors
        return n * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
    }
%no-strict-parse-errors
    ;
    return c(i) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}

int sub closure_immediate(int i) {
    return (int sub (int n) {
%strict-parse-errors
        return n * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
    }
%no-strict-parse-errors
    )(i) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}

int sub closure_capture(int i) {
    int k = i;
    code<int(int)> c = int sub (int n) {
%strict-parse-errors
        return n * 10 + k + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
    }
%no-strict-parse-errors
    ;
    return c(i) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}

# a closure in a function whose own options change
int sub closure_varying(int i) {
    int before = (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
%strict-parse-errors
    int inside = (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
    code<int(int)> c = int sub (int n) {
        return n * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
    };
%no-strict-parse-errors
    return c(i) * 1000 + before * 100 + inside * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}

# a closure in a closure with other options
int sub closure_nested(int i) {
    code<int(int)> c = int sub (int n) {
%strict-parse-errors
        code<int(int)> d = int sub (int m) {
%no-strict-parse-errors
            return m * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
        }
%strict-parse-errors
        ;
        return d(n) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
    }
%no-strict-parse-errors
    ;
    return c(i) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}

%strict-parse-errors
# closures of declarations: a member's default value and a parameter's
class ClosureMember {
    public {
        code<int(int)> c = int sub (int n) {
            return n * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
        };
    }
}

int sub closure_parameter(int i, code<int(int)> c = int sub (int n) {
            return n * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
        }) {
    return c(i) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}
%no-strict-parse-errors

int sub closure_member(int i) {
    ClosureMember m();
    code<int(int)> c = m.c;
    return c(i) * 10 + (Program::hasParseOption("strict-parse-errors") ? 1 : 0);
}

#! runs a case, and records the option of this function after it
sub run(string name, code c) {
    out = "";
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        out += " " + ex.err + " ";
    }
    rec(Program::hasParseOption("strict-parse-errors"));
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
        ("closure varying", sub () { out += closure_varying(2) + " "; }),
        ("closure nested", sub () { out += closure_nested(2) + " "; }),
        ("closure member", sub () { out += closure_member(2) + " "; }),
        ("closure parameter", sub () { out += closure_parameter(2) + " "; }),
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
