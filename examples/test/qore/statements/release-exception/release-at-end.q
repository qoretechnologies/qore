#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the end of a statement or a block that releases a value whose destructor raises an exception, in a block with handlers
# (qore#9915); release-exception.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the arguments are the number of rounds and, for native code, "native", which leaves out the forms that
# are compared in the interpreters only

%modern
%disable-all-warnings

our string got = "";
our Mutex m();
our auto g;

class D {
    private {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        got += "~" + n + " ";
        throw "D" + n;
    }

    int val() {
        return 1;
    }
}

class E {
}

class M {
    public {
        auto d;
    }

    D get() {
        return new D("v");
    }

    static D make() {
        return new D("v");
    }
}

sub out(string s) {
    got += s + " ";
}

D sub mk() {
    return new D("v");
}

D sub mkn(string n) {
    return new D(n);
}
int sub take(auto v) {
    return 1;
}

# the end of a catch block, which releases the argument of the exception
sub catch_end_late() {
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        take(1);
    }
    on_exit out("late");
    out("after");
}

sub catch_end_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        take(1);
    }
}

sub catch_end_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        take(1);
    }
    out("after");
}

sub catch_end_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            take(1);
        }
    }
    out("after");
}

sub catch_end_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            take(1);
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_end_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            take(1);
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_unnamed_late() {
    try {
        throw "T", "t", new D("v");
    } catch () {
        take(1);
    }
    on_exit out("late");
    out("after");
}

sub catch_unnamed_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t", new D("v");
    } catch () {
        take(1);
    }
}

sub catch_unnamed_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        throw "T", "t", new D("v");
    } catch () {
        take(1);
    }
    out("after");
}

sub catch_unnamed_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            throw "T", "t", new D("v");
        } catch () {
            take(1);
        }
    }
    out("after");
}

sub catch_unnamed_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            throw "T", "t", new D("v");
        } catch () {
            take(1);
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_unnamed_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            throw "T", "t", new D("v");
        } catch () {
            take(1);
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_assigned_late() {
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        ex = <ExceptionInfo>{};
    }
    on_exit out("late");
    out("after");
}

sub catch_assigned_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        ex = <ExceptionInfo>{};
    }
}

sub catch_assigned_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        ex = <ExceptionInfo>{};
    }
    out("after");
}

sub catch_assigned_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            ex = <ExceptionInfo>{};
        }
    }
    out("after");
}

sub catch_assigned_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            ex = <ExceptionInfo>{};
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_assigned_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            ex = <ExceptionInfo>{};
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_removed_late() {
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        remove ex.arg;
    }
    on_exit out("late");
    out("after");
}

sub catch_removed_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        remove ex.arg;
    }
}

sub catch_removed_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        remove ex.arg;
    }
    out("after");
}

sub catch_removed_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            remove ex.arg;
        }
    }
    out("after");
}

sub catch_removed_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            remove ex.arg;
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_removed_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            remove ex.arg;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_rethrown_late() {
    try {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        out(ex.err);
    }
    on_exit out("late");
    out("after");
}

sub catch_rethrown_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        out(ex.err);
    }
}

sub catch_rethrown_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        out(ex.err);
    }
    out("after");
}

sub catch_rethrown_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            out(ex.err);
        }
    }
    out("after");
}

sub catch_rethrown_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            out(ex.err);
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_rethrown_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                rethrow;
            }
        } catch (hash<ExceptionInfo> ex) {
            out(ex.err);
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_local_late() {
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        auto x = mk();
    }
    on_exit out("late");
    out("after");
}

sub catch_local_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        auto x = mk();
    }
}

sub catch_local_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        auto x = mk();
    }
    out("after");
}

sub catch_local_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            throw "T", "t";
        } catch (hash<ExceptionInfo> ex) {
            auto x = mk();
        }
    }
    out("after");
}

sub catch_local_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            throw "T", "t";
        } catch (hash<ExceptionInfo> ex) {
            auto x = mk();
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_local_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            throw "T", "t";
        } catch (hash<ExceptionInfo> ex) {
            auto x = mk();
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

# a break, continue or return out of a catch block
sub catch_break_late() {
    while (True) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
    }
    on_exit out("late");
    out("after");
}

sub catch_break_lock() {
    m.lock();
    on_exit m.unlock();
    while (True) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
    }
}

sub catch_break_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    while (True) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
    }
    out("after");
}

sub catch_break_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        while (True) {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                break;
            }
        }
    }
    out("after");
}

sub catch_break_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        while (True) {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                break;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_break_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        while (True) {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                break;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_continue_late() {
    foreach auto i in ((1, 2)) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            continue;
        }
    }
    on_exit out("late");
    out("after");
}

sub catch_continue_lock() {
    m.lock();
    on_exit m.unlock();
    foreach auto i in ((1, 2)) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            continue;
        }
    }
}

sub catch_continue_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    foreach auto i in ((1, 2)) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            continue;
        }
    }
    out("after");
}

sub catch_continue_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        foreach auto i in ((1, 2)) {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                continue;
            }
        }
    }
    out("after");
}

sub catch_continue_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        foreach auto i in ((1, 2)) {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                continue;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_continue_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        foreach auto i in ((1, 2)) {
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                continue;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_return_late() {
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        return;
    }
    on_exit out("late");
    out("after");
}

sub catch_return_lock() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        return;
    }
}

sub catch_return_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    try {
        throw "T", "t", new D("v");
    } catch (hash<ExceptionInfo> ex) {
        return;
    }
    out("after");
}

sub catch_return_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
    }
    out("after");
}

sub catch_return_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_return_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_break_exit_late() {
    while (True) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
    }
    on_exit out("late");
    out("after");
}

sub catch_break_exit_lock() {
    m.lock();
    on_exit m.unlock();
    while (True) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
    }
}

sub catch_break_exit_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    while (True) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            break;
        }
    }
    out("after");
}

sub catch_break_exit_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        while (True) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                break;
            }
        }
    }
    out("after");
}

sub catch_break_exit_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        while (True) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                break;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_break_exit_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        while (True) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                break;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_continue_exit_late() {
    foreach auto i in ((1, 2)) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch () {
            continue;
        }
    }
    on_exit out("late");
    out("after");
}

sub catch_continue_exit_lock() {
    m.lock();
    on_exit m.unlock();
    foreach auto i in ((1, 2)) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch () {
            continue;
        }
    }
}

sub catch_continue_exit_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    foreach auto i in ((1, 2)) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch () {
            continue;
        }
    }
    out("after");
}

sub catch_continue_exit_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        foreach auto i in ((1, 2)) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch () {
                continue;
            }
        }
    }
    out("after");
}

sub catch_continue_exit_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        foreach auto i in ((1, 2)) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch () {
                continue;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_continue_exit_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        foreach auto i in ((1, 2)) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch () {
                continue;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub catch_return_exit_late() {
    while (True) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
    }
    on_exit out("late");
    out("after");
}

sub catch_return_exit_lock() {
    m.lock();
    on_exit m.unlock();
    while (True) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
    }
}

sub catch_return_exit_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    while (True) {
        on_exit out("e");
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
    }
    out("after");
}

sub catch_return_exit_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        while (True) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                return;
            }
        }
    }
    out("after");
}

sub catch_return_exit_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        while (True) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                return;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub catch_return_exit_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        while (True) {
            on_exit out("e");
            try {
                throw "T", "t", new D("v");
            } catch (hash<ExceptionInfo> ex) {
                return;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

# a map statement, and a predicate or a fold that gives an object
sub map_list_late() {
    map take($1), (new D("v"), 1);
    on_exit out("late");
    out("after");
}

sub map_list_lock() {
    m.lock();
    on_exit m.unlock();
    map take($1), (new D("v"), 1);
}

sub map_list_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    map take($1), (new D("v"), 1);
    out("after");
}

sub map_list_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        map take($1), (new D("v"), 1);
    }
    out("after");
}

sub map_list_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        map take($1), (new D("v"), 1);
        on_exit out("late");
        out("next");
    }
}

sub map_list_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        map take($1), (new D("v"), 1);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub map_iterator_late() {
    map take($1), new ListIterator((new D("v"), 1));
    on_exit out("late");
    out("after");
}

sub map_iterator_lock() {
    m.lock();
    on_exit m.unlock();
    map take($1), new ListIterator((new D("v"), 1));
}

sub map_iterator_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    map take($1), new ListIterator((new D("v"), 1));
    out("after");
}

sub map_iterator_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        map take($1), new ListIterator((new D("v"), 1));
    }
    out("after");
}

sub map_iterator_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        map take($1), new ListIterator((new D("v"), 1));
        on_exit out("late");
        out("next");
    }
}

sub map_iterator_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        map take($1), new ListIterator((new D("v"), 1));
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub map_nested_late() {
    map take($1), (map mk(), (1, 2));
    on_exit out("late");
    out("after");
}

sub map_nested_lock() {
    m.lock();
    on_exit m.unlock();
    map take($1), (map mk(), (1, 2));
}

sub map_nested_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    map take($1), (map mk(), (1, 2));
    out("after");
}

sub map_nested_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        map take($1), (map mk(), (1, 2));
    }
    out("after");
}

sub map_nested_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        map take($1), (map mk(), (1, 2));
        on_exit out("late");
        out("next");
    }
}

sub map_nested_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        map take($1), (map mk(), (1, 2));
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub map_condition_late() {
    auto y = (map 1, (1, 2), mk());
    on_exit out("late");
    out("after");
}

sub map_condition_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (map 1, (1, 2), mk());
}

sub map_condition_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (map 1, (1, 2), mk());
    out("after");
}

sub map_condition_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (map 1, (1, 2), mk());
    }
    out("after");
}

sub map_condition_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (map 1, (1, 2), mk());
        on_exit out("late");
        out("next");
    }
}

sub map_condition_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (map 1, (1, 2), mk());
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub map_condition_iterator_late() {
    auto y = (map 1, new ListIterator((1, 2)), mk());
    on_exit out("late");
    out("after");
}

sub map_condition_iterator_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (map 1, new ListIterator((1, 2)), mk());
}

sub map_condition_iterator_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (map 1, new ListIterator((1, 2)), mk());
    out("after");
}

sub map_condition_iterator_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (map 1, new ListIterator((1, 2)), mk());
    }
    out("after");
}

sub map_condition_iterator_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (map 1, new ListIterator((1, 2)), mk());
        on_exit out("late");
        out("next");
    }
}

sub map_condition_iterator_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (map 1, new ListIterator((1, 2)), mk());
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub map_hash_condition_late() {
    auto y = (map {$1.toString(): 1}, (1, 2), mk());
    on_exit out("late");
    out("after");
}

sub map_hash_condition_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (map {$1.toString(): 1}, (1, 2), mk());
}

sub map_hash_condition_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (map {$1.toString(): 1}, (1, 2), mk());
    out("after");
}

sub map_hash_condition_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (map {$1.toString(): 1}, (1, 2), mk());
    }
    out("after");
}

sub map_hash_condition_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (map {$1.toString(): 1}, (1, 2), mk());
        on_exit out("late");
        out("next");
    }
}

sub map_hash_condition_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (map {$1.toString(): 1}, (1, 2), mk());
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub select_condition_late() {
    auto y = (select (1, 2), mk());
    on_exit out("late");
    out("after");
}

sub select_condition_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (select (1, 2), mk());
}

sub select_condition_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (select (1, 2), mk());
    out("after");
}

sub select_condition_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (select (1, 2), mk());
    }
    out("after");
}

sub select_condition_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (select (1, 2), mk());
        on_exit out("late");
        out("next");
    }
}

sub select_condition_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (select (1, 2), mk());
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub select_logical_late() {
    auto y = (select (1, 2), (mk() && True));
    on_exit out("late");
    out("after");
}

sub select_logical_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (select (1, 2), (mk() && True));
}

sub select_logical_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (select (1, 2), (mk() && True));
    out("after");
}

sub select_logical_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (select (1, 2), (mk() && True));
    }
    out("after");
}

sub select_logical_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (select (1, 2), (mk() && True));
        on_exit out("late");
        out("next");
    }
}

sub select_logical_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (select (1, 2), (mk() && True));
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub all_condition_late() {
    auto y = (all mk(), (1, 2));
    on_exit out("late");
    out("after");
}

sub all_condition_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (all mk(), (1, 2));
}

sub all_condition_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (all mk(), (1, 2));
    out("after");
}

sub all_condition_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (all mk(), (1, 2));
    }
    out("after");
}

sub all_condition_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (all mk(), (1, 2));
        on_exit out("late");
        out("next");
    }
}

sub all_condition_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (all mk(), (1, 2));
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub takewhile_condition_late() {
    auto y = (takewhile mk(), (1, 2));
    on_exit out("late");
    out("after");
}

sub takewhile_condition_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (takewhile mk(), (1, 2));
}

sub takewhile_condition_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto y = (takewhile mk(), (1, 2));
    out("after");
}

sub takewhile_condition_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        auto y = (takewhile mk(), (1, 2));
    }
    out("after");
}

sub takewhile_condition_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (takewhile mk(), (1, 2));
        on_exit out("late");
        out("next");
    }
}

sub takewhile_condition_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (takewhile mk(), (1, 2));
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub fold_left_late() {
    auto y = (foldl mk(), (1, 2, 3));
    y = 1;
    on_exit out("late");
    out("after");
}

sub fold_left_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (foldl mk(), (1, 2, 3));
    y = 1;
}

sub fold_left_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (foldl mk(), (1, 2, 3));
        y = 1;
        on_exit out("late");
        out("next");
    }
}

sub fold_left_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (foldl mk(), (1, 2, 3));
        y = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub fold_right_late() {
    auto y = (foldr mk(), (1, 2, 3));
    y = 1;
    on_exit out("late");
    out("after");
}

sub fold_right_lock() {
    m.lock();
    on_exit m.unlock();
    auto y = (foldr mk(), (1, 2, 3));
    y = 1;
}

sub fold_right_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto y = (foldr mk(), (1, 2, 3));
        y = 1;
        on_exit out("late");
        out("next");
    }
}

sub fold_right_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        auto y = (foldr mk(), (1, 2, 3));
        y = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

# the variable of a loop
sub for_end_late() {
    int i = 0;
    for (auto w = mk(); i < 1; ++i) {
        out("w");
    }
    on_exit out("late");
    out("after");
}

sub for_end_lock() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    for (auto w = mk(); i < 1; ++i) {
        out("w");
    }
}

sub for_end_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    int i = 0;
    for (auto w = mk(); i < 1; ++i) {
        out("w");
    }
    out("after");
}

sub for_end_block() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    {
        on_exit out("inner");
        for (auto w = mk(); i < 1; ++i) {
            out("w");
        }
    }
    out("after");
}

sub for_end_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        int i = 0;
        for (auto w = mk(); i < 1; ++i) {
            out("w");
        }
        on_exit out("late");
        out("next");
    }
}

sub for_end_try() {
    m.lock();
    on_exit m.unlock();
    try {
        int i = 0;
        on_error out("error");
        for (auto w = mk(); i < 1; ++i) {
            out("w");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub for_break_late() {
    for (auto w = mk(); True; ) {
        break;
    }
    on_exit out("late");
    out("after");
}

sub for_break_lock() {
    m.lock();
    on_exit m.unlock();
    for (auto w = mk(); True; ) {
        break;
    }
}

sub for_break_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    for (auto w = mk(); True; ) {
        break;
    }
    out("after");
}

sub for_break_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        for (auto w = mk(); True; ) {
            break;
        }
    }
    out("after");
}

sub for_break_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        for (auto w = mk(); True; ) {
            break;
        }
        on_exit out("late");
        out("next");
    }
}

sub for_break_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        for (auto w = mk(); True; ) {
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub for_return_late() {
    for (auto w = mk(); True; ) {
        return;
    }
    on_exit out("late");
    out("after");
}

sub for_return_lock() {
    m.lock();
    on_exit m.unlock();
    for (auto w = mk(); True; ) {
        return;
    }
}

sub for_return_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    for (auto w = mk(); True; ) {
        return;
    }
    out("after");
}

sub for_return_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        for (auto w = mk(); True; ) {
            return;
        }
    }
    out("after");
}

sub for_return_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        for (auto w = mk(); True; ) {
            return;
        }
        on_exit out("late");
        out("next");
    }
}

sub for_return_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        for (auto w = mk(); True; ) {
            return;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub while_end_late() {
    int i = 0;
    while (auto w = (i++ ? NOTHING : mk())) {
        out("w");
    }
    on_exit out("late");
    out("after");
}

sub while_end_lock() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    while (auto w = (i++ ? NOTHING : mk())) {
        out("w");
    }
}

sub while_end_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    int i = 0;
    while (auto w = (i++ ? NOTHING : mk())) {
        out("w");
    }
    out("after");
}

sub while_end_block() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    {
        on_exit out("inner");
        while (auto w = (i++ ? NOTHING : mk())) {
            out("w");
        }
    }
    out("after");
}

sub while_end_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        int i = 0;
        while (auto w = (i++ ? NOTHING : mk())) {
            out("w");
        }
        on_exit out("late");
        out("next");
    }
}

sub while_end_try() {
    m.lock();
    on_exit m.unlock();
    try {
        int i = 0;
        on_error out("error");
        while (auto w = (i++ ? NOTHING : mk())) {
            out("w");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub while_break_late() {
    while (auto w = mk()) {
        break;
    }
    on_exit out("late");
    out("after");
}

sub while_break_lock() {
    m.lock();
    on_exit m.unlock();
    while (auto w = mk()) {
        break;
    }
}

sub while_break_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    while (auto w = mk()) {
        break;
    }
    out("after");
}

sub while_break_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        while (auto w = mk()) {
            break;
        }
    }
    out("after");
}

sub while_break_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        while (auto w = mk()) {
            break;
        }
        on_exit out("late");
        out("next");
    }
}

sub while_break_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        while (auto w = mk()) {
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub while_break_typed_late() {
    while (D w = mk()) {
        break;
    }
    on_exit out("late");
    out("after");
}

sub while_break_typed_lock() {
    m.lock();
    on_exit m.unlock();
    while (D w = mk()) {
        break;
    }
}

sub while_break_typed_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    while (D w = mk()) {
        break;
    }
    out("after");
}

sub while_break_typed_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        while (D w = mk()) {
            break;
        }
    }
    out("after");
}

sub while_break_typed_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        while (D w = mk()) {
            break;
        }
        on_exit out("late");
        out("next");
    }
}

sub while_break_typed_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        while (D w = mk()) {
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

# a continue out of a switch statement, which releases its value
sub switch_continue_late() {
    int i = 0;
    while (i++ < 2) {
        switch (mk()) {
            default:
            continue;
        }
    }
    on_exit out("late");
    out("after");
}

sub switch_continue_lock() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    while (i++ < 2) {
        switch (mk()) {
            default:
            continue;
        }
    }
}

sub switch_continue_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    int i = 0;
    while (i++ < 2) {
        switch (mk()) {
            default:
            continue;
        }
    }
    out("after");
}

sub switch_continue_block() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    {
        on_exit out("inner");
        while (i++ < 2) {
            switch (mk()) {
                default:
                continue;
            }
        }
    }
    out("after");
}

sub switch_continue_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        int i = 0;
        while (i++ < 2) {
            switch (mk()) {
                default:
                continue;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub switch_continue_try() {
    m.lock();
    on_exit m.unlock();
    try {
        int i = 0;
        on_error out("error");
        while (i++ < 2) {
            switch (mk()) {
                default:
                continue;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub switch_continue_exit_late() {
    int i = 0;
    while (i++ < 2) {
        on_exit out("e");
        switch (mk()) {
            default:
            continue;
        }
    }
    on_exit out("late");
    out("after");
}

sub switch_continue_exit_lock() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    while (i++ < 2) {
        on_exit out("e");
        switch (mk()) {
            default:
            continue;
        }
    }
}

sub switch_continue_exit_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    int i = 0;
    while (i++ < 2) {
        on_exit out("e");
        switch (mk()) {
            default:
            continue;
        }
    }
    out("after");
}

sub switch_continue_exit_block() {
    m.lock();
    on_exit m.unlock();
    int i = 0;
    {
        on_exit out("inner");
        while (i++ < 2) {
            on_exit out("e");
            switch (mk()) {
                default:
                continue;
            }
        }
    }
    out("after");
}

sub switch_continue_exit_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        int i = 0;
        while (i++ < 2) {
            on_exit out("e");
            switch (mk()) {
                default:
                continue;
            }
        }
        on_exit out("late");
        out("next");
    }
}

sub switch_continue_exit_try() {
    m.lock();
    on_exit m.unlock();
    try {
        int i = 0;
        on_error out("error");
        while (i++ < 2) {
            on_exit out("e");
            switch (mk()) {
                default:
                continue;
            }
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

# statements in code that runs while another exception leaves the function, or while it is handled
sub map_list_in_exit() {
    m.lock();
    on_exit m.unlock();
    on_exit {
        map take($1), (new D("v"), 1);
        out("handler");
    }
    throw "T", "t";
}

sub map_list_in_error() {
    on_exit out("last");
    on_error {
        map take($1), (new D("v"), 1);
        out("handler");
    }
    {
        on_exit out("inner");
        throw "T", "t";
    }
}

sub map_list_in_catch() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        map take($1), (new D("v"), 1);
        out("handler " + ex.err);
    }
    out("after");
}

sub catch_end_in_exit() {
    m.lock();
    on_exit m.unlock();
    on_exit {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            take(1);
        }
        out("handler");
    }
    throw "T", "t";
}

sub catch_end_in_error() {
    on_exit out("last");
    on_error {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            take(1);
        }
        out("handler");
    }
    {
        on_exit out("inner");
        throw "T", "t";
    }
}

sub catch_end_in_catch() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        try {
            throw "T", "t", new D("v");
        } catch (hash<ExceptionInfo> ex) {
            take(1);
        }
        out("handler " + ex.err);
    }
    out("after");
}

sub assign_in_exit() {
    m.lock();
    on_exit m.unlock();
    on_exit {
        auto x = mk();
        x = 1;
        out("handler");
    }
    throw "T", "t";
}

sub assign_in_error() {
    on_exit out("last");
    on_error {
        auto x = mk();
        x = 1;
        out("handler");
    }
    {
        on_exit out("inner");
        throw "T", "t";
    }
}

sub assign_in_catch() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        auto x = mk();
        x = 1;
        out("handler " + ex.err);
    }
    out("after");
}

sub call_in_exit() {
    m.lock();
    on_exit m.unlock();
    on_exit {
        take(mk());
        out("handler");
    }
    throw "T", "t";
}

sub call_in_error() {
    on_exit out("last");
    on_error {
        take(mk());
        out("handler");
    }
    {
        on_exit out("inner");
        throw "T", "t";
    }
}

sub call_in_catch() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        take(mk());
        out("handler " + ex.err);
    }
    out("after");
}

sub loop_in_exit() {
    m.lock();
    on_exit m.unlock();
    on_exit {
        foreach auto i in ((1, 2)) {
            take(i);
        }
        out("handler");
    }
    throw "T", "t";
}

sub loop_in_error() {
    on_exit out("last");
    on_error {
        foreach auto i in ((1, 2)) {
            take(i);
        }
        out("handler");
    }
    {
        on_exit out("inner");
        throw "T", "t";
    }
}

sub loop_in_catch() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        foreach auto i in ((1, 2)) {
            take(i);
        }
        out("handler " + ex.err);
    }
    out("after");
}

sub quiet_in_exit() {
    m.lock();
    on_exit m.unlock();
    on_exit {
        auto x = new E();
        x = 1;
        map take($1), (new E(), 1);
        out("handler");
    }
    throw "T", "t";
}

sub quiet_in_error() {
    on_exit out("last");
    on_error {
        auto x = new E();
        x = 1;
        map take($1), (new E(), 1);
        out("handler");
    }
    {
        on_exit out("inner");
        throw "T", "t";
    }
}

sub quiet_in_catch() {
    m.lock();
    on_exit m.unlock();
    try {
        throw "T", "t";
    } catch (hash<ExceptionInfo> ex) {
        auto x = new E();
        x = 1;
        map take($1), (new E(), 1);
        out("handler " + ex.err);
    }
    out("after");
}

hash<string, code> forms = {
    "catch_end_late": \catch_end_late(),
    "catch_end_lock": \catch_end_lock(),
    "catch_end_all": \catch_end_all(),
    "catch_end_block": \catch_end_block(),
    "catch_end_loop": \catch_end_loop(),
    "catch_end_try": \catch_end_try(),
    "catch_unnamed_late": \catch_unnamed_late(),
    "catch_unnamed_lock": \catch_unnamed_lock(),
    "catch_unnamed_all": \catch_unnamed_all(),
    "catch_unnamed_block": \catch_unnamed_block(),
    "catch_unnamed_loop": \catch_unnamed_loop(),
    "catch_unnamed_try": \catch_unnamed_try(),
    "catch_assigned_late": \catch_assigned_late(),
    "catch_assigned_lock": \catch_assigned_lock(),
    "catch_assigned_all": \catch_assigned_all(),
    "catch_assigned_block": \catch_assigned_block(),
    "catch_assigned_loop": \catch_assigned_loop(),
    "catch_assigned_try": \catch_assigned_try(),
    "catch_removed_late": \catch_removed_late(),
    "catch_removed_lock": \catch_removed_lock(),
    "catch_removed_all": \catch_removed_all(),
    "catch_removed_block": \catch_removed_block(),
    "catch_removed_loop": \catch_removed_loop(),
    "catch_removed_try": \catch_removed_try(),
    "catch_rethrown_late": \catch_rethrown_late(),
    "catch_rethrown_lock": \catch_rethrown_lock(),
    "catch_rethrown_all": \catch_rethrown_all(),
    "catch_rethrown_block": \catch_rethrown_block(),
    "catch_rethrown_loop": \catch_rethrown_loop(),
    "catch_rethrown_try": \catch_rethrown_try(),
    "catch_local_late": \catch_local_late(),
    "catch_local_lock": \catch_local_lock(),
    "catch_local_all": \catch_local_all(),
    "catch_local_block": \catch_local_block(),
    "catch_local_loop": \catch_local_loop(),
    "catch_local_try": \catch_local_try(),
    "catch_break_late": \catch_break_late(),
    "catch_break_lock": \catch_break_lock(),
    "catch_break_all": \catch_break_all(),
    "catch_break_block": \catch_break_block(),
    "catch_break_loop": \catch_break_loop(),
    "catch_break_try": \catch_break_try(),
    "catch_continue_late": \catch_continue_late(),
    "catch_continue_lock": \catch_continue_lock(),
    "catch_continue_all": \catch_continue_all(),
    "catch_continue_block": \catch_continue_block(),
    "catch_continue_loop": \catch_continue_loop(),
    "catch_continue_try": \catch_continue_try(),
    "catch_return_late": \catch_return_late(),
    "catch_return_lock": \catch_return_lock(),
    "catch_return_all": \catch_return_all(),
    "catch_return_block": \catch_return_block(),
    "catch_return_loop": \catch_return_loop(),
    "catch_return_try": \catch_return_try(),
    "catch_break_exit_late": \catch_break_exit_late(),
    "catch_break_exit_lock": \catch_break_exit_lock(),
    "catch_break_exit_all": \catch_break_exit_all(),
    "catch_break_exit_block": \catch_break_exit_block(),
    "catch_break_exit_loop": \catch_break_exit_loop(),
    "catch_break_exit_try": \catch_break_exit_try(),
    "catch_continue_exit_late": \catch_continue_exit_late(),
    "catch_continue_exit_lock": \catch_continue_exit_lock(),
    "catch_continue_exit_all": \catch_continue_exit_all(),
    "catch_continue_exit_block": \catch_continue_exit_block(),
    "catch_continue_exit_loop": \catch_continue_exit_loop(),
    "catch_continue_exit_try": \catch_continue_exit_try(),
    "catch_return_exit_late": \catch_return_exit_late(),
    "catch_return_exit_lock": \catch_return_exit_lock(),
    "catch_return_exit_all": \catch_return_exit_all(),
    "catch_return_exit_block": \catch_return_exit_block(),
    "catch_return_exit_loop": \catch_return_exit_loop(),
    "catch_return_exit_try": \catch_return_exit_try(),
    "map_list_late": \map_list_late(),
    "map_list_lock": \map_list_lock(),
    "map_list_all": \map_list_all(),
    "map_list_block": \map_list_block(),
    "map_list_loop": \map_list_loop(),
    "map_list_try": \map_list_try(),
    "map_iterator_late": \map_iterator_late(),
    "map_iterator_lock": \map_iterator_lock(),
    "map_iterator_all": \map_iterator_all(),
    "map_iterator_block": \map_iterator_block(),
    "map_iterator_loop": \map_iterator_loop(),
    "map_iterator_try": \map_iterator_try(),
    "map_nested_late": \map_nested_late(),
    "map_nested_lock": \map_nested_lock(),
    "map_nested_all": \map_nested_all(),
    "map_nested_block": \map_nested_block(),
    "map_nested_loop": \map_nested_loop(),
    "map_nested_try": \map_nested_try(),
    "map_condition_late": \map_condition_late(),
    "map_condition_lock": \map_condition_lock(),
    "map_condition_all": \map_condition_all(),
    "map_condition_block": \map_condition_block(),
    "map_condition_loop": \map_condition_loop(),
    "map_condition_try": \map_condition_try(),
    "map_condition_iterator_late": \map_condition_iterator_late(),
    "map_condition_iterator_lock": \map_condition_iterator_lock(),
    "map_condition_iterator_all": \map_condition_iterator_all(),
    "map_condition_iterator_block": \map_condition_iterator_block(),
    "map_condition_iterator_loop": \map_condition_iterator_loop(),
    "map_condition_iterator_try": \map_condition_iterator_try(),
    "map_hash_condition_late": \map_hash_condition_late(),
    "map_hash_condition_lock": \map_hash_condition_lock(),
    "map_hash_condition_all": \map_hash_condition_all(),
    "map_hash_condition_block": \map_hash_condition_block(),
    "map_hash_condition_loop": \map_hash_condition_loop(),
    "map_hash_condition_try": \map_hash_condition_try(),
    "select_condition_late": \select_condition_late(),
    "select_condition_lock": \select_condition_lock(),
    "select_condition_all": \select_condition_all(),
    "select_condition_block": \select_condition_block(),
    "select_condition_loop": \select_condition_loop(),
    "select_condition_try": \select_condition_try(),
    "select_logical_late": \select_logical_late(),
    "select_logical_lock": \select_logical_lock(),
    "select_logical_all": \select_logical_all(),
    "select_logical_block": \select_logical_block(),
    "select_logical_loop": \select_logical_loop(),
    "select_logical_try": \select_logical_try(),
    "all_condition_late": \all_condition_late(),
    "all_condition_lock": \all_condition_lock(),
    "all_condition_all": \all_condition_all(),
    "all_condition_block": \all_condition_block(),
    "all_condition_loop": \all_condition_loop(),
    "all_condition_try": \all_condition_try(),
    "takewhile_condition_late": \takewhile_condition_late(),
    "takewhile_condition_lock": \takewhile_condition_lock(),
    "takewhile_condition_all": \takewhile_condition_all(),
    "takewhile_condition_block": \takewhile_condition_block(),
    "takewhile_condition_loop": \takewhile_condition_loop(),
    "takewhile_condition_try": \takewhile_condition_try(),
    "fold_left_late": \fold_left_late(),
    "fold_left_lock": \fold_left_lock(),
    "fold_left_loop": \fold_left_loop(),
    "fold_left_try": \fold_left_try(),
    "fold_right_late": \fold_right_late(),
    "fold_right_lock": \fold_right_lock(),
    "fold_right_loop": \fold_right_loop(),
    "fold_right_try": \fold_right_try(),
    "for_end_late": \for_end_late(),
    "for_end_lock": \for_end_lock(),
    "for_end_all": \for_end_all(),
    "for_end_block": \for_end_block(),
    "for_end_loop": \for_end_loop(),
    "for_end_try": \for_end_try(),
    "for_break_late": \for_break_late(),
    "for_break_lock": \for_break_lock(),
    "for_break_all": \for_break_all(),
    "for_break_block": \for_break_block(),
    "for_break_loop": \for_break_loop(),
    "for_break_try": \for_break_try(),
    "for_return_late": \for_return_late(),
    "for_return_lock": \for_return_lock(),
    "for_return_all": \for_return_all(),
    "for_return_block": \for_return_block(),
    "for_return_loop": \for_return_loop(),
    "for_return_try": \for_return_try(),
    "while_end_late": \while_end_late(),
    "while_end_lock": \while_end_lock(),
    "while_end_all": \while_end_all(),
    "while_end_block": \while_end_block(),
    "while_end_loop": \while_end_loop(),
    "while_end_try": \while_end_try(),
    "while_break_late": \while_break_late(),
    "while_break_lock": \while_break_lock(),
    "while_break_all": \while_break_all(),
    "while_break_block": \while_break_block(),
    "while_break_loop": \while_break_loop(),
    "while_break_try": \while_break_try(),
    "while_break_typed_late": \while_break_typed_late(),
    "while_break_typed_lock": \while_break_typed_lock(),
    "while_break_typed_all": \while_break_typed_all(),
    "while_break_typed_block": \while_break_typed_block(),
    "while_break_typed_loop": \while_break_typed_loop(),
    "while_break_typed_try": \while_break_typed_try(),
    "switch_continue_late": \switch_continue_late(),
    "switch_continue_lock": \switch_continue_lock(),
    "switch_continue_all": \switch_continue_all(),
    "switch_continue_block": \switch_continue_block(),
    "switch_continue_loop": \switch_continue_loop(),
    "switch_continue_try": \switch_continue_try(),
    "switch_continue_exit_late": \switch_continue_exit_late(),
    "switch_continue_exit_lock": \switch_continue_exit_lock(),
    "switch_continue_exit_all": \switch_continue_exit_all(),
    "switch_continue_exit_block": \switch_continue_exit_block(),
    "switch_continue_exit_loop": \switch_continue_exit_loop(),
    "switch_continue_exit_try": \switch_continue_exit_try(),
    "map_list_in_exit": \map_list_in_exit(),
    "map_list_in_error": \map_list_in_error(),
    "map_list_in_catch": \map_list_in_catch(),
    "catch_end_in_exit": \catch_end_in_exit(),
    "catch_end_in_error": \catch_end_in_error(),
    "catch_end_in_catch": \catch_end_in_catch(),
    "assign_in_exit": \assign_in_exit(),
    "assign_in_error": \assign_in_error(),
    "assign_in_catch": \assign_in_catch(),
    "call_in_exit": \call_in_exit(),
    "call_in_error": \call_in_error(),
    "call_in_catch": \call_in_catch(),
    "loop_in_exit": \loop_in_exit(),
    "loop_in_error": \loop_in_error(),
    "loop_in_catch": \loop_in_catch(),
    "quiet_in_exit": \quiet_in_exit(),
    "quiet_in_error": \quiet_in_error(),
    "quiet_in_catch": \quiet_in_catch(),
};

int rounds = (ARGV[0] ?? "1").toInt();
bool native = ARGV[1] == "native";
for (int r = 0; r < rounds; ++r) {
    foreach hash<auto> i in (forms.pairIterator()) {
        # native code releases the values of these later: qore#9933 (switch_continue) and qore#9934 (the folds)
        if (native && i.key =~ /^(switch_continue|fold_(left|right)_try)/) {
            continue;
        }
        got = "";
        string e = "";
        code c = i.value;
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            *hash<ExceptionInfo> x = ex;
            while (x) {
                e += "!" + x.err;
                x = x.next;
            }
        }
        # the lock that a handler gives back
        string lock = m.trylock() ? "held" : "free";
        m.unlock();
        printf("%s: %s%s, %s\n", i.key, got, e, lock);
        try {
            g = 1;
        } catch () {
        }
    }
}
