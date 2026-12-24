#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# block exit handlers that change a local, seen by the handler itself, by a later handler, by the function after a catch
# and by a copy made before (qore#9848, qore#9875); handler-local-rows.qtest runs it in every execution mode, where its
# output must be that of the AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

our Mutex lock();
our int used = 0;
our int runs = 0;

hashdecl HD {
    int n = 0;
    string s = "s";
}

sub thr(int x) {
    if (x) {
        throw "ERR", "x";
    }
}

# seen by the handler
sub member(int x) { hash<auto> v = {"n": x}; int k = v.n; on_error { v.n = 9; printf("member %y (%d)\n", v.n, k); } thr(x); }
sub member_and_string(int x) { hash<auto> v = {"n": x, "s": "text"}; int k = v.n; on_error { v.n = 9; printf("member_and_string %y (%d)\n", v, k); } thr(x); }
sub typed_member(int x) { hash<string, int> v = {"n": x, "m": 1}; int k = v.n; on_error { v.m = 9; printf("typed_member %y (%d)\n", v, k); } thr(x); }
sub element(int x) { list<int> v = (x, 1); int k = v[0]; on_error { v[1] = 9; printf("element %y (%d)\n", v, k); } thr(x); }
sub hashdecl_member(int x) { hash<HD> v = <HD>{"n": x}; int k = v.n; on_error { v.n = 9; printf("hashdecl_member %y (%d)\n", v, k); } thr(x); }
sub member_twice(int x) { hash<auto> v = {"n": x}; int k = v.n; on_exit { v.n = v.n * 2; printf("member_twice %y (%d)\n", v.n, k); } thr(x); }
sub member_plus(int x) { hash<auto> v = {"n": x}; int k = v.n; on_error { v.n += 9; printf("member_plus %y (%d)\n", v.n, k); } thr(x); }
sub hash_plus(int x) { hash<auto> v = {"n": x}; int k = v.n; on_error { v += {"m": 2}; printf("hash_plus %y (%d)\n", v, k); } thr(x); }
sub unset_hash(int x) { hash<auto> v; on_error { v.n = 9; printf("unset_hash %y\n", v); } thr(x); }
sub variable_key(int x) { hash<auto> v = {"n": x}; string key = "k"; on_error { v{key} = 1; printf("variable_key %y\n", v); } thr(x); }
sub nested_member(int x) { hash<auto> v; on_error { v.a.b = 1; printf("nested_member %y\n", v); } thr(x); }
sub number_added(int x) { int v = x; int k = v + 1; on_error { v += 4; printf("number_added %y (%d)\n", v, k); } thr(x); }

# seen by a later handler
sub later_handler(int x) { hash<auto> v = {"n": x}; int k = v.n; on_exit printf("later_handler %y (%d)\n", v.n, k); on_error v.n = 9; thr(x); }
sub later_handler_same_value(int x) { hash<auto> v = {"n": x}; int k = v.n; on_exit printf("later_handler_same_value %y (%d)\n", v.n, k); on_error v.n = v.n + 0; thr(x); }
sub later_handler_list(int x) { list<int> v = (x, 1); int k = v[0]; on_exit printf("later_handler_list %y (%d)\n", v, k); on_error v[0] = 9; thr(x); }

# seen by the function after a catch
sub caught_member(int x) { hash<auto> v = {"n": x}; int k = v.n; try { on_error v.n = 9; thr(x); } catch () { } printf("caught_member %y (%d)\n", v.n, k); }
sub caught_element(int x) { list<int> v = (x, 1); int k = v[0]; try { on_error v[0] = 9; thr(x); } catch () { } printf("caught_element %y (%d)\n", v[0], k); }
sub caught_whole(int x) { hash<auto> v = {"n": x}; int k = v.n; try { on_error v = {"n": 9}; thr(x); } catch () { } printf("caught_whole %y (%d)\n", v.n, k); }
sub caught_number(int x) { int v = x; int k = v + 1; try { on_error v = 9; thr(x); } catch () { } printf("caught_number %y (%d)\n", v, k); }
sub caught_in_loop(int x) { hash<auto> v = {"n": x}; int sum = 0; for (int i = 0; i < 3; ++i) { try { on_error v.n += 1; thr(x); } catch () { } sum += v.n; } printf("caught_in_loop %y %d\n", v.n, sum); }
sub caught_and_read_in_catch(int x) { hash<auto> v = {"n": x}; int k = v.n; try { on_error v.n = 9; thr(x); } catch () { k = v.n + 1; } printf("caught_and_read_in_catch %d\n", k); }

# a copy made before the handler ran keeps its value
sub copy(int x) { hash<auto> v = {"n": x}; hash<auto> w = v; on_exit printf("copy %y %y\n", v, w); on_error v.n = 9; thr(x); }
sub copy_with_string(int x) { hash<auto> v = {"n": x, "s": "text" + x}; hash<auto> w = v; on_exit printf("copy_with_string %y %y\n", v, w); on_error v.n = 9; thr(x); }
sub copy_of_list(int x) { list<int> v = (x, 2); list<int> w = v; try { on_error v[1] = 9; thr(x); } catch () { } printf("copy_of_list %y %y\n", v, w); }

# what the handlers give back, with a change of the local before
sub gives_back(int x) {
    hash<auto> v = {"n": x};
    used += v.n;
    lock.lock();
    on_exit {
        ++runs;
        v.n = v.n * 2;
        used -= v.n / 2;
        lock.unlock();
    }
    thr(x);
}
sub gives_back_two_handlers(int x) {
    hash<auto> v = {"n": x, "s": "text"};
    used += v.n;
    on_exit {
        ++runs;
        used -= v.n;
    }
    on_error {
        ++runs;
        v.n = v.n + 0;
    }
    thr(x);
}

list<code> tests = (
    \member(), \member_and_string(), \typed_member(), \element(), \hashdecl_member(), \member_twice(), \member_plus(),
    \hash_plus(), \unset_hash(), \variable_key(), \nested_member(), \number_added(), \later_handler(),
    \later_handler_same_value(), \later_handler_list(), \caught_member(), \caught_element(), \caught_whole(),
    \caught_number(), \caught_in_loop(), \caught_and_read_in_catch(), \copy(), \copy_with_string(), \copy_of_list(),
    \gives_back(), \gives_back_two_handlers(),
);
int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach int x in (0, 5) {
        foreach code c in (tests) {
            used = runs = 0;
            string err = "none";
            try {
                c(x);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err + (ex.next ? " and " + ex.next.err : "");
            }
            bool held = lock.trylock() != 0;
            lock.unlock();
            printf("%d(%d): %s, used %d, runs %d, lock %s\n", $#, x, err, used, runs, held ? "held" : "free");
        }
    }
}
