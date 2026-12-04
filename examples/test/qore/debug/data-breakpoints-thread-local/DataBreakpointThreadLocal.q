# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# The data breakpoints of thread_local variables, whose value is watched in each thread (qore#5565); prints what the
# debugger saw, which is the same in every execution mode
%modern
%allow-debugger

thread_local *int tl;
thread_local hash<auto> tlh;
thread_local *list<auto> tll;
thread_local *object tlo;

class Foo {
    public {
        int x = 0;
    }

    destructor() {
        foo_dtor_steps = 1;
        foo_dtor_steps = 2;
    }
}

our int foo_dtor_steps;

#! the debugger, which records the stops and the reports as text
class Recorder inherits DebugProgram {
    public {
        list<string> events = ();
        int main_tid = gettid();
        Mutex m();
    }

    onAttach(ProgramControl p, reference rs, reference rts) {
        rs = DebugStep;
    }
    onDetach(ProgramControl p, reference rs, reference rts) {
    }
    onStep(ProgramControl p, int b, *int s, *int bp, reference flow, reference rs, reference rts) {
        rs = DebugStep;
    }
    onFunctionEnter(ProgramControl p, int s, reference rs, reference rts) {
        rs = DebugStep;
    }
    onFunctionExit(ProgramControl p, int s, reference result, reference rs, reference rts) {
        rs = DebugStep;
    }
    onException(ProgramControl p, int s, hash<auto> ex, reference dismiss, reference rs, reference rts) {
    }
    onExit(ProgramControl p, int s, reference result, reference rs, reference rts) {
    }

    onDataBreakpoint(ProgramControl p, int s, list<hash<DataBreakpointHit>> hits, reference rs, reference rts) {
        rs = DebugStep;
        add("stop", hits);
    }

    onDataBreakpointForeignChange(ProgramControl p, int s, list<hash<DataBreakpointHit>> hits) {
        add("foreign", hits);
    }

    onDataBreakpointExpired(ProgramControl p, list<int> ids) {
        foreach hash<DataBreakpointInfo> i in (getDataBreakpoints(p)) {
            if (inlist(i.id, ids)) {
                record(sprintf("ended %s %s (%s) last %y", i.target.var, Recorder::path(i.target.path), i.end_reason,
                    i.last_value));
            }
        }
    }

    private add(string what, list<hash<DataBreakpointHit>> hits) {
        foreach hash<DataBreakpointHit> h in (hits) {
            string text = sprintf("%s %s %s: %y -> %y", what, h.target.var, Recorder::path(h.target.path),
                h.old_value, h.new_value);
            if (h.foreign) {
                text += " foreign";
            }
            text += gettid() == main_tid ? " in main" : " in other";
            record(text);
        }
    }

    private record(string text) {
        m.lock();
        on_exit m.unlock();
        events += text;
    }

    static string path(*list<auto> p) {
        return p ? (map sprintf("%y", $1), p).join(".") : "-";
    }

    list<string> take() {
        m.lock();
        on_exit m.unlock();
        list<string> rv = events;
        events = ();
        return rv;
    }
}

Recorder dbg();
ProgramControl pgm = ProgramControl::getProgram();

#! a Program that no debugger debugs, which starts the threads of the tests and joins them
Program runner(PO_NEW_STYLE | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
runner.parse("int sub bg(code c) { return background c(); }", "runner");

#! runs the closure in a new thread and waits until the thread has ended, its data in the Program included
sub bg(code c) {
    int tid = runner.callFunction("bg", c);
    thread_join(tid);
}

#! runs the closures in new threads at the same time and waits until they have ended
sub bg_all(list<code> l) {
    list<int> tids = map runner.callFunction("bg", $1), l;
    map thread_join($1), tids;
}

#! prints the events since the last call; sorted for events whose order depends on the threads
sub show(string title, bool sorted = False) {
    printf("%s:\n", title);
    list<string> l = dbg.take();
    if (sorted) {
        l = sort(l);
    }
    map printf("  %s\n", $1), l;
}

sub write_tl(int v) {
    tl = v;
}

int sub loop_tl(int n) {
    for (int i = 0; i < n; ++i) {
        tl = i;
    }
    return n;
}

int sub tl_info(int id) {
    return (map $1.threads, dbg.getDataBreakpoints(pgm), $1.id == id)[0];
}

#! the main thread and the threads that it starts each have a value of their own
sub each_thread() {
    # added in a thread of the program: the snapshot of the main thread's value is taken now
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tl"});
    tl = 1;
    tl = 1;
    write_tl(2);
    loop_tl(3);
    show("main thread");
    bg(sub () { tl = 5; tl = 5; int n = 1; n++; });
    show("another thread");
    bg_all((sub () { tl = 10; int n = 1; n++; }, sub () { tl = 11; int n = 1; n++; },
        sub () { tl = 12; int n = 1; n++; }));
    show("three threads at the same time", True);
    # the values of the other threads did not change the main thread's value
    int n = 1;
    n++;
    printf("main value: %y; threads with a snapshot: %d\n", tl, tl_info(id));
    show("main thread after");
    dbg.removeDataBreakpoint(pgm, id);
}

#! a closure writes the value of the thread that runs it
sub closure() {
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tl"});
    code c = sub (int v) { tl = v; };
    c(20);
    bg(sub () { c(21); int n = 1; n++; });
    int n = 1;
    n++;
    show("closure");
    dbg.removeDataBreakpoint(pgm, id);
}

#! the release of a thread's values at its end does not stop, also with debugger events in a destructor
sub thread_end() {
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tlo"});
    bg(sub () { tlo = new Foo(); int n = 1; n++; });
    printf("destructor ran: %y\n", foo_dtor_steps);
    int n = 1;
    n++;
    show("thread end");
    printf("threads with a snapshot: %d\n", tl_info(id));
    dbg.removeDataBreakpoint(pgm, id);
}

sub paths() {
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tlh", "path": ("a",)});
    tlh.a = 1;
    tlh.b = 2;
    tlh.a = 3;
    bg(sub () { tlh.b = 1; tlh.a = 4; int n = 1; n++; });
    int n = 1;
    n++;
    show("path");
    dbg.removeDataBreakpoint(pgm, id);
}

sub member() {
    tlo = new Foo();
    # a path through the object of the main thread's value watches the member of that object
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tlo", "path": ("x",)});
    tlo.x = 7;
    int n = 1;
    n++;
    printf("kind: %s\n", (map $1.kind, dbg.getDataBreakpoints(pgm), $1.id == id)[0]);
    show("member");
    dbg.removeDataBreakpoint(pgm, id);
    remove tlo;
}

sub disabled() {
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tl"});
    dbg.setDataBreakpointEnabled(pgm, id, False);
    tl = 30;
    dbg.setDataBreakpointEnabled(pgm, id, True);
    # the snapshot is taken again at the next event: the change made while disabled does not stop
    int n = 1;
    tl = 31;
    n++;
    show("disabled and enabled");
    dbg.removeDataBreakpoint(pgm, id);
    tl = 32;
    n++;
    show("removed");
}

sub limits() {
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tll", "max_elements": 2});
    tll = (1, 2);
    tll += 3;
    int n = 1;
    n++;
    show("max_elements 2");
    printf("active: %y\n", (map $1.active, dbg.getDataBreakpoints(pgm), $1.id == id)[0]);
    dbg.removeDataBreakpoint(pgm, id);
    # the main thread's value has more elements than allowed: refused
    try {
        dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tll", "max_elements": 2});
        printf("max_elements 2 of 3: added\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("max_elements 2 of 3: %s\n", ex.err);
    }
}

dbg.addProgram(pgm);
# the top-level code writes the main thread's value
int top_id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "tl"});
tl = 100;
int top_n = 1;
top_n++;
show("top-level code");
dbg.removeDataBreakpoint(pgm, top_id);
each_thread();
closure();
thread_end();
paths();
member();
disabled();
limits();
dbg.removeProgram(pgm);
