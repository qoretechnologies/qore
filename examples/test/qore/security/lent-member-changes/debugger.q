# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# A debugger watches a member of an object whose public members only the owner sets to code or objects, and stops
# watching it: the rule stays in force and the debugger sees the changes that are made (qore#9701); prints the same in
# every execution mode
%modern
%allow-debugger

class Lent {
    public {
        auto a = 0;
        int n = 0;
    }

    constructor() {
        SandboxManager::restrictBorrowedMemberChanges(self);
    }
}

const TenantSource = "%modern
string sub store_new(object o) {
    try { o.a = new Mutex(); } catch (hash<ExceptionInfo> ex) { return ex.err; }
    return 'done';
}
string sub store_data(object o, auto v) {
    try { o.a = v; } catch (hash<ExceptionInfo> ex) { return ex.err; }
    return 'done';
}
int sub hammer(object o, int count) {
    int refused = 0;
    for (int i = 0; i < count; ++i) {
        try { o.a = new Mutex(); } catch (hash<ExceptionInfo> ex) {
            if (ex.err == 'SANDBOX-OBJECT-ACCESS-ERROR') { ++refused; }
        }
    }
    return refused;
}
";

our Lent lent;

class Recorder inherits DebugProgram {
    public {
        list<string> events = ();
        Mutex m();
    }

    onAttach(ProgramControl p, reference rs, reference rts) {
        rs = DebugRun;
    }
    onDetach(ProgramControl p, reference rs, reference rts) {
    }
    onStep(ProgramControl p, int b, *int s, *int bp, reference flow, reference rs, reference rts) {
        rs = DebugRun;
    }
    onFunctionEnter(ProgramControl p, int s, reference rs, reference rts) {
        rs = DebugRun;
    }
    onFunctionExit(ProgramControl p, int s, reference result, reference rs, reference rts) {
        rs = DebugRun;
    }
    onException(ProgramControl p, int s, hash<auto> ex, reference dismiss, reference rs, reference rts) {
    }
    onExit(ProgramControl p, int s, reference result, reference rs, reference rts) {
    }
    onDataBreakpoint(ProgramControl p, int s, list<hash<DataBreakpointHit>> hits, reference rs, reference rts) {
        rs = DebugRun;
        add(hits);
    }
    onDataBreakpointForeignChange(ProgramControl p, int s, list<hash<DataBreakpointHit>> hits) {
        add(hits);
    }
    private add(list<hash<DataBreakpointHit>> hits) {
        AutoLock al(m);
        foreach hash<DataBreakpointHit> h in (hits) {
            push events, sprintf("%y -> %y", h.old_value, h.new_value);
        }
    }
    list<string> take() {
        AutoLock al(m);
        return remove events ?? ();
    }
}

Program p(PO_NEW_STYLE);
p.setSandboxManager(new SandboxManager());
p.parse(TenantSource, "tenant");
lent = new Lent();
Recorder dbg();
ProgramControl pgm = ProgramControl::getProgram();
dbg.addProgram(pgm);

string sub show(string title) {
    # the events of this thread's changes are reported with one of the next statements
    int n = 1;
    n++;
    string str = sprintf("%s: %s", title, dbg.take().join(", "));
    printf("%s\n", str);
    return str;
}

printf("before: %s %y\n", p.callFunction("store_new", lent), lent.a);
int id = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "lent", "path": ("a",)});
printf("watched: %s %y\n", p.callFunction("store_new", lent), lent.a);
show("refused change");
printf("data: %s\n", p.callFunction("store_data", lent, 7));
show("the borrower's data");
lent.a = 8;
show("the owner's data");
dbg.removeDataBreakpoint(pgm, id);
printf("no longer watched: %s %y\n", p.callFunction("store_new", lent), lent.a);
dbg.removeProgram(pgm);
printf("no debugger: %s %y\n", p.callFunction("store_new", lent), lent.a);
lent.a = new Mutex();
printf("owner: %s\n", lent.a.className());
lent.a = 0;

# the watch is set and removed while the borrower writes: each write is refused
dbg.addProgram(pgm);
Queue q();
background sub () { q.push(p.callFunction("hammer", lent, 3000)); }();
int toggles = 0;
while (q.empty() || toggles < 20) {
    int i = dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": "lent", "path": ("a",)});
    dbg.removeDataBreakpoint(pgm, i);
    ++toggles;
}
printf("while it is set and removed: %d refused, %y\n", q.get(), lent.a);
dbg.removeProgram(pgm);
