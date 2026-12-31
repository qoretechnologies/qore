#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by background-class-lifetime.qtest: a background thread keeps the class of the code that started it, and a
# reference to a static method the classes of the type arguments; needs a debug build of the library, whose hooks are
# called by name

%modern

#! the time limit for each step, which ends at once in a normal run
const Limit = 60000;

our Counter done();
our int ran;

nothing sub work() {
    ++ran;
}

# a function has the receiver type of the method that calls it
sub start_thread() {
    done.inc();
    background sub () {
        on_exit done.dec();
        work();
    }();
}

class Plain {
    destructor() {
        start_thread();
    }
}

#! each thread of TwoThreads waits for its own queue
our list<Queue> queues = (new Queue(), new Queue());

sub start_waiting_thread(Queue queue) {
    done.inc();
    background sub () {
        on_exit done.dec();
        queue.get(Limit);
        work();
    }();
}

class TwoThreads {
    destructor() {
        map start_waiting_thread($1), queues;
    }
}

# the background expression is a call of a method of the class
class WithContext {
    private static nothing run() {
        on_exit done.dec();
        work();
    }
    destructor() {
        done.inc();
        background WithContext::run();
    }
}

class Box<T> {
    public {
        *T value;
    }
    # a static method, as a closure cannot capture an object that is being destroyed
    private static nothing run() {
        on_exit done.dec();
        # uses the type parameter, which the receiver type binds
        list<T> l();
        if (l.fullType() == "list<int>") {
            work();
        }
    }
    start() {
        done.inc();
        background Box<T>::run();
    }
}

# a reference to a static method keeps the receiver type of the method that makes it
class RefBox<T> {
    static string run() {
        list<T> l();
        return l.fullType();
    }
    static code getQualified() {
        return \RefBox::run();
    }
    static code getSimple() {
        return \run();
    }
    static string runWithArg(T value) {
        list<T> l();
        return value.fullType() + " " + l.fullType();
    }
    code getWithArg() {
        return \RefBox::runWithArg();
    }
}

# not generic itself, but its receiver type binds the type parameter of its base class
class IntBox inherits Box<int> {
    destructor() {
        start();
    }
}

#! deletes a Program with an object of the class, whose destructor starts a thread
nothing sub delete_program(string cls) {
    Program p(PO_NEW_STYLE);
    p.importClass(cls);
    p.parse(sprintf("%%modern\nour auto held;\nsub setup() { held = new %s(); }\n", cls), "child");
    p.callFunction("setup");
    delete p;
}

int sub declarations() {
    return call_function("dbg_live_type_declarations");
}

#! frees the retired declarations that nothing keeps
nothing sub free_retired() {
    # a declaration that keeps others is freed before them, a type by the scan after the one that finds it
    for (int i = 0; i < 6; ++i) {
        call_function("dbg_type_retirement_free");
    }
}

nothing sub wait_joined(int left = 0) {
    if (!call_function("dbg_wait_thread_counter_at_most", left, Limit)) {
        throw "PROBE-ERROR", "the thread did not end";
    }
}

# starts the reaper of threads and all that the first use of a class makes
delete_program("Plain");
wait_joined();

foreach string cls in ("Plain", "WithContext", "IntBox") {
    ran = 0;
    free_retired();
    int before = declarations();
    # the class is counted while the thread waits before its start: only the parameters of the thread keep it then
    call_function("dbg_hold_next_thread_start", Limit);
    delete_program(cls);
    if (!call_function("dbg_wait_thread_start_held", Limit)) {
        throw "PROBE-ERROR", "no thread was started";
    }
    int held = declarations();
    call_function("dbg_release_thread_start");
    if (done.waitForZero(Limit)) {
        throw "PROBE-ERROR", "the code of the thread did not run";
    }
    wait_joined();
    free_retired();
    printf("%s: ran=%d kept=%y released=%y\n", cls, ran, held > before, declarations() == before);

    # the thread is not started: an allocation fails when its parameters have taken their references to the types
    ran = 0;
    before = declarations();
    call_function("dbg_fail_background_start", 0);
    string err = "none";
    try {
        delete_program(cls);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    # the count that the code added for the thread
    done.dec();
    wait_joined();
    free_retired();
    printf("%s, failed start: %s ran=%d released=%y\n", cls, err, ran, declarations() == before);
}

# two threads of one class: each one keeps the class
{
    ran = 0;
    free_retired();
    int before = declarations();
    delete_program("TwoThreads");
    free_retired();
    bool both = declarations() > before;
    queues[0].push(True);
    wait_joined(1);
    free_retired();
    bool second = declarations() > before;
    int ran_first = ran;
    queues[1].push(True);
    wait_joined();
    free_retired();
    printf("TwoThreads: both=%y first joined: ran=%d kept=%y second joined: ran=%d released=%y\n", both, ran_first,
        second, ran, declarations() == before);
}

# the reference is called after the deletion of the Program that has the class of the type argument
foreach hash<auto> row in (
    {"method": "getQualified", "arg": "Foo"},
    {"method": "getSimple", "arg": "Foo"},
    {"method": "getSimple", "arg": "reference<Foo>"},
) {
    free_retired();
    int before = declarations();
    Program p(PO_NEW_STYLE);
    p.importClass("RefBox");
    p.parse(sprintf("%%modern\nclass Foo { }\ncode sub get() { return RefBox<%s>::%s(); }\n",
        row.arg, row.method), "child");
    *code ref = p.callFunction("get");
    delete p;
    free_retired();
    # the class of the type argument and the Program's copy of the generic class
    int kept = declarations() - before;
    # the reference is not called without the class
    string type = kept == 2 ? ref() : "not called";
    remove ref;
    free_retired();
    printf("%s %s: kept=%d type=%s released=%y\n", row.method, row.arg, kept, type, declarations() == before);
}

# two references to one method: each one keeps the class of the type argument
{
    free_retired();
    int before = declarations();
    Program p(PO_NEW_STYLE);
    p.importClass("RefBox");
    p.parse("%modern\nclass Foo { }\ncode sub get() { return RefBox<Foo>::getSimple(); }\n", "child");
    *code ref1 = p.callFunction("get");
    *code ref2 = p.callFunction("get");
    delete p;
    remove ref1;
    free_retired();
    int kept = declarations() - before;
    string type = kept == 2 ? ref2() : "not called";
    remove ref2;
    free_retired();
    printf("two references: kept=%d type=%s released=%y\n", kept, type, declarations() == before);
}

# a builtin type argument, a reference that an instance method makes, and a method with an argument of this type
{
    free_retired();
    int before = declarations();
    Program p(PO_NEW_STYLE);
    p.importClass("RefBox");
    p.parse("%modern\ncode sub get() { RefBox<int> box(); return box.getWithArg(); }\n", "child");
    *code ref = p.callFunction("get");
    delete p;
    free_retired();
    # only the Program's copy of the generic class
    int kept = declarations() - before;
    string type = kept == 1 ? ref(1) : "not called";
    remove ref;
    free_retired();
    printf("instance method: kept=%d type=%s released=%y\n", kept, type, declarations() == before);
}
printf("DONE\n");
