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
        auto t;
    }

    inc() {
        x = x + 1;
    }

    #! returns the ID of the data breakpoint
    int setSelf(int v) {
        int n = watch_local("self", ("x",));
        int id = n;
        x = v;
        x = v;
        n++;
        return id;
    }

    addKey(string k) {
        h{k} = 1;
    }

    dropT() {
        remove self.t;
    }

    private {
        int secret = 1;
    }
}

class Inner {
    public {
        int y = 0;
    }
}

class Outer {
    public {
        Inner inner = new Inner();
    }
}

class Top {
    public {
        Outer outer = new Outer();
    }
}

#! counts the statements of its destructor that ran in dtor_step
class Dtor {
    destructor() {
        dtor_step = 1;
        dtor_step = 2;
    }
}

class Box {
    public {
        auto a;
    }
}

our Holder gc;
our Top gt;
our Box gbox;
our int dtor_step;
our int gi = 0;
our list<auto> gbig;
our hash<auto> gsmall = {"a": 1, "b": 2, "c": 3};

#! the debugger, which records the stops and the reports as text
class Recorder inherits DebugProgram {
    public {
        list<string> events = ();
        int main_tid = gettid();
        int main_pid = ProgramControl::getProgram().getProgramId();
        #! False to leave out the thread that reported a change, for a change that more than one can report first
        bool show_thread = True;
        #! if set, its result is added to the text of each stop and report
        *code extra;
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
        add(p, "stop", hits);
    }

    onDataBreakpointForeignChange(ProgramControl p, int s, list<hash<DataBreakpointHit>> hits) {
        add(p, "foreign", hits);
    }

    onDataBreakpointExpired(ProgramControl p, list<int> ids) {
        foreach hash<DataBreakpointInfo> i in (getDataBreakpoints(p)) {
            if (inlist(i.id, ids)) {
                record(sprintf("ended %s %s (%s) last %y", i.target.var, Recorder::path(i.target.path), i.end_reason,
                    i.last_value));
            }
        }
    }

    private add(ProgramControl p, string what, list<hash<DataBreakpointHit>> hits) {
        foreach hash<DataBreakpointHit> h in (hits) {
            string text = sprintf("%s %s %s: %y -> %y", what, h.target.var, Recorder::path(h.target.path),
                h.old_value, h.new_value);
            if (h.foreign) {
                text += " foreign";
            }
            if (exists h.writer_tid) {
                text += h.writer_tid == main_tid ? " by main" : " by other";
            }
            if (show_thread) {
                text += gettid() == main_tid ? " in main" : " in other";
            }
            if (p.getProgramId() != main_pid) {
                text += " [other program]";
            }
            if (extra) {
                text += extra();
            }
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

#! a Program that no debugger debugs, which starts the threads of the tests: a thread ends in its code, after its last
#! debugger event, so that the tests wait for the threads, whose events would otherwise report the changes of the
#! next test
Program runner(PO_NEW_STYLE | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
runner.parse("sub bg_wait(code c, Counter n) {
    n.inc();
    background sub () { on_exit n.dec(); c(); }();
    n.waitForZero();
}
sub bg_call(Program p, string f, auto a, Counter n) {
    n.inc();
    background sub () { on_exit n.dec(); p.callFunction(f, a); }();
}", "runner");
Counter threads();

#! runs the closure in a new thread, which ends in the runner Program, and waits for its end there
/** This thread has no debugger event until the other one has ended: a statement of its own (such as a wait in this
    Program) could otherwise report the change of the other thread first
*/
sub bg_wait(code c) {
    runner.callFunction("bg_wait", c, threads);
}

#! calls the function of the Program in a new thread, which ends in the runner Program
sub bg_call(Program p, string f, auto a) {
    runner.callFunction("bg_call", p, f, a, threads);
}

#! adds a data breakpoint of a local variable of the caller
int sub watch_local(string var, *list<auto> path, *int max_elements) {
    return dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{
        "var": var,
        "path": path,
        "frame": 1,
        "max_elements": max_elements,
    });
}

#! prints the events since the last call; sorted for events whose order depends on the execution mode
sub show(string title, bool sorted = False) {
    printf("%s:\n", title);
    list<string> l = dbg.take();
    if (sorted) {
        l = sort(l);
    }
    map printf("  %s\n", $1), l;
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
    bg_wait(sub () { c2.inc(); });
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
    int id = c.setSelf(3);
    show("self.x");
    delete c;
    int n = 1;
    n++;
    show("self deleted");
    # an ended data breakpoint counts its Program as one that watches members until it is removed: removed here, so
    # that the Program has no data breakpoints of global variables or members in local_watch_writer()
    dbg.removeDataBreakpoint(pgm, id);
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
    bg_wait(sub () { p2.callFunction("write_gi", 10); int m = 1; m++; });
    show("a debugged thread in another program");
    dbg.removeDataBreakpoint(pgm, id1);
    dbg.removeDataBreakpoint(pgm, id2);
}

#! a path through three objects: the watch is anchored at the member of the last one
sub objects_on_path() {
    gt = new Top();
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gt", "path": ("outer", "inner", "y")});
    gt.outer.inner.y = 4;
    int n = 1;
    n++;
    show("path through objects");
    hash<DataBreakpointInfo> ci = dbg.checkDataBreakpoint(pgm, <DataBreakpointTarget>{
        "var": "gt",
        "path": ("outer", "inner", "y"),
    });
    printf("check: %s %y\n", ci.kind, ci.last_value);
    dbg.removeDataBreakpoint(pgm, id);
}

#! another Program that the debugger debugs: its writes are foreign writes for this Program, with or without data
#! breakpoints of its own, and the writes of this Program are foreign writes for it
sub other_debugged_program() {
    Program p3(PO_NEW_STYLE | PO_ALLOW_DEBUGGER | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    p3.importGlobalVariable("gi");
    p3.parse("sub write_gi(int v) { gi = v; } sub step() { int n = 1; n++; }", "debugged");
    dbg.addProgram(p3.getProgram());
    on_exit dbg.removeProgram(p3.getProgram());
    int id1 = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gi"});
    # a thread that runs the code of the other Program, which has no data breakpoint: its events compare nothing; the
    # change is reported by the next event of a thread of this Program: this thread, or that thread, if the debugger
    # callbacks of its events, which are code of this Program, have events of their own (the debugger is code of the
    # Program that it debugs), which depends on the execution mode
    dbg.show_thread = False;
    bg_call(p3, "write_gi", 11);
    threads.waitForZero();
    int n = 1;
    n++;
    show("a thread of a debugged program without data breakpoints");
    dbg.show_thread = True;
    int id2 = dbg.addDataBreakpoint(p3.getProgram(), <DataBreakpointTarget>{"var": "gi"});
    # this Program's write stops this Program's thread, and is a foreign write for the other one
    gi = 12;
    n++;
    p3.callFunction("step");
    # the other Program's write stops the thread at the other Program's next event, and is a foreign write for this one
    p3.callFunction("write_gi", 13);
    n++;
    # whether this Program's foreign event or the other Program's stop for the second write comes first depends on
    # whether the debugger callback of the other Program's event has events of its own
    show("data breakpoints of two programs", True);
    dbg.removeDataBreakpoint(p3.getProgram(), id2);
    dbg.removeDataBreakpoint(pgm, id1);
}

#! a write of a thread at the events of a Program whose only data breakpoint watches a local variable (here a
#! closure-bound one, which AOT-compiled code keeps where it can be watched) is a foreign write for another Program that
#! watches the variable
sub local_watch_writer() {
    Program p4(PO_NEW_STYLE | PO_ALLOW_DEBUGGER | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    p4.importGlobalVariable("gi");
    p4.parse("our object go; sub set(object o) { go = o; } sub step() { int n = 1; n++; }", "debugged");
    gc = new Holder();
    gc.t = 1;
    p4.callFunction("set", gc);
    dbg.addProgram(p4.getProgram());
    on_exit dbg.removeProgram(p4.getProgram());
    int id = dbg.addDataBreakpoint(p4.getProgram(), <DataBreakpointTarget>{"var": "gi"});
    int idx = dbg.addDataBreakpoint(p4.getProgram(), <DataBreakpointTarget>{"var": "go", "path": ("x",)});
    int idt = dbg.addDataBreakpoint(p4.getProgram(), <DataBreakpointTarget>{"var": "go", "path": ("t",)});
    int lv = 1;
    code f = sub () { lv++; };
    int lid = watch_local("lv");
    gi = 21;
    # a member written through an lvalue, and one removed in a method
    gc.x = 31;
    gc.dropT();
    p4.callFunction("step");
    show("a program that watches only a local variable");
    dbg.removeDataBreakpoint(pgm, lid);
    remove f;
    map dbg.removeDataBreakpoint(p4.getProgram(), $1), (id, idx, idt);
}

#! the write of a watched member stops the thread at the first event of the destructor of the value that it replaced
sub replaced_value_destructor() {
    gbox = new Box();
    gbox.a = new Dtor();
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gbox", "path": ("a",)});
    dtor_step = 0;
    # the number of the statements of the destructor that ran: 0 for a stop at its first statement
    dbg.extra = string sub () { return sprintf(" (destructor statements run: %d)", dtor_step); };
    gbox.a = 1;
    int n = 1;
    n++;
    remove dbg.extra;
    show("the destructor of the replaced value");
    dbg.removeDataBreakpoint(pgm, id);
}

#! a disabled data breakpoint of a member ends with the object
sub disabled_member() {
    Holder c();
    int id = watch_local("c", ("x",));
    dbg.setDataBreakpointEnabled(pgm, id, False);
    delete c;
    int n = 1;
    n++;
    show("disabled data breakpoint of a deleted object");
    dbg.removeDataBreakpoint(pgm, id);
}

#! returns a closure whose closure-bound variable has two data breakpoints
code sub closure_two_watches() {
    int cv2 = 0;
    code f = sub () { cv2++; };
    watch_local("cv2");
    watch_local("cv2");
    f();
    return f;
}

sub two_closure_watches() {
    code f = closure_two_watches();
    show("two data breakpoints of a closure-bound variable");
    remove f;
    int n = 1;
    n++;
    show("both ended");
    map dbg.removeDataBreakpoint(pgm, $1.id), dbg.getDataBreakpoints(pgm);
}

#! code to which the language's member access applies (here code whose parse options restrict a functional domain)
#! watches the members that it can read through reflection: the public ones; the code of a tenant whose sandbox trusts
#! it with uncontrolled APIs, to which the language's member access does not apply, watches the private members of
#! the objects that its sandbox owns, and other code any member
sub restricted_debugger() {
    Program rp(PO_NEW_STYLE | PO_ALLOW_DEBUGGER | PO_NO_PROCESS_CONTROL | PO_NO_INHERIT_USER_CLASSES
        | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    rp.parse("class R {
    public {
        int pub = 1;
    }
    private {
        int priv = 2;
    }
}
our R ro = new R();
string sub chk(object d, string m) {
    try {
        hash<DataBreakpointInfo> i = d.checkDataBreakpoint(ProgramControl::getProgram(),
            <DataBreakpointTarget>{\"var\": \"ro\", \"path\": (m,)});
        return sprintf(\"%s %y\", i.kind, i.last_value);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}", "restricted");
    rp.run();
    dbg.addProgram(rp.getProgram());
    on_exit dbg.removeProgram(rp.getProgram());
    printf("restricted, public member: %s\n", rp.callFunction("chk", dbg, "pub"));
    printf("restricted, private member: %s\n", rp.callFunction("chk", dbg, "priv"));
    rp.setSandboxManager(new SandboxManager());
    printf("sandboxed, private member: %s\n", rp.callFunction("chk", dbg, "priv"));
    hash<DataBreakpointInfo> i = dbg.checkDataBreakpoint(rp.getProgram(), <DataBreakpointTarget>{
        "var": "ro",
        "path": ("priv",),
    });
    printf("private member: %s %y\n", i.kind, i.last_value);
    printf("private member of this program: %s\n", dbg.checkDataBreakpoint(pgm, <DataBreakpointTarget>{
        "var": "gc",
        "path": ("secret",),
    }).kind);

    # the code of a tenant whose sandbox trusts it with uncontrolled APIs, to which the language's member access does
    # not apply: it may watch a private member only of an object that its sandbox owns
    Program tp(PO_NEW_STYLE | PO_ALLOW_DEBUGGER | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    tp.parse("class T {
    private {
        int priv = 3;
    }
}
our object own;
our object other;
our object unowned;
sub pre() {
    unowned = new T();
}
sub init(object o) {
    own = new T();
    other = o;
}
string sub chk(object d, string var) {
    try {
        hash<DataBreakpointInfo> i = d.checkDataBreakpoint(ProgramControl::getProgram(),
            <DataBreakpointTarget>{\"var\": var, \"path\": (\"priv\",)});
        return sprintf(\"%s %y\", i.kind, i.last_value);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}", "tenant");
    # an object of the tenant's Program that its code created before the Program had a sandbox: no sandbox owns it
    tp.callFunction("pre");
    SandboxManager sm();
    # the level at which a sandbox owns the objects that its code creates
    sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
    sm.setUncontrolledApiPolicy(True);
    tp.setSandboxManager(sm);
    tp.callFunction("init", rp.getGlobalVariable("ro"));
    dbg.addProgram(tp.getProgram());
    on_exit dbg.removeProgram(tp.getProgram());
    printf("trusted tenant, private member of its object: %s\n", tp.callFunction("chk", dbg, "own"));
    printf("trusted tenant, private member of an object of another program: %s\n", tp.callFunction("chk", dbg,
        "other"));
    printf("trusted tenant, private member of an object that its sandbox does not own: %s\n", tp.callFunction("chk",
        dbg, "unowned"));
}

#! a member of an object whose class has two functional domains (FILESYSTEM and NETWORK), of which the parse options
#! of the object's Program, set after the object was created, restrict one: the error names only the restricted
#! domain, with the option that restricts it (qore#152)
sub restricted_class_domain() {
    Program dp(PO_NEW_STYLE | PO_ALLOW_DEBUGGER | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    dp.parse("class FileSocket inherits ReadOnlyFile, Socket {
    public {
        int pub = 1;
    }

    constructor() : ReadOnlyFile(\"/dev/null\") {
    }
}
our FileSocket fso = new FileSocket();", "domains");
    dp.run();
    dp.setParseOptions(PO_NO_NETWORK);
    dbg.addProgram(dp.getProgram());
    on_exit dbg.removeProgram(dp.getProgram());
    try {
        hash<DataBreakpointInfo> i = dbg.checkDataBreakpoint(dp.getProgram(), <DataBreakpointTarget>{
            "var": "fso",
            "path": ("pub",),
        });
        printf("class of a restricted domain: %s %y\n", i.kind, i.last_value);
    } catch (hash<ExceptionInfo> ex) {
        printf("class of a restricted domain: %s: %s\n", ex.err, ex.desc);
    }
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

#! a global variable that the body of a loop writes: each change stops before the next iteration's body, also in
#! native code, whose loop bodies begin with the event of the block
our int gloop;
sub loop_global() {
    int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "gloop"});
    for (int i = 1; i <= 3; ++i) {
        gloop = i;
    }
    foreach int i in ((4, 5)) {
        gloop = i;
    }
    int n = 1;
    n++;
    show("global variable in a loop");
    dbg.removeDataBreakpoint(pgm, id);
}

dbg.addProgram(pgm);
member_global();
member_self();
closure_outlives_frame();
foreign_writers();
objects_on_path();
other_debugged_program();
local_watch_writer();
replaced_value_destructor();
disabled_member();
two_closure_watches();
restricted_debugger();
restricted_class_domain();
limits();
negative();
loop_global();
dbg.removeProgram(pgm);
