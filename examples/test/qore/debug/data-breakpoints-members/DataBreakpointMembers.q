# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# The data breakpoints of members of objects, closure-bound variables, writers that cannot be stopped and the size
# limit of watched values (qore#5565); prints what the debugger saw, which is the same in every execution mode
%modern
%allow-debugger

class Holder {
    public {
        int x = 0;
        hash<auto> h = {};
    }

    inc() {
        x = x + 1;
    }

    setSelf(int v) {
        int n = watch_local("self", ("x",));
        x = v;
        x = v;
        n++;
    }

    addKey(string k) {
        h{k} = 1;
    }
}

our Holder gc;
our int gi = 0;
our list<auto> gbig;
our hash<auto> gsmall = {"a": 1, "b": 2, "c": 3};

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
            if (exists h.writer_tid) {
                text += h.writer_tid == main_tid ? " by main" : " by other";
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

#! adds a data breakpoint of a local variable of the caller
int sub watch_local(string var, *list<auto> path, *int max_elements) {
    return dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{
        "var": var,
        "path": path,
        "frame": 1,
        "max_elements": max_elements,
    });
}

sub show(string title) {
    printf("%s:\n", title);
    map printf("  %s\n", $1), dbg.take();
}

sub try_add(string title, hash<DataBreakpointTarget> t) {
    try {
        dbg.addDataBreakpoint(pgm, t);
        printf("%s: added\n", title);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", title, ex.err);
    }
}

sub member_global() {
    gc = new Holder();
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gc", "path": ("x",)});
    gc.inc();
    # the object is watched, not the variable: another variable that holds it
    Holder c2 = gc;
    gc = new Holder();
    gc.inc();
    c2.x = 5;
    c2.x = 5;
    # another thread
    Queue q();
    background sub () { c2.inc(); q.push(1); }();
    q.get();
    show("member of an object");
    # the deleted object ends the data breakpoint
    delete c2;
    int n = 1;
    n++;
    show("object deleted");
    dbg.removeDataBreakpoint(pgm, id);
}

sub member_self() {
    Holder c();
    c.setSelf(3);
    show("self.x");
    delete c;
    int n = 1;
    n++;
    show("self deleted");
}

#! returns a closure that holds a watched closure-bound variable
code sub closure_var() {
    int cv = 0;
    code f = sub () { cv++; };
    watch_local("cv");
    f();
    cv = 10;
    show("closure-bound variable");
    return f;
}

sub closure_outlives_frame() {
    code f = closure_var();
    # the closure changes the variable after its frame ended
    f();
    show("closure after its frame");
    remove f;
    int n = 1;
    n++;
    show("closure ended");
}

sub foreign_writers() {
    # another Program without a debugger, which imports a global variable and gets the object
    Program p2(PO_NEW_STYLE | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    p2.importGlobalVariable("gi");
    p2.parse("sub write_gi(int v) { gi = v; } sub write_member(object o, int v) { o.x = v; }
int sub write_gi_thread(int v) { Queue q(); background sub () { gi = v; q.push(1); }(); return q.get(); }",
        "foreign");
    gc = new Holder();
    int id1 = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gi"});
    int id2 = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gc", "path": ("x",)});
    p2.callFunction("write_gi", 7);
    int n = 1;
    p2.callFunction("write_member", gc, 8);
    n++;
    show("another program");
    # a thread of the other Program, which has no debugger events at all
    p2.callFunction("write_gi_thread", 9);
    n++;
    show("a thread of another program");
    # a thread of this Program that calls the other Program reports the change at its own next event
    Queue q();
    background sub () { p2.callFunction("write_gi", 10); int m = 1; m++; q.push(1); }();
    q.get();
    show("a debugged thread in another program");
    dbg.removeDataBreakpoint(pgm, id1);
    dbg.removeDataBreakpoint(pgm, id2);
}

sub limits() {
    gbig = ();
    for (int i = 0; i <= 100000; ++i) {
        gbig += i;
    }
    try_add("100001 elements", <DataBreakpointTarget>{"var": "gbig"});
    try_add("max_elements 0", <DataBreakpointTarget>{"var": "gsmall", "max_elements": 0});
    try_add("max_elements 100001", <DataBreakpointTarget>{"var": "gsmall", "max_elements": 100001});
    try_add("max_elements 2", <DataBreakpointTarget>{"var": "gsmall", "max_elements": 2});
    int before = dbg.getDataBreakpoints(pgm).size();
    hash<DataBreakpointInfo> ci = dbg.checkDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gsmall"});
    printf("check: %s %d %s\n", ci.kind, ci.elements, dbg.getDataBreakpoints(pgm).size() == before ? "not added"
        : "added");
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gsmall", "max_elements": 3});
    gsmall.c = 4;
    gsmall.d = 5;
    int n = 1;
    n++;
    show("max_elements 3");
    printf("active: %y\n", (map $1.active, dbg.getDataBreakpoints(pgm), $1.id == id)[0]);
    dbg.removeDataBreakpoint(pgm, id);
}

sub negative() {
    gc = new Holder();
    try_add("list index of an object", <DataBreakpointTarget>{"var": "gc", "path": (0,)});
    try_add("member", <DataBreakpointTarget>{"var": "gc", "path": ("x",)});
    try_add("member that is not declared", <DataBreakpointTarget>{"var": "gc", "path": ("nope",)});
    try_add("key of a member", <DataBreakpointTarget>{"var": "gc", "path": ("h", "k")});
    gc.addKey("k");
    int n = 1;
    n++;
    show("key of a member");
    map dbg.removeDataBreakpoint(pgm, $1.id), dbg.getDataBreakpoints(pgm);
}

dbg.addProgram(pgm);
member_global();
member_self();
closure_outlives_frame();
foreign_writers();
limits();
negative();
dbg.removeProgram(pgm);
