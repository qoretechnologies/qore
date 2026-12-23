#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# qore#9875: local hashes and lists made from a literal, which the function reads by constant keys or indexes, in block
# exit handlers; handler-literal-containers.qtest runs it in every execution mode, where its output must be that of the
# AST interpreter

%modern
%disable-all-warnings

hashdecl HD {
    int n = 1;
    string s = "s";
}

hashdecl Outer {
    hash<HD> h();
    int i = 2;
}

sub fail(int i) {
    if (i) {
        throw "E", "failed";
    }
}

sub fail_deep(int i) {
    code c = sub () { fail(i); };
    c();
}

# one member in each handler, for each type
sub hash_auto_error(int x) {
    hash<auto> v = {"n": x, "s": "a"};
    int k = v.n;
    on_error printf("hash_auto_error %y %y (%d)\n", v.n, v.s, k);
    fail(x);
}
sub hash_auto_exit(int x) {
    hash<auto> v = {"n": x, "s": "a"};
    int k = v.n;
    on_exit printf("hash_auto_exit %y %y (%d)\n", v.n, v.s, k);
    fail(x);
}
sub hash_typed_error(int x) {
    hash<string, int> v = {"n": x, "m": x + 1};
    int k = v.n;
    on_error printf("hash_typed_error %y %y (%d)\n", v.n, v.m, k);
    fail(x);
}
sub hash_typed_exit(int x) {
    hash<string, int> v = {"n": x, "m": x + 1};
    int k = v.n;
    on_exit printf("hash_typed_exit %y %y (%d)\n", v.n, v.m, k);
    fail(x);
}
sub hash_string_error(int x) {
    hash<string, string> v = {"n": "a", "m": "b"};
    string k = v.n;
    on_error printf("hash_string_error %y %y (%s)\n", v.n, v.m, k);
    fail(x);
}
sub hash_float_error(int x) {
    hash<string, float> v = {"n": x * 1.5};
    float k = v.n;
    on_error printf("hash_float_error %y (%y)\n", v.n, k);
    fail(x);
}
sub hash_bool_error(int x) {
    hash<string, bool> v = {"n": x == 5};
    bool k = v.n;
    on_error printf("hash_bool_error %y (%y)\n", v.n, k);
    fail(x);
}
sub list_error(int x) {
    list<int> v = (x, x + 1);
    int k = v[0];
    on_error printf("list_error %y %y (%d)\n", v[0], v[1], k);
    fail(x);
}
sub list_exit(int x) {
    list<int> v = (x, x + 1);
    int k = v[0];
    on_exit printf("list_exit %y %y (%d)\n", v[0], v[1], k);
    fail(x);
}
sub list_string_error(int x) {
    list<string> v = ("a", "b");
    string k = v[0];
    on_error printf("list_string_error %y (%s)\n", v[1], k);
    fail(x);
}
sub hashdecl_error(int x) {
    hash<HD> v = <HD>{"n": x};
    int k = v.n;
    on_error printf("hashdecl_error %y %y (%d)\n", v.n, v.s, k);
    fail(x);
}
sub hashdecl_exit(int x) {
    hash<HD> v = <HD>{"n": x};
    int k = v.n;
    on_exit printf("hashdecl_exit %y %y (%d)\n", v.n, v.s, k);
    fail(x);
}
sub nested_hash_error(int x) {
    hash<auto> v = {"a": {"n": x}, "l": (x, 2)};
    int k = v.a.n;
    on_error printf("nested_hash_error %y %y (%d)\n", v.a.n, v.l[1], k);
    fail(x);
}
sub nested_typed_error(int x) {
    hash<string, hash<string, int>> v = {"a": {"n": x}, "b": {"n": x + 1}};
    int k = v.a.n;
    on_error printf("nested_typed_error %y %y (%d)\n", v.a.n, v.b.n, k);
    fail(x);
}
sub nested_list_error(int x) {
    list<list<int>> v = ((x, 1), (x, 2));
    int k = v[0][0];
    on_error printf("nested_list_error %y (%d)\n", v[1][1], k);
    fail(x);
}
sub nested_hashdecl_error(int x) {
    hash<Outer> v = <Outer>{"h": <HD>{"n": x}};
    int k = v.i;
    on_error printf("nested_hashdecl_error %y %y (%d)\n", v.h.n, v.i, k);
    fail(x);
}

# the whole value
sub whole_hash(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_error printf("whole_hash %y (%d)\n", v, k);
    fail(x);
}
sub whole_list(int x) {
    list<int> v = (x, x + 1);
    int k = v[0];
    on_exit printf("whole_list %y %d (%d)\n", v, v.size(), k);
    fail(x);
}
sub whole_hashdecl(int x) {
    hash<HD> v = <HD>{"n": x};
    int k = v.n;
    on_error printf("whole_hashdecl %y (%d)\n", v, k);
    fail(x);
}

# normal exits
sub normal_exit(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_exit printf("normal_exit %y (%d)\n", v.n, k);
}
sub normal_exit_with_error_handler(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_exit printf("normal_exit_with_error_handler %y (%d)\n", v.n, k);
    on_error printf("not run\n");
}
sub success(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_success printf("success %y (%d)\n", v.n, k);
}
sub success_with_error_handler(int x) {
    list<int> v = (x, 7);
    int k = v[0];
    on_success printf("success_with_error_handler %y (%d)\n", v[1], k);
    on_error printf("not run\n");
}

# a normal exit with handlers of two and three kinds, which run out of line then
sub normal_exit_two_kinds(int x) {
    hash<auto> v = {"n": x, "f": x * 1.5};
    int k = v.n;
    on_exit printf("normal_exit_two_kinds on_exit %y (%d)\n", v.n + 1, k);
    on_success printf("normal_exit_two_kinds on_success %y\n", v.f);
}
sub normal_exit_three_kinds(int x) {
    list<int> v = (x, 7);
    int k = v[0];
    on_exit printf("normal_exit_three_kinds on_exit %y (%d)\n", v[1], k);
    on_success printf("normal_exit_three_kinds on_success %y\n", v[0]);
    on_error printf("not run\n");
}
sub normal_exit_number(int x) {
    float v = x * 1.5;
    float w = v + 1.0;
    on_exit printf("normal_exit_number on_exit %y (%y)\n", v, w);
    on_success printf("normal_exit_number on_success %y\n", v);
}

# several handlers, handlers in handlers and loops
sub several_handlers(int x) {
    hash<auto> v = {"n": x, "m": 2};
    int k = v.n;
    on_exit printf("several_handlers on_exit %y (%d)\n", v.n, k);
    on_error printf("several_handlers on_error %y\n", v.m);
    on_success printf("not run\n");
    fail(x);
}
sub nested_handler(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_error {
        on_exit printf("nested_handler inner %y\n", v.n);
        printf("nested_handler outer (%d)\n", k);
    }
    fail(x);
}
sub in_loop(int x) {
    foreach int i in (xrange(0, 2)) {
        try {
            hash<auto> v = {"n": i, "m": i * 10};
            int k = v.n;
            on_error printf("in_loop %y (%d)\n", v.m, k);
            fail(i % 2 ? 0 : 1);
        } catch () {
        }
    }
}
sub around_loop(int x) {
    hash<string, int> v = {"n": 3, "m": 4};
    int sum = 0;
    on_error printf("around_loop %y %y (%d)\n", v.n, v.m, sum);
    for (int i = 0; i < v.n; ++i) {
        sum += v.m;
    }
    fail(x);
}

# exceptions
sub rethrown(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_error printf("rethrown %y (%d)\n", v.n, k);
    try {
        fail(x);
    } catch () {
        rethrow;
    }
}
sub thrown_here(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_error printf("thrown_here %y (%d)\n", v.n, k);
    throw "E", "here";
}
sub thrown_below(int x) {
    list<int> v = (x, x + 1);
    int k = v[0];
    on_error printf("thrown_below %y (%d)\n", v[1], k);
    fail_deep(x);
}

# a value that changes after the literal
sub member_assigned(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    v.n = 7;
    on_error printf("member_assigned %y (%d)\n", v.n, k);
    fail(x);
}
sub member_assigned_later(int x) {
    hash<string, int> v = {"n": x, "m": 1};
    int k = v.n;
    on_error printf("member_assigned_later %y %y (%d)\n", v.n, v.m, k);
    v.n = 7;
    v.m += 3;
    fail(x);
}
sub element_assigned_later(int x) {
    list<int> v = (x, 1);
    int k = v[0];
    on_exit printf("element_assigned_later %y (%d)\n", v, k);
    v[1] = 9;
    fail(x);
}
sub hashdecl_member_assigned_later(int x) {
    hash<HD> v = <HD>{"n": x};
    int k = v.n;
    on_error printf("hashdecl_member_assigned_later %y (%d)\n", v.n, k);
    v.n = 7;
    fail(x);
}
sub assigned_again(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_error printf("assigned_again %y (%d)\n", v.n, k);
    v = {"n": 8};
    fail(x);
}
sub changed_by_closure(int x) {
    hash<auto> v = {"n": x};
    code c = sub () { v.n += 1; };
    int k = v.n;
    on_error printf("changed_by_closure %y (%d)\n", v.n, k);
    c();
    fail(x);
}
sub change(reference<auto> r) {
    r.n = 11;
}
sub changed_by_reference(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    on_error printf("changed_by_reference %y (%d)\n", v.n, k);
    change(\v);
    fail(x);
}

# a handler that assigns the variable, and the function after it
sub assigned_by_handler(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    try {
        on_error v = {"n": 12};
        fail(x);
    } catch () {
    }
    printf("assigned_by_handler %y (%d)\n", v.n, k);
}
sub list_assigned_by_handler(int x) {
    list<int> v = (x, 1);
    int k = v[1];
    try {
        on_error v = (3, 4);
        fail(x);
    } catch () {
    }
    printf("list_assigned_by_handler %y (%d)\n", v[1], k);
}
# the index of a read, changed by a handler
sub index_assigned_by_handler(int x) {
    int i = 0;
    list<int> v = (7, 8);
    try {
        on_error i = 1;
        fail(x);
    } catch () {
    }
    printf("index_assigned_by_handler %y\n", v[i]);
}
sub read_in_catch(int x) {
    hash<auto> v = {"n": x};
    int k = v.n;
    try {
        on_error printf("read_in_catch handler %y\n", v.n);
        fail(x);
    } catch () {
        printf("read_in_catch %y (%d)\n", v.n, k);
    }
}

# the literal comes from a called function
hash<auto> sub make_hash(int x) {
    return {"n": x, "m": x + 1};
}
hash<string, int> sub make_typed_hash(int x) {
    return {"n": x, "m": x + 1};
}
list<int> sub make_list(int x) {
    return (x, x + 1);
}
hash<HD> sub make_hashdecl(int x) {
    return <HD>{"n": x, "s": "made"};
}
sub hash_from_call(int x) {
    hash<auto> v = make_hash(x);
    int k = v.n;
    on_exit printf("hash_from_call %y %y (%d)\n", v.n, v.m, k);
    fail(x);
}
sub typed_hash_from_call(int x) {
    hash<string, int> v = make_typed_hash(x);
    int k = v.n;
    on_error printf("typed_hash_from_call %y (%d)\n", v.m, k);
    fail(x);
}
sub list_from_call(int x) {
    list<int> v = make_list(x);
    int k = v[0];
    on_exit printf("list_from_call %y (%d)\n", v[1], k);
    fail(x);
}
sub hashdecl_from_call(int x) {
    hash<HD> v = make_hashdecl(x);
    int k = v.n;
    on_error printf("hashdecl_from_call %y (%d)\n", v.s, k);
    fail(x);
}

# a handler assigns another closure to the variable that the function calls after a catch
sub closure_assigned_by_handler(int x) {
    code c = int sub () { return 1; };
    int sum = 0;
    for (int i = 0; i < 3; ++i) {
        try {
            on_error c = int sub () { return 10; };
            fail(x);
        } catch () {
        }
        sum += c();
    }
    printf("closure_assigned_by_handler %d\n", sum);
}
sub hashdecl_closure_assigned_by_handler(int x) {
    code c = hash<HD> sub (int i) { return <HD>{"n": i}; };
    int sum = 0;
    for (int i = 0; i < 3; ++i) {
        hash<HD> v = c(i);
        sum += v.n;
        try {
            on_error c = hash<HD> sub (int i) { return <HD>{"n": i * 100}; };
            fail(x);
        } catch () {
        }
    }
    printf("hashdecl_closure_assigned_by_handler %d\n", sum);
}

# a handler calls the closure that the function called before
sub closure_called_by_handler(int x) {
    code c = int sub (int i) { return i + 1; };
    int k = c(x);
    on_exit printf("closure_called_by_handler %d (%d)\n", c(x), k);
    fail(x);
}

# hashdecls and flags with int, float and bool values only
hashdecl Point {
    int x = 0;
    int y = 0;
}
sub point(int x) {
    hash<Point> v = <Point>{"x": x, "y": 3};
    int k = v.x;
    on_error printf("point %y %y (%d)\n", v.x, v.y, k);
    fail(x);
}
sub flags(int x) {
    hash<auto> v = {"started": False, "done": False};
    v.started = True;
    on_exit printf("flags %y %y\n", v.started, v.done);
    fail(x);
    v.done = True;
}

class C {
    method(int x) {
        hash<auto> v = {"n": x};
        int k = v.n;
        on_error printf("method %y (%d)\n", v.n, k);
        fail(x);
    }

    static static_method(int x) {
        list<int> v = (x, 6);
        int k = v[0];
        on_exit printf("static_method %y (%d)\n", v[1], k);
        fail(x);
    }
}

sub run(code c) {
    try {
        c(5);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s%s\n", ex.err, ex.desc, ex.next ? " and " + ex.next.err : "");
    }
}

C obj();
list<code> tests = (
    \hash_auto_error(), \hash_auto_exit(), \hash_typed_error(), \hash_typed_exit(), \hash_string_error(),
    \hash_float_error(), \hash_bool_error(), \list_error(), \list_exit(), \list_string_error(), \hashdecl_error(),
    \hashdecl_exit(), \nested_hash_error(), \nested_typed_error(), \nested_list_error(), \nested_hashdecl_error(),
    \whole_hash(), \whole_list(), \whole_hashdecl(), \normal_exit(), \normal_exit_with_error_handler(), \success(),
    \normal_exit_two_kinds(), \normal_exit_three_kinds(), \normal_exit_number(),
    \success_with_error_handler(), \several_handlers(), \nested_handler(), \in_loop(), \around_loop(), \rethrown(),
    \thrown_here(), \thrown_below(), \member_assigned(), \member_assigned_later(), \element_assigned_later(),
    \hashdecl_member_assigned_later(), \assigned_again(), \changed_by_closure(), \changed_by_reference(),
    \hash_from_call(), \typed_hash_from_call(), \list_from_call(), \hashdecl_from_call(), \point(), \flags(),
    \closure_assigned_by_handler(), \hashdecl_closure_assigned_by_handler(), \closure_called_by_handler(),
    \assigned_by_handler(), \list_assigned_by_handler(), \index_assigned_by_handler(), \read_in_catch(),
    \obj.method(), \C::static_method(),
);
map run($1), tests;

# what the handlers must give back when an exception leaves the function, checked by the caller
our Mutex lock();
our int used = 0;
our int handler_runs = 0;
sub unlocks(int x) {
    hash<auto> v = {"n": x};
    if (v.n > 9) {
        return;
    }
    lock.lock();
    on_exit {
        ++handler_runs;
        lock.unlock();
        printf("unlocks %y\n", v.n);
    }
    fail(x);
}
sub gives_back_on_exit(int x) {
    hash<auto> v = {"n": x};
    used += v.n;
    on_exit {
        ++handler_runs;
        used -= v.n;
    }
    fail(x);
}
sub gives_back_on_error(int x) {
    list<int> v = (x, x * 2);
    used += v[0];
    on_error {
        ++handler_runs;
        used -= v[0];
    }
    fail(x);
}
# the handler runs also if it reads the local only in a branch that is not taken
sub reads_in_branch(int x) {
    hash<string, int> v = {"n": x};
    int k = v.n;
    on_error {
        ++handler_runs;
        if (k > 100) {
            printf("not run %y\n", v.n);
        }
    }
    fail(x);
}
class Account {
    public {
        int count = 0;
    }

    method(int x) {
        hash<auto> v = {"n": x, "key": "k"};
        count += v.n;
        on_exit {
            ++handler_runs;
            count -= v.n;
        }
        fail(x);
    }
}
sub state(string label, code c, int x) {
    used = 0;
    handler_runs = 0;
    string err = "none";
    try {
        c(x);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err + (ex.next ? " and " + ex.next.err : "");
    }
    bool held = lock.trylock() != 0;
    lock.unlock();
    printf("state %s(%d): handler runs %d, used %d, lock %s, exception %s\n", label, x, handler_runs, used,
        held ? "held" : "free", err);
}
# the old value of a global variable is restored
our hash<auto> config = {"mode": "old"};
sub rolls_back(int x) {
    hash<auto> v = {"old": config.mode, "n": x};
    config.mode = "new " + v.n;
    on_error {
        ++handler_runs;
        config.mode = v.old;
    }
    fail(x);
}
# handlers in nested blocks, each with a local of its own
sub nested_blocks(int x) {
    hash<string, int> v = {"n": x};
    used += v.n;
    on_exit {
        ++handler_runs;
        used -= v.n;
    }
    if (v.n < 10) {
        list<int> w = (x, 3);
        used += w[1];
        on_error {
            ++handler_runs;
            used -= w[1];
        }
        {
            hash<auto> u = {"n": 4};
            used += u.n;
            on_exit {
                ++handler_runs;
                used -= u.n;
            }
            fail(x);
        }
        used -= w[1];
    }
}
# a loop that runs long enough to be compiled while it runs
sub long_loop(int x) {
    hash<string, int> v = {"n": x, "m": 2};
    int sum = 0;
    on_exit {
        ++handler_runs;
        printf("long_loop %y %y (%d)\n", v.n, v.m, sum);
    }
    for (int i = 0; i < 20000; ++i) {
        sum += v.m;
    }
    fail(x);
}
Account account();
foreach int x in (0, 5) {
    state("unlocks", \unlocks(), x);
    state("gives_back_on_exit", \gives_back_on_exit(), x);
    state("gives_back_on_error", \gives_back_on_error(), x);
    state("reads_in_branch", \reads_in_branch(), x);
    state("method", \account.method(), x);
    printf("account %d\n", account.count);
    state("rolls_back", \rolls_back(), x);
    printf("config %s\n", config.mode);
    config.mode = "old";
    state("nested_blocks", \nested_blocks(), x);
    state("long_loop", \long_loop(), x);
    state("closure", sub (int y) {
        hash<auto> v = {"n": y};
        used += v.n;
        on_exit {
            ++handler_runs;
            used -= v.n;
        }
        fail(y);
    }, x);
}

# closures called often enough to be compiled: every call gives the same result
sub hot(string label, code c) {
    hash<string, int> results;
    for (int i = 0; i < 3000; ++i) {
        string r = c(5);
        if (!results.hasKey(r)) {
            results{r} = i;
        }
    }
    printf("hot %s: %y\n", label, results);
}
hot("hash", string sub (int x) {
    string rv = "";
    code c = sub (int y) {
        hash<auto> v = {"n": y};
        int k = v.n;
        on_error rv = sprintf("%y %d", v.n, k);
        fail(y);
    };
    try {
        c(x);
    } catch () {
    }
    return rv;
});
hot("list", string sub (int x) {
    string rv = "";
    code c = sub (int y) {
        list<int> v = (y, 6);
        int k = v[0];
        on_exit rv = sprintf("%y %d", v, k);
        fail(y);
    };
    try {
        c(x);
    } catch () {
    }
    return rv;
});
