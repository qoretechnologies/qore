#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# qore#9848: int, float and bool locals that a function reads itself only before it registers a block exit handler that
# reads or changes them; handler-scalar-locals.qtest runs it in every execution mode, where its output must be that of
# the AST interpreter

%modern
%disable-all-warnings

sub fail(int i) {
    if (i) {
        throw "E";
    }
}

# the handler only reads the local
sub int_read(int p) {
    int n = p;
    printf("int_read %d\n", n);
    on_error printf("int_read handler %y\n", n);
    fail(p);
}
sub float_read(int p) {
    float n = p * 1.5;
    printf("float_read %y\n", n);
    on_error printf("float_read handler %y\n", n);
    fail(p);
}
sub bool_read(int p) {
    bool n = p == 1;
    printf("bool_read %y\n", n);
    on_error printf("bool_read handler %y\n", n);
    fail(p);
}
sub int_compare(int p) {
    int n = p;
    printf("int_compare %d\n", n);
    on_error {
        if (n == 1) {
            printf("int_compare handler: equal\n");
        } else {
            printf("int_compare handler: not equal\n");
        }
    }
    fail(p);
}

# the handler changes it
sub int_increment(int p) {
    int n = p;
    printf("int_increment %d\n", n);
    on_error {
        ++n;
        printf("int_increment handler %y\n", n);
    }
    fail(p);
}
sub int_add(int p) {
    int n = p;
    printf("int_add %d\n", n);
    on_error {
        n += 10;
        printf("int_add handler %y\n", n);
    }
    fail(p);
}
sub float_multiply(int p) {
    float n = p * 1.5;
    printf("float_multiply %y\n", n);
    on_error {
        n *= 2.0;
        printf("float_multiply handler %y\n", n);
    }
    fail(p);
}
sub bool_negate(int p) {
    bool n = p == 1;
    printf("bool_negate %y\n", n);
    on_error {
        n = !n;
        printf("bool_negate handler %y\n", n);
    }
    fail(p);
}
sub int_assign(int p) {
    int n = p;
    printf("int_assign %d\n", n);
    on_error {
        n = n * 7 + 1;
        printf("int_assign handler %y\n", n);
    }
    fail(p);
}

# the other handlers
sub exit_exception(int p) {
    int n = p;
    printf("exit_exception %d\n", n);
    on_exit printf("exit_exception handler %y\n", n);
    fail(p);
}
sub exit_with_error_handler(int p) {
    int n = p;
    printf("exit_with_error_handler %d\n", n);
    on_exit printf("exit_with_error_handler handler %y\n", n);
    on_error printf("exit_with_error_handler: not run\n");
}
sub success_with_error_handler(int p) {
    int n = p;
    printf("success_with_error_handler %d\n", n);
    on_success printf("success_with_error_handler handler %y\n", n);
    on_error printf("success_with_error_handler: not run\n");
}
sub exit_and_error(int p) {
    int n = p;
    printf("exit_and_error %d\n", n);
    on_exit printf("exit_and_error on_exit %y\n", n);
    on_error {
        n += 5;
        printf("exit_and_error on_error %y\n", n);
    }
    fail(p);
}
sub nested_handler(int p) {
    int n = p;
    printf("nested_handler %d\n", n);
    on_error {
        on_exit printf("nested_handler inner %y\n", n);
        printf("nested_handler outer\n");
    }
    fail(p);
}
sub two_locals(int p) {
    int n = p;
    bool b = n == 1;
    printf("two_locals %y\n", b);
    on_exit printf("two_locals handler %y %y\n", n, b);
    on_error printf("two_locals: not run\n");
}

# assigned again after the registration
sub assigned_later(int p) {
    int n = p;
    printf("assigned_later %d\n", n);
    on_error printf("assigned_later handler %y\n", n);
    n = p + 5;
    fail(p);
}
# a value from both branches of an if and from a loop
sub assigned_in_branches(int p) {
    int n = 0;
    if (p > 1) {
        n = 20;
    } else {
        n = 10;
    }
    printf("assigned_in_branches %d\n", n);
    on_error printf("assigned_in_branches handler %y\n", n);
    fail(p);
}
sub assigned_in_loop(int p) {
    int n = 0;
    while (n < 5) {
        n = n + p;
    }
    printf("assigned_in_loop %d\n", n);
    on_error printf("assigned_in_loop handler %y\n", n);
    fail(p);
}

# locals of other kinds and in other places
sub parameter(int n) {
    printf("parameter %d\n", n);
    on_error printf("parameter handler %y\n", n);
    fail(n);
}
sub or_nothing(int p) {
    *int n = p;
    printf("or_nothing %d\n", n);
    on_error printf("or_nothing handler %y\n", n);
    fail(p);
}
sub captured(int p) {
    int n = p;
    code c = sub () { n += 3; };
    printf("captured %d\n", n);
    on_error printf("captured handler %y\n", n);
    c();
    fail(p);
}
sub with_try(int p) {
    int n = p;
    printf("with_try %d\n", n);
    try {
        fail(p);
    } catch () {
    }
    on_error printf("with_try handler %y\n", n);
    fail(p);
}
sub handler_in_try(int p) {
    int n = p;
    printf("handler_in_try %d\n", n);
    try {
        on_error n += 10;
        fail(p);
    } catch () {
    }
    printf("handler_in_try after %d\n", n);
}
sub nested_block(int p) {
    if (p) {
        int n = p;
        printf("nested_block %d\n", n);
        on_error printf("nested_block handler %y\n", n);
        fail(p);
    }
}
sub string_read(int p) {
    string n = "s" + p;
    printf("string_read %y\n", n);
    on_error printf("string_read handler %y\n", n);
    fail(p);
}
sub date_read(int p) {
    date n = 2026-01-01Z + days(p);
    printf("date_read %s\n", n.format("YYYY-MM-DD"));
    on_error printf("date_read handler %s\n", n.format("YYYY-MM-DD"));
    fail(p);
}
sub read_after(int p) {
    int n = p;
    printf("read_after %d\n", n);
    on_error printf("read_after handler %y\n", n);
    fail(p);
    printf("read_after: not run %d\n", n);
}
sub read_only_after(int p) {
    int n = p;
    on_error printf("read_only_after handler %y\n", n);
    fail(p);
    printf("read_only_after: not run %d\n", n);
}
sub read_by_handler_only(int p) {
    int n = p;
    on_error printf("read_by_handler_only handler %y\n", n);
    fail(p);
}
sub changed_by_function(int p) {
    int n = p;
    ++n;
    printf("changed_by_function %d\n", n);
    on_error printf("changed_by_function handler %y\n", n);
    fail(p);
}
sub value_of_assignment(int p) {
    int n;
    int m = (n = p);
    printf("value_of_assignment %d %d\n", n, m);
    on_error printf("value_of_assignment handler %y\n", n);
    fail(p);
}

class C {
    method(int p) {
        int n = p;
        printf("method %d\n", n);
        on_error printf("method handler %y\n", n);
        fail(p);
    }

    static static_method(int p) {
        int n = p;
        printf("static_method %d\n", n);
        on_error printf("static_method handler %y\n", n);
        fail(p);
    }
}

sub run(code c) {
    try {
        c(1);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s%s\n", ex.err, ex.next ? " and " + ex.next.err : "");
    }
}

C obj();
list<code> tests = (
    \int_read(), \float_read(), \bool_read(), \int_compare(), \int_increment(), \int_add(), \float_multiply(),
    \bool_negate(), \int_assign(), \exit_exception(), \exit_with_error_handler(), \success_with_error_handler(),
    \exit_and_error(), \nested_handler(), \two_locals(), \assigned_later(), \assigned_in_branches(),
    \assigned_in_loop(), \parameter(), \or_nothing(), \captured(), \with_try(), \handler_in_try(), \nested_block(),
    \string_read(), \date_read(), \read_after(), \read_only_after(), \read_by_handler_only(), \changed_by_function(),
    \value_of_assignment(), \obj.method(), \C::static_method(),
);
map run($1), tests;

# closures called often enough to be compiled: every call gives the same result
sub hot(string label, code c) {
    hash<string, int> results;
    for (int i = 0; i < 300; ++i) {
        string r = c(1);
        if (!results.hasKey(r)) {
            results{r} = i;
        }
    }
    printf("hot %s: %y\n", label, results);
}
hot("read", string sub (int p) {
    string rv = "";
    code c = sub (int q) {
        int n = q;
        int m = n + 1;
        on_error rv = sprintf("%y %y", n, m);
        fail(q);
    };
    try {
        c(p);
    } catch () {
    }
    return rv;
});
hot("change", string sub (int p) {
    string rv = "";
    code c = sub (int q) {
        int n = q;
        int m = n + 1;
        on_error {
            n += m;
            rv = sprintf("%y", n);
        }
        fail(q);
    };
    try {
        c(p);
    } catch () {
    }
    return rv;
});
