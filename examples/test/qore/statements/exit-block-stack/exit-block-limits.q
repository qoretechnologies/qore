#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by the ExitBlockStack tests with a debug build of the library: exit-block-limits.q <case> <place> <outer> <inner>
# calls a function with exit blocks in a sandbox at each depth near the end of its stack.  <inner> is the stack size
# limit of this sandbox (0 = it has a memory limit only), and <outer> that of a sandbox whose code makes the call.  The
# call is made directly or by a trusted build (<place>).  Prints "<an exit block got stack beyond the limit that the
# code in the inner sandbox starts with>|<one got stack beyond the outer limit>|<the error>|<how the function with the
# exit blocks ran: ast, ir or native>"; nothing with a release build, which does not have dbg_stack_limit()

%modern
%no-child-restrictions

%requires StopLoadSync

# without %modern, the code of a Program is interpreted from the AST in every execution mode
const Code = "
%modern

class State {
    public {
        static Mutex gate();
        # the greatest limit that an exit block had
        static int greatest = 0;
        # the limit that the thread of spawn() starts with
        static int start = 0;
    }
}

int sub limit() {
    # debug-builtin-guard: the test that runs this program skips without library debugging (HAVE_LIBRARY_DEBUGGING)
    return dbg_stack_limit();
}

auto sub call(code f) {
    return f();
}

# the function with the exit blocks
code sub get_code() {
    return \\locked();
}

int sub recurse(int n) {
    return n ? recurse(n - 1) + 1 : 0;
}

int sub locked(int n) {
    if (n) {
        return locked(n - 1) + 1;
    }
    State::gate.lock();
    # only the second block checks if there is stack for it: this one is not refused at the end of the stack
    on_exit {
        State::gate.unlock();
        State::greatest = max(State::greatest, limit());
    }
    on_exit {
        recurse(1);
    }
    return recurse(2);
}

bool sub fails(int n) {
    # a block that has only the stack that is left can keep the lock
    on_exit {
        State::gate.trylock();
        State::gate.unlock();
    }
    try {
        locked(n);
        return False;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') {
            rethrow;
        }
        return True;
    }
}

int sub greatest() {
    int n = 1;
    while (!fails(n)) {
        n *= 2;
    }
    int low = n / 2;
    while (n - low > 1) {
        int m = (low + n) / 2;
        if (fails(m)) {
            n = m;
        } else {
            low = m;
        }
    }
    for (int i = n; i < n + 150; ++i) {
        fails(i);
    }
    return State::greatest;
}

# the same in a thread that this code starts
int sub spawn() {
    Counter done(1);
    background sub () {
        on_exit done.dec();
        State::start = limit();
        greatest();
    }();
    done.waitForZero();
    return State::greatest;
}

int sub start() {
    return State::start;
}

sub load() {
    load_module('StopLoadModule');
}
";

const Create = "
%modern

Program sub create(int size, string code) {
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    sm.setMaxStackSize(size);
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.parse(code, 'created');
    return p;
}
";

#! the sandbox of "inner", which is created first
our *SandboxManager inner_manager;

#! returns a Program in a sandbox with a stack size limit, or with a memory limit if the size is 0
Program sub get_program(int size, string more = "") {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setUncontrolledApiPolicy(True);
    if (size) {
        sm.setMaxStackSize(size);
    } else {
        sm.setMemoryLimit(100000000);
    }
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    if (!inner_manager) {
        inner_manager = sm;
    }
    p.parse(Code + more, "sandboxed");
    return p;
}

our string what = shift ARGV;
our bool build = shift ARGV == "build";
our int outer_size = (shift ARGV).toInt();
our int inner_size = (shift ARGV).toInt();
our Program inner = get_program(inner_size);
our Program outer = get_program(outer_size, Create);
our int inner_limit;
our int outer_limit;
our int greatest;
# the size of the stack size limit that "probe" has
const ProbeSize = 100000;
our *Program probe;
our string error = "";

#! returns the stack limit in force
int sub get_limit() {
%ifdef QoreDebug
    return dbg_stack_limit();
%else
    throw "TEST-ERROR", "no debug build";
%endif
}

#! the function with the exit blocks, if it is not the one of the inner sandbox
our *code tested;

#! returns how the function ran: from the AST, from its IR or as native code
string sub get_tier(code f) {
%ifdef QoreDebug
    if (dbg_jit_drop_native_code(f)) {
        return "native";
    }
    return dbg_ir_guard_profile_type_count(f) == -1 ? "ast" : "ir";
%else
    throw "TEST-ERROR", "no debug build";
%endif
}

#! calls the code directly or in a trusted build
sub call(code f) {
    if (build) {
        f = SandboxManager::createTrustedBuildCall(f);
    }
    f();
}

#! the call into the inner sandbox
sub check() {
    try {
        if (probe) {
            # the limit that a call from this place into the sandbox with the limit <outer> gets; the thread's own is
            # nearer
            outer_limit = probe.callFunction("limit") - ProbeSize + outer_size;
        }
        inner_limit = inner.callFunction("limit");
        greatest = inner.callFunction("greatest");
    } catch (hash<ExceptionInfo> ex) {
        error = ex.err + ": " + ex.desc;
    }
}

int sub recurse(int n) {
    return n ? recurse(n - 1) + 1 : 0;
}

int sub deep(int n) {
    on_exit {
        greatest = max(greatest, get_limit());
    }
    on_exit {
        recurse(1);
    }
    return deep(n + 1) + 1;
}

#! a class whose destructor runs functions with exit blocks to the end of the stack
class DeepDestructor {
    destructor() {
        # the end of the slice of the stack guard if the thread has no other stack left
        inner_limit = max(inner_limit, get_limit());
        try {
            deep(0);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") {
                error = ex.err + ": " + ex.desc;
            }
        }
    }
}

int sub hold(int n) {
    if (n) {
        return hold(n - 1) + 1;
    }
    DeepDestructor d();
    return recurse(5);
}

#! releases an object at each depth near the end of the stack
sub destroy() {
    tested = \deep();
    for (int i = 1; i < 700; ++i) {
        try {
            hold(i);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") {
                rethrow;
            }
        }
    }
}

sub run() {
    switch (what) {
        # destructors at the end of the thread's stack in the init closure of a module that the outer sandbox's code
        # loads: its limit does not count there
        case "destructor":
            StopLoadSync::Sync::work = "callback";
            StopLoadSync::Sync::callback = \destroy();
            StopLoadSync::Sync::go.push(True);
            outer_limit = get_limit() + 65536;
            outer.callFunction("load");
            break;
        # the outer sandbox's code calls the inner one's
        # ... with an outer limit that ends 10 KB behind the inner one
        case "near": {
            outer.callFunction("call", sub () {
                outer_limit = get_limit();
                call(sub () { inner_limit = inner.callFunction("limit"); });
            });
            outer = get_program(outer_size + inner_limit + 10240 - outer_limit);
        }
        case "nested":
            outer.callFunction("call", sub () {
                outer_limit = get_limit();
                call(\check());
            });
            break;
        # the outer sandbox's code creates the inner one's Program, which is so in both sandboxes
        case "created": {
            outer.callFunction("call", sub () {
                outer_limit = get_limit();
                call(\check());
            });
            break;
        }
        # the inner sandbox's code, called by the outer one's, loads a module whose init closure calls it again
        case "loader":
        # ... twice, through code without a sandbox
        case "loader-twice":
            StopLoadSync::Sync::work = "callback";
            StopLoadSync::Sync::callback = sub () {
                call(what == "loader" ? \check() : sub () { inner.callFunction("call", \check()); });
            };
            StopLoadSync::Sync::go.push(True);
            outer.callFunction("call", sub () {
                outer_limit = get_limit();
                inner.callFunction("load");
            });
            break;
        # the outer sandbox's code loads a module whose init closure calls the inner one's, which has the rest of the
        # thread's stack: the limit of the code that loads the module does not count there
        case "other":
            outer_limit = get_limit() + 20480;
            StopLoadSync::Sync::work = "callback";
            StopLoadSync::Sync::callback = sub () { call(sub () { check(); }); };
            StopLoadSync::Sync::go.push(True);
            outer.callFunction("load");
            break;
        # ... but in a call from the outer sandbox's code, which the closure calls; its limit ends 10 KB behind the
        # thread's own
        case "other-back":
            probe = get_program(ProbeSize);
            outer_limit = get_limit() + 10240;
            outer = get_program(outer_limit - (probe.callFunction("limit") - ProbeSize));
            remove probe;
            StopLoadSync::Sync::work = "callback";
            StopLoadSync::Sync::callback = sub () {
                outer.callFunction("call", sub () { call(sub () { check(); }); });
            };
            StopLoadSync::Sync::go.push(True);
            outer.callFunction("load");
            break;
        # the inner sandbox's code calls the outer one's, which calls the inner one's again: no entry is made for it
        case "back":
            inner.callFunction("call", sub () {
                outer.callFunction("call", sub () {
                    outer_limit = get_limit();
                    call(\check());
                });
            });
            break;
        # the inner sandbox's code calls code without a sandbox, whose exit blocks run
        case "callback": {
            Program plain(PO_NEW_STYLE);
            plain.parse(Code, "plain");
            tested = plain.callFunction("get_code");
            outer.callFunction("call", sub () {
                outer_limit = get_limit();
                inner.callFunction("call", sub () {
                    inner_limit = get_limit();
                    greatest = plain.callFunction("greatest");
                });
            });
            break;
        }
        # the inner sandbox's code starts a thread, where both limits are counted from its start
        case "spawn":
            outer.callFunction("call", sub () { greatest = inner.callFunction("spawn"); });
            inner_limit = inner.callFunction("start");
            outer_limit = inner_limit + max(outer_size - inner_size, 0);
            break;
        # one sandbox only: the thread's own limit is the outer one
        case "thread":
            outer_limit = get_limit();
            call(\check());
            break;
        # the same where the sandbox's limit is <inner> bytes behind the thread's own, which is the one in force
        case "own":
            outer_size = get_limit() + inner_size;
            inner = get_program(outer_size);
            probe = get_program(ProbeSize);
            call(\check());
            break;
        # the sandbox's limit ends 10 KB before the thread's own: the block does not get more of the stack guard than
        # without a sandbox
        case "short":
            probe = get_program(ProbeSize);
            call(sub () {
                int thread_limit = get_limit();
                inner_manager.setMaxStackSize(thread_limit - (probe.callFunction("limit") - ProbeSize) - 10240);
                remove probe;
                outer_limit = thread_limit + 20480;
                check();
            });
            break;
        default:
            throw "TEST-ERROR", what;
    }
}

{
    if (what == "created") {
        inner = outer.callFunction("create", inner_size, Code);
    }
    int stack_size = 0;
    if (inlist(what, ("own", "short", "other", "other-back", "destructor"))) {
        stack_size = set_default_thread_stack_size(262144);
    }
    Counter done(1);
    code thread = sub () {
        on_exit done.dec();
        try {
            run();
        } catch (hash<ExceptionInfo> ex) {
            error = ex.err + ": " + ex.desc;
        }
    };
    background thread();
    if (stack_size) {
        set_default_thread_stack_size(stack_size);
    }
    done.waitForZero();
    if (!greatest && !error) {
        error = "no exit block ran";
    }
    # the limits of two calls into a sandbox from the same place differ by a few bytes; the limit of a destructor on its
    # slice of the stack guard is exact, and a block in it gets only a few native frames more: it is registered with
    # the stack that it gets from its own start
    printf("%y|%y|%s|%s\n", greatest > inner_limit + (what == "destructor" ? 0 : 1024), greatest > outer_limit + 1024,
        error, get_tier(tested ?? inner.callFunction("get_code")));
}
