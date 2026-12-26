#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The cases of thread-end-release-bound-*.qtest: each ends a thread whose code stores new values each time that the
# thread's values are released (qore#9751).  Lines on stderr: "+pass" for each run of a destructor or handler that
# stores a new value, "+..." for other events; the exceptions that a thread ends with are reported there as well.
# The process ends normally, which waits for its threads: a case whose release does not end does not end either.

%modern
%enable-all-warnings
# the @assert() statements also run in the compiled program
%enable-debug

#! the state of a chain of renewers, which each renewer passes on to the next one: a global variable cannot hold it,
#! as the global variables of a Program are cleared before the thread-local data of its deletion is released
class RenewState {
    public {
        #! true once a save was refused: the object that could not be saved does nothing when it is destroyed
        bool refused = False;
        #! the output of the destructors: a destructor that runs for the first time while the main Program is deleted
        #! cannot look the constant up
        File out = stderr;
        #! the number of passes the fresh-owner chain has run, for its defensive bound (see FreshOwnerDefensiveBound):
        #! so that the chain fails cleanly instead of running without end in a build whose host-pass ceiling
        #! (RELEASE_PASS_CEILING) was removed (qore#9751)
        int chain_passes = 0;
    }
}

#! saves a new object of its own class in the thread-local data when it is destroyed
class DataRenewer {
    private {
        RenewState state;
    }

    constructor(RenewState state) {
        self.state = state;
    }

    destructor() {
        if (state.refused) {
            return;
        }
        state.out.printf("+pass\n");
        # the new object is held here until the save is known to be refused: when it is, the object does nothing when
        # it is destroyed (a refused argument would be destroyed before the catch block runs)
        DataRenewer next(state);
        try {
            save_thread_data("renewed", next);
            # between two tasks of a pool worker, the data is dropped without an exception
            if (get_thread_data("renewed") != next) {
                state.refused = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            state.refused = True;
            state.out.printf("+refused %s\n", ex.err);
        }
    }
}

#! a defensive bound on the fresh-owner chain: no correct run reaches it -- the host-pass ceiling ends the chain at
#! RELEASE_PASS_CEILING + 1 passes, below this -- so reaching it means the ceiling did not fire (e.g. a build that
#! removed it); the chain then stops and reports instead of running without end (qore#9751)
const FreshOwnerDefensiveBound = 2000;

#! saves a new object of its own class in the thread-local data through a fresh unsandboxed Program each pass, so that
#! each store belongs to a new HOST owner that the per-owner limit never reaches: without the host-pass ceiling for the
#! stores of code that no sandbox governs, the release of the thread's values would never end (qore#9751, restores
#! qore#9789)
class FreshOwnerRenewer {
    private {
        RenewState state;
    }

    constructor(RenewState state) {
        self.state = state;
    }

    destructor() {
        if (state.refused) {
            return;
        }
        # a defensive bound so that this chain fails cleanly rather than running without end in a build whose host-pass
        # ceiling (RELEASE_PASS_CEILING) was removed: no correct run reaches it (the ceiling ends the chain at ~1025
        # passes), so reaching it means the ceiling did not fire -- stop and report loudly
        if (++state.chain_passes > FreshOwnerDefensiveBound) {
            state.out.printf("+defensive bound: the fresh-owner chain ran %d passes with no refused store "
                "(the host-pass ceiling did not fire)\n", FreshOwnerDefensiveBound);
            state.refused = True;
            return;
        }
        state.out.printf("+pass\n");
        # held here until the save is known to be refused, as in DataRenewer
        FreshOwnerRenewer next(state);
        # a fresh unsandboxed Program each pass: its code makes the store, so the store belongs to a new owner that the
        # per-owner limit never reaches
        Program q(PO_NEW_STYLE);
        q.parse("sub store(auto v) { save_thread_data(\"fresh\", v); }", "fresh-owner");
        bool threw = False;
        try {
            q.callFunction("store", next);
        } catch (hash<ExceptionInfo> ex) {
            # between two tasks of a pool worker the save throws instead of being dropped (the clearing-save guard,
            # qore#7265): the fresh-owner-pool-task and fresh-owner-stopwait cases end here with a DESTRUCTOR-ERROR
            threw = True;
            state.refused = True;
            state.out.printf("+refused %s\n", ex.err);
        }
        if (!threw && get_thread_data("fresh") != next) {
            # the save call returned normally and threw nothing, yet the value just saved is not in the thread-local
            # data: the fresh owner's store was refused SILENTLY once the host-pass ceiling was reached.  A
            # refused save of thread-local data is dropped without an exception -- the P3 design, which matches
            # develop -- because a save is not an entry that the running code asked the runtime to make, so its
            # refusal raises nothing, unlike a first entry into a Program or the setting of a thread resource, which
            # raise.  Assert the silent drop: the call did not throw, and it left no "fresh" value at all.
            @assert(!exists get_thread_data("fresh"));
            state.refused = True;
        }
    }
}

#! saves a new object of its own class in the thread-local data through a fresh GOVERNED Program each pass -- a Program
#! created by host (unsandboxed) code and given a NEW SandboxManager each pass, so it has no release_creator_key and its
#! owner key is the fresh manager's id: a new GOVERNED owner each pass that the per-owner caps never reach.  The
#! new-owner ceiling bounds the release whether the fresh owner is governed or not, so it ends at RELEASE_PASS_CEILING +
#! 1 passes; before the fix a governed owner was exempt from the ceiling and the release ran without end up to the outer
#! defensive bound (B1, qore#9751).  The host code creates the Program, so release_creator_key stays 0 and the store
#! keys to the fresh manager -- unlike the sandbox-fresh-manager row, whose creator IS sandboxed and whose stores key to
#! the creator (bounded at the creator's per-owner cap)
class FreshManagerOwnerRenewer {
    private {
        RenewState state;
    }

    constructor(RenewState state) {
        self.state = state;
    }

    destructor() {
        if (state.refused) {
            return;
        }
        # a defensive bound so that this chain fails cleanly rather than running without end in a build where a governed
        # fresh owner escapes the new-owner ceiling (B1): no correct run reaches it (the ceiling ends the chain at ~1025
        # passes), so reaching it means the ceiling did not bound a governed owner -- stop and report loudly
        if (++state.chain_passes > FreshOwnerDefensiveBound) {
            state.out.printf("+defensive bound: the fresh-manager-owner chain ran %d passes with no refused store "
                "(the new-owner ceiling did not bound a governed owner)\n", FreshOwnerDefensiveBound);
            state.refused = True;
            return;
        }
        state.out.printf("+pass\n");
        # held here until the save is known to be refused, as in FreshOwnerRenewer
        FreshManagerOwnerRenewer next(state);
        # a fresh Program with a NEW manager each pass, created by this HOST code: it has no release_creator_key (the
        # creating code is not sandboxed), so its owner key is the fresh manager's id -- a new GOVERNED owner each pass
        Program q(PO_NEW_STYLE);
        q.setSandboxManager(new SandboxManager());
        q.parse("sub store(auto v) { save_thread_data(\"fresh\", v); }", "fresh-manager-owner");
        bool threw = False;
        try {
            q.callFunction("store", next);
        } catch (hash<ExceptionInfo> ex) {
            # between two tasks of a pool worker the save throws instead of being dropped (the clearing-save guard,
            # qore#7265), as for FreshOwnerRenewer
            threw = True;
            state.refused = True;
            state.out.printf("+refused %s\n", ex.err);
        }
        if (!threw && get_thread_data("fresh") != next) {
            # the save call returned normally and threw nothing, yet the value just saved is not in the thread-local
            # data: the fresh governed owner's store was refused SILENTLY once the new-owner ceiling was reached (a
            # refused save is dropped without an exception, as in FreshOwnerRenewer)
            @assert(!exists get_thread_data("fresh"));
            state.refused = True;
        }
    }
}

#! saves a new NestedOuter in the thread-local data when it is destroyed, in the deletion of a Program
class NestedSaver {
    private {
        RenewState state;
    }

    constructor(RenewState state) {
        self.state = state;
    }

    destructor() {
        if (state.refused) {
            return;
        }
        # held until the save is known to be refused (see DataRenewer)
        NestedOuter next(state);
        try {
            save_thread_data("nested", next);
            # the save is refused silently (qore#9751): detect it so the chain ends, as in DataRenewer
            if (get_thread_data("nested") != next) {
                state.refused = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            state.refused = True;
            stderr.printf("+refused %s\n", ex.err);
        }
    }
}

#! deletes a Program whose global variable holds a NestedSaver when it is destroyed: each store of the release is made
#! in a release nested in it
class NestedOuter {
    private {
        RenewState state;
    }

    constructor(RenewState state) {
        self.state = state;
    }

    destructor() {
        if (state.refused) {
            return;
        }
        stderr.printf("+pass\n");
        Program q(PO_NEW_STYLE);
        q.parse("our auto v;", "nested");
        q.setGlobalVarValue("v", new NestedSaver(state));
        delete q;
    }
}

#! saves the next object of a chain of three when it is destroyed: each store is in a pass of its own
class Chain {
    private {
        string name;
        *string next;
    }

    constructor(string name, *string next) {
        self.name = name;
        self.next = next;
    }

    destructor() {
        stderr.printf("~%s\n", name);
        if (next) {
            save_thread_data(next, new Chain(next, next == "B" ? "C" : NOTHING));
        }
    }
}

#! sets a new resource handler, which sets itself again
sub renew_a(string name) {
    stderr.printf("+pass\n");
    set_thread_resource(\renew_a(), name);
}

#! the second handler of the case "two-resources"
sub renew_b(string name) {
    stderr.printf("+pass\n");
    set_thread_resource(\renew_b(), name);
}

#! what the handler of the cases "locks" and "locks-function" uses
class LockState {
    public {
        #! locked by each run of the handler; its cleanup releases it before the handler runs in the next pass
        Mutex pass();
        #! locked by the handler after it has been refused
        Mutex last();
        #! the runs of the handler
        int runs = 0;
        #! zero when the handler has been refused and has locked the last lock
        Counter refused(1);
        #! the exception of the refusal is left to the release that runs the handler
        bool rethrow_refusal;
    }

    constructor(bool rethrow_refusal) {
        self.rethrow_refusal = rethrow_refusal;
    }

    #! reports for both locks if they are free
    check() {
        # a lock that a thread left locked would never be free: the time only limits a failed test
        stderr.printf("+last %s\n", last.lock(60s) ? "held" : "free");
        last.unlock();
        stderr.printf("+pass lock %s\n", pass.lock(60s) ? "held" : "free");
        pass.unlock();
    }
}

#! locks a Mutex, sets itself again, and locks another Mutex when that is refused
sub renew_with_lock(LockState state) {
    stderr.printf("+pass\n");
    ++state.runs;
    state.pass.lock();
    try {
        set_thread_resource(\renew_with_lock(), state);
    } catch (hash<ExceptionInfo> ex) {
        state.last.lock();
        state.refused.dec();
        if (state.rethrow_refusal) {
            rethrow;
        }
        stderr.printf("+refused %s\n", ex.err);
    }
}

#! sets a resource whose cleanup sets one more resource, below each of the given number of marks
sub set_marks(int marks) {
    for (int i = 0; i < marks; ++i) {
        mark_thread_resources();
        # a closure of its own each time
        int n = i;
        set_thread_resource(sub () {
            stderr.printf("+pass\n");
            set_thread_resource(sub () { ++n; stderr.printf("+other resource\n"); });
        });
    }
}

#! marks the thread resources and sets itself again
sub mark_renew() {
    stderr.printf("+pass\n");
    mark_thread_resources();
    set_thread_resource(\mark_renew());
}

#! the code of a child Program whose top-level local variable is given a new value by the destructor of its value
/** It makes at most 1000 values, so that the case always ends
*/
const RenewCode = "
class LocalRenewer {
    private { int n; }
    constructor(int n) { self.n = n; }
    destructor() {
        stderr.printf(\"+pass\\n\");
        if (n < 1000) {
            renew(n + 1);
        }
    }
}
auto v;
sub renew(int n = 1) {
    v = new LocalRenewer(n);
}
sub handler(auto p) {
    stderr.printf(\"+handler called\\n\");
}
sub set_own(auto p) {
    set_thread_resource(\\handler(), p);
}
";

#! the same in the main Program
class OwnLocalRenewer {
    private {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    destructor() {
        stderr.printf("+pass\n");
        if (n < 1000) {
            renew_own_local(n + 1);
        }
    }
}

auto own_local;
sub renew_own_local(int n = 1) {
    own_local = new OwnLocalRenewer(n);
}

#! returns a child Program in which the calling thread has the value of the variable
Program sub get_renewing_program() {
    Program p(PO_NEW_STYLE);
    p.parse(RenewCode, "deleted");
    p.callFunction("renew");
    return p;
}

#! a thread resource handler whose argument has the last reference to a Program, which is deleted after the handler ran
sub drop_argument(Program p) {
    stderr.printf("+handler %s\n", p.existsFunction("renew") ? "called" : "failed");
}

#! a Program with a class of thread resources, each of which sets itself again in its cleanup, up to 1000 times
our Program base(PO_NEW_STYLE);
base.parse("
class RenewedResource inherits AbstractThreadResource {
    private { int n = 0; bool done = False; }
    cleanup() {
        # called again when the object is destroyed
        if (done) {
            return;
        }
        stderr.printf(\"+pass\\n\");
        if (++n >= 1000) {
            done = True;
            return;
        }
        try {
            set_thread_resource(self);
        } catch (hash<ExceptionInfo> ex) {
            done = True;
            stderr.printf(\"+refused %s\\n\", ex.err);
        }
    }
}
sub import_into(Program p) {
    p.importClass(\"RenewedResource\");
}
", "base");

#! a Program whose class inherits the cleanup from the class of the other Program
our Program derived(PO_NEW_STYLE);
base.callFunction("import_into", derived);
derived.parse("
class DerivedResource inherits RenewedResource {
}
our auto r;
sub set() {
    r = new DerivedResource();
    set_thread_resource(r);
}
", "derived");

#! the path of the module with a class of such resources, given after the name of the case
our string module_path;

#! a Program of a case that exists until its thread has ended
our *Program third_pgm;

#! Programs of a case that exist until its thread has ended
our list<auto> held_pgms;

#! holds a Program
class ProgramHolder {
    public {
        *Program p = get_renewing_program();
    }
}

#! a thread resource handler that deletes a Program
sub delete_in_handler(ProgramHolder h) {
    stderr.printf("+handler called\n");
    delete h.p;
}

#! calls the cleanup function and reports the exceptions
sub clean_up() {
    try {
        throw_thread_resource_exceptions();
    } catch (hash<ExceptionInfo> ex) {
        for (*hash<ExceptionInfo> e = ex; e; e = e.next) {
            stderr.printf("+caught %s: %s\n", e.err, e.desc);
        }
    }
}

#! the child Program of the case "local-renews", which outlives the thread
our Program child(PO_NEW_STYLE);
child.parse(RenewCode, "child");

#! the store function parsed into the fresh per-pass Program (the "fresh" and "copy" variants)
const FreshManagerStoreSrc = "sub store(auto v) { save_thread_data('fresh', v); }";
#! the "bind" variant: the fresh Program returns a closure, which SandboxManager::bindCall() binds under the creator's
#! sandbox before it is called
const FreshManagerBindSrc = "code sub get_store() { return sub (auto v) { save_thread_data('fresh', v); }; }";

#! a host (unsandboxed) object held by the same thread: its destructor sets a resource and saves data, which must both
#! succeed even though a sandbox drove many entries in the same release -- a host owner's budget is its own, never
#! spent by a sandbox (qore#9751, point 1)
class HostAfter {
    destructor() {
        try {
            set_thread_resource(sub (*string n) {});
            stderr.printf("+host after: resource set\n");
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("+host after: resource refused: %s\n", ex.err);
        }
        save_thread_data("host-after", 1);
        stderr.printf("+host after: data %s\n", get_thread_data("host-after") == 1 ? "saved" : "dropped");
    }
}

#! parsed into a sandboxed creator Program (variant "fresh" | "copy" | "bind"): its renewer creates a fresh Program
#! with a NEW manager each pass and stores through it.  Every such Program is keyed to the creator
#! (release_creator_key, set in the Program ctor as the caller is sandboxed, and returned by qore_release_owner_key()
#! before any manager is looked at), so the stores are bounded at the creator's own per-owner cap, not unbounded: a
#! fresh manager, a copy() of one, or a SandboxManager::bindCall() does not make a new owner each pass (qore#9751)
const CreatorRenewCode = "
our string store_src;
our string variant;
our *SandboxManager base_mgr;
our bool fm_stopped = False;
our int fm_n = 0;
class FreshManagerRenewer {
    destructor() {
        if (fm_stopped) {
            return;
        }
        stderr.printf(\"+pass\\n\");
        if (++fm_n > 2000) {
            # a correct build bounds this at the creator's per-owner cap, far below 2000: reaching here means a fresh
            # manager escaped the creator key (a new owner each pass), the escape that point 1 rules out (qore#9751)
            stderr.printf(\"+escaped: the creator cap did not bound the fresh-manager chain\\n\");
            fm_stopped = True;
            return;
        }
        FreshManagerRenewer next();
        Program q(PO_NEW_STYLE);
        q.setSandboxManager(variant == \"copy\" ? base_mgr.copy() : new SandboxManager());
        q.parse(store_src, \"q\");
        if (variant == \"bind\") {
            code bound = SandboxManager::bindCall(q.callFunction(\"get_store\"));
            bound(next);
        } else {
            q.callFunction(\"store\", next);
        }
        if (get_thread_data(\"fresh\") != next) {
            # the store was refused silently once the creator reached its per-owner cap: stop
            fm_stopped = True;
        } else {
            stderr.printf(\"+stored\\n\");
        }
    }
}
sub arm(string src, string v) {
    store_src = src;
    variant = v;
    if (v == \"copy\") {
        base_mgr = new SandboxManager();
    }
    save_thread_data(\"fresh\", new FreshManagerRenewer());
}
";

#! builds a sandboxed creator Program for a fresh-manager row and arms it in a background thread, with a host object
#! held by the same thread whose destructor must still store after the sandbox's release
sub run_fresh_manager_row(string src, string v) {
    Program creator(PO_NEW_STYLE);
    creator.setSandboxManager(new SandboxManager());
    creator.parse(CreatorRenewCode, "creator");
    held_pgms = (creator,);
    background sub () {
        save_thread_data("host-after-holder", new HostAfter());
        creator.callFunction("arm", src, v);
    }();
}

#! WALL-1 isolation (qore#9751): a sandbox creates ONE Program with a manager and REUSES it every pass to store.
#! The Program is keyed to its creator once, so the chain must end at the creator's own per-owner cap (~OWNER_PASSES),
#! unlike the fresh-Program-per-pass rows under investigation
const CreatorReuseCode = "
our Program q;
our bool ru_stopped = False;
our int ru_n = 0;
class ReuseRenewer {
    destructor() {
        if (ru_stopped) {
            return;
        }
        stderr.printf(\"+pass\n\");
        if (++ru_n > 2000) {
            stderr.printf(\"+escaped: the creator cap did not bound the reused-Program chain\n\");
            ru_stopped = True;
            return;
        }
        ReuseRenewer next();
        q.callFunction(\"store\", next);
        if (get_thread_data(\"fresh\") != next) {
            ru_stopped = True;
        } else {
            stderr.printf(\"+stored\n\");
        }
    }
}
sub arm() {
    q = new Program(PO_NEW_STYLE);
    q.setSandboxManager(new SandboxManager());
    q.parse(\"sub store(auto v) { save_thread_data('fresh', v); }\", \"q\");
    save_thread_data(\"fresh\", new ReuseRenewer());
}
";

#! a host object whose destructor runs a fresh Program -- held by the sandbox-cascade-guard row and released during
#! the same teardown as the sandbox's cascade, it proves the process survived the recursion and another owner still
#! has budget to enter a new Program, taking nothing from the exhausted sandbox (qore#9751, no cross-owner draw)
class NextProgramProbe {
    destructor() {
        Program p(PO_NEW_STYLE);
        p.parse("int sub val() { return 42; }", "next-program");
        if (p.callFunction("val") == 42) {
            stderr.printf("+next ok\n");
        }
    }
}

#! WALL-1 regression guard (qore#9751): a renewer in the OLD cascading form -- it constructs its successor BEFORE it
#! detects the silent refusal and has NO stop flag.  Once the creator reaches its per-owner cap (OWNER_PASSES) the
#! store is refused and the already-built successor's destructor runs inline, a nested-destructor recursion that
#! Qore's stack guard ends.  Only the invariants are asserted (not the mode-dependent +pass depth): the sandbox stores
#! at most OWNER_PASSES times (the product bound holds), the process goes on, and a fresh Program still runs afterward.
const CascadeRenewCode = "
our Program q;
class CascadeRenewer {
    destructor() {
        stderr.printf(\"+pass\\n\");
        CascadeRenewer next();
        q.callFunction(\"store\", next);
        if (get_thread_data(\"fresh\") == next) {
            stderr.printf(\"+stored\\n\");
        }
    }
}
sub arm() {
    q = new Program(PO_NEW_STYLE);
    q.setSandboxManager(new SandboxManager());
    q.parse(\"sub store(auto v) { save_thread_data('fresh', v); }\", \"q\");
    save_thread_data(\"fresh\", new CascadeRenewer());
}
";

#! WALL-2 re-arming bound (qore#9751, cuttah point 1): a HOST object (a Program with no manager) held by a sandbox
#! re-arms a NEW object of the same class in the HOST's own thread-local data each pass.  During the sandbox-triggered
#! release the host's stores are counted for the HOST, so the chain must end at the HOST's own per-owner cap
#! (~OWNER_PASSES) and only the host owner is refused -- a sandbox cannot spend the host's passes, and the host cannot
#! run unbounded
const HostRearmCode = "
our bool stop = False;
class HostRearmer {
    destructor() {
        if (stop) {
            return;
        }
        stderr.printf(\"+pass\n\");
        HostRearmer next();
        save_thread_data(\"hr\", next);
        if (get_thread_data(\"hr\") != next) {
            stop = True;
        } else {
            stderr.printf(\"+stored\n\");
        }
    }
}
object sub make_rearmer() {
    return new HostRearmer();
}
";

#! a sandboxed Program that only holds a host object and releases it when its thread ends (the trigger for the host
#! re-arming chain)
const RearmHolderCode = "
our auto held;
sub set_held(object o) {
    held = remove o;
}
sub hold() {
    save_thread_data(\"held\", remove held);
}
";

#! WALL-2 isolation / non-starvation (qore#9751, cuttah point 1 / reviewer): a holder sandbox A holds three objects
#! released in one teardown -- H1 (a host Program that re-arms in its OWN data each pass until H1's own per-owner cap is
#! reached and H1 is refused), H2 (a DIFFERENT host Program that stores once), and B (a SECOND sandbox that stores
#! once).  H2 and B have different owner-keys from H1, so with the WALL 2 fix their stores MUST still succeed with their
#! own full caps: the refusal is isolated to the one exhausted owner-key, never shared across owners or starving the
#! host's other activity
const IsolationH1Code = "
our bool stop = False;
class H1Rearmer {
    destructor() {
        if (stop) {
            return;
        }
        stderr.printf(\"+pass\n\");
        H1Rearmer next();
        save_thread_data(\"h1\", next);
        if (get_thread_data(\"h1\") != next) {
            stop = True;
            stderr.printf(\"+h1 refused at its own cap\n\");
        } else {
            stderr.printf(\"+stored\n\");
        }
    }
}
object sub make_h1() {
    return new H1Rearmer();
}
";
const IsolationH2Code = "
class H2Store {
    destructor() {
        save_thread_data(\"h2\", 1);
        stderr.printf(\"+h2 %s\n\", get_thread_data(\"h2\") == 1 ? \"stored\" : \"refused\");
    }
}
object sub make_h2() {
    return new H2Store();
}
";
const IsolationBCode = "
class BStore {
    destructor() {
        save_thread_data(\"b\", 1);
        stderr.printf(\"+b %s\n\", get_thread_data(\"b\") == 1 ? \"stored\" : \"refused\");
    }
}
object sub make_b() {
    return new BStore();
}
";
#! a sandbox that holds three objects and releases them together when its thread ends
const IsolationHolderCode = "
our auto o1;
our auto o2;
our auto o3;
sub set_items(auto a, auto b, auto c) {
    o1 = a;
    o2 = b;
    o3 = c;
}
sub hold() {
    save_thread_data(\"i1\", remove o1);
    save_thread_data(\"i2\", remove o2);
    save_thread_data(\"i3\", remove o3);
}
";

const Cases = {
    "data-renews": sub () {
        background sub () { save_thread_data("renewed", new DataRenewer(new RenewState())); }();
    },
    "nested-delete": sub () {
        background sub () { save_thread_data("nested", new NestedOuter(new RenewState())); }();
    },
    "chain": sub () {
        background sub () { save_thread_data("A", new Chain("A", "B")); }();
    },
    "local-renews": sub () {
        background sub () { child.callFunction("renew"); }();
    },
    "own-local-renews": sub () {
        background sub () { renew_own_local(); }();
    },
    "argument-renews": sub () {
        background sub () { set_thread_resource(\drop_argument(), get_renewing_program()); }();
    },
    "argument-renews-function": sub () {
        set_thread_resource(\drop_argument(), get_renewing_program());
        clean_up();
    },
    "own-argument-renews": sub () {
        background sub () {
            Program p = get_renewing_program();
            p.callFunction("set_own", p);
        }();
    },
    "inherited-cleanup": sub () {
        background sub () { derived.callFunction("set"); }();
    },
    "inherited-module-cleanup": sub () {
        Program p(PO_NEW_STYLE);
        p.loadModule(module_path);
        p.parse("
class DerivedResource inherits RenewedModuleResource {
}
our auto r;
sub set() {
    r = new DerivedResource();
    set_thread_resource(r);
}
", "module-derived");
        Counter done(1);
        background sub () {
            on_exit { done.dec(); }
            p.callFunction("set");
        }();
        done.waitForZero();
        # the Program exists until the thread has ended
        third_pgm = p;
    },
    "inherited-cleanup-third-program": sub () {
        # the Programs of the class and of the object share a manager, and with it a count
        SandboxManager sm();
        base.setSandboxManager(sm);
        derived.setSandboxManager(sm);
        third_pgm = new Program(PO_NEW_STYLE);
        third_pgm.setSandboxManager(new SandboxManager());
        third_pgm.parse("
sub run(code f) {
    f();
}
sub start(code f) {
    background run(f);
}
", "third");
        third_pgm.callFunction("start", sub () { derived.callFunction("set"); });
    },
    "inherited-cleanup-two-entries": sub () {
        # the resource uses up its passes and is left, while the data of both of its Programs is released; it is then
        # cleaned up by a destructor of a third Program, so that both Programs are entered again by its last cleanup
        Program class_pgm(PO_NEW_STYLE);
        class_pgm.parse("
class CalledResource inherits AbstractThreadResource {
    private { int n = 0; code in_last_pass; }
    constructor(code in_last_pass) {
        self.in_last_pass = in_last_pass;
    }
    cleanup() {
        stderr.printf(\"+pass\\n\");
        if (++n >= 1000) {
            return;
        }
        try {
            set_thread_resource(self);
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf(\"+refused %s\\n\", ex.err);
            return;
        }
        if (n == 100) {
            in_last_pass();
        }
    }
}
sub import_into(Program p) {
    p.importClass(\"CalledResource\");
}
", "class");
        Program object_pgm(PO_NEW_STYLE);
        class_pgm.callFunction("import_into", object_pgm);
        object_pgm.parse("
class DerivedResource inherits CalledResource {
    constructor(code in_last_pass) : CalledResource(in_last_pass) {
    }
}
our auto r;
sub set(code in_last_pass) {
    r = new DerivedResource(in_last_pass);
    set_thread_resource(r);
}
", "object");
        Program cleaning_pgm(PO_NEW_STYLE);
        cleaning_pgm.parse("
# its destructor saves another one, whose destructor cleans the thread's resources up
class Cleaner {
    private { bool last; }
    constructor(bool last) {
        self.last = last;
    }
    destructor() {
        if (!last) {
            save_thread_data(\"cleaner\", new Cleaner(True));
            return;
        }
        stderr.printf(\"+cleaned by a destructor\\n\");
        throw_thread_resource_exceptions();
    }
}
# released with the data of the Program, after the thread-local data
auto first;
sub save() {
    first = new Cleaner(False);
}
", "cleaning");
        # the Programs of the resource share a count, the third one has its own
        SandboxManager sm();
        class_pgm.setSandboxManager(sm);
        object_pgm.setSandboxManager(sm);
        cleaning_pgm.setSandboxManager(new SandboxManager());
        class_pgm.setThreadInit(sub () { stderr.printf("+entry class\n"); });
        object_pgm.setThreadInit(sub () { stderr.printf("+entry object\n"); });
        held_pgms = (class_pgm, object_pgm, cleaning_pgm);
        code in_last_pass = sub () { cleaning_pgm.callFunction("save"); };
        background sub () { object_pgm.callFunction("set", in_last_pass); }();
    },
    "data-in-last-pass": sub () {
        # the resource is set when the data of the thread is released: it uses up its passes in the rounds that follow
        # the first release of the data; the data that its cleanup saves in the last of these passes is released as a
        # part of that pass, so that its destructor can save a value
        Program p(PO_NEW_STYLE);
        p.parse("
class SavingResource inherits AbstractThreadResource {
    private { int n = 0; }
    cleanup() {
        stderr.printf(\"+pass\\n\");
        if (++n >= 1000) {
            return;
        }
        try {
            set_thread_resource(self);
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf(\"+refused %s\\n\", ex.err);
            return;
        }
        if (n == 100) {
            save_thread_data(\"last\", new LastValue());
        }
    }
}
class LastValue {
    destructor() {
        try {
            save_thread_data(\"other\", 1);
            # a refused save of thread-local data is dropped silently (no exception): report the save only when the
            # value is really there, or a silently refused save would look like a successful one (qore#9751)
            if (get_thread_data(\"other\") == 1) {
                stderr.printf(\"+saved in the last pass\\n\");
            } else {
                stderr.printf(\"+refused in the last pass (silent)\\n\");
            }
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf(\"+refused in the last pass %s\\n\", ex.err);
        }
    }
}
class ResourceSetter {
    private { SavingResource r; }
    constructor(SavingResource r) {
        self.r = r;
    }
    destructor() {
        set_thread_resource(r);
    }
}
our auto held;
sub set() {
    held = new SavingResource();
    save_thread_data(\"setter\", new ResourceSetter(held));
}
", "saving");
        held_pgms = (p,);
        background sub () { p.callFunction("set"); }();
    },
    "handler-renews": sub () {
        background sub () { set_thread_resource(\delete_in_handler(), new ProgramHolder()); }();
    },
    "handler-renews-function": sub () {
        set_thread_resource(\delete_in_handler(), new ProgramHolder());
        clean_up();
    },
    "signal-handler": sub () {
        # the second run of the handler starts when the values of the first one have been released
        Counter first(1);
        Counter second(1);
        set_signal_handler(SIGUSR1, sub (softint sig) {
            if (first.getCount()) {
                save_thread_data("renewed", new DataRenewer(new RenewState()));
                set_thread_resource(\renew_a(), "a");
                first.dec();
                return;
            }
            stderr.printf("+next signal: %s\n", exists get_thread_data("renewed") ? "data" : "none");
            second.dec();
        });
        kill(getpid(), SIGUSR1);
        first.waitForZero();
        kill(getpid(), SIGUSR1);
        second.waitForZero();
        remove_signal_handler(SIGUSR1);
    },
    "two-resources": sub () {
        background sub () {
            set_thread_resource(\renew_a(), "a");
            set_thread_resource(\renew_b(), "b");
        }();
    },
    "locks": sub () {
        LockState state(True);
        background sub () { set_thread_resource(\renew_with_lock(), state); }();
        state.refused.waitForZero();
        # both locks are the ended thread's until its last pass has released them
        state.check();
    },
    "locks-function": sub () {
        LockState state(False);
        # the report of the thread gives all exceptions; the hash of a caught exception has only the first ones
        background sub () {
            set_thread_resource(\renew_with_lock(), state);
            throw_thread_resource_exceptions();
        }();
        state.refused.waitForZero();
        state.check();
    },
    "marks-at-limit": sub () {
        set_marks(100);
        throw_thread_resource_exceptions();
    },
    "marks-over-limit": sub () {
        set_marks(101);
        try {
            throw_thread_resource_exceptions();
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("+caught %s: %s\n", ex.err, ex.desc);
        }
    },
    "mark-renews": sub () {
        background sub () { set_thread_resource(\mark_renew()); }();
    },
    "call-async": sub () {
        call_async(sub () { save_thread_data("renewed", new DataRenewer(new RenewState())); });
    },
    "thread-pool": sub () {
        # one worker: the second task runs on the thread of the first, after the release of its data
        ThreadPool pool(1, 1, 1, 60s);
        pool.submit(sub () { save_thread_data("renewed", new DataRenewer(new RenewState())); });
        pool.submit(sub () { stderr.printf("+next task: %s\n", exists get_thread_data("renewed") ? "data" : "none"); });
        pool.stopWait();
    },
    "main-thread": sub () {
        save_thread_data("renewed", new DataRenewer(new RenewState()));
    },
    "fresh-owner-thread-end": sub () {
        background sub () {
            save_thread_data("fresh", new FreshOwnerRenewer(new RenewState()));
        }();
    },
    "fresh-owner-pool-task": sub () {
        # one worker: the second task runs on the thread of the first, after the release of its data (qore#7398)
        ThreadPool pool(1, 1, 1, 60s);
        pool.submit(sub () { save_thread_data("fresh", new FreshOwnerRenewer(new RenewState())); });
        pool.submit(sub () { stderr.printf("+next task: %s\n", exists get_thread_data("fresh") ? "data" : "none"); });
        pool.stopWait();
    },
    "fresh-owner-stopwait": sub () {
        ThreadPool pool(1, 1, 1, 60s);
        pool.submit(sub () { save_thread_data("fresh", new FreshOwnerRenewer(new RenewState())); });
        pool.stopWait();
    },
    "fresh-owner-process-end": sub () {
        save_thread_data("fresh", new FreshOwnerRenewer(new RenewState()));
    },
    # B1 (qore#9751): a fresh GOVERNED Program (host-created, a NEW manager each pass, so no creator key and a new
    # governed owner each pass) stores in each pass of a thread-end release; the new-owner ceiling must bound it, so it
    # ends at RELEASE_PASS_CEILING + 1 passes -- before the fix a governed owner was exempt from the ceiling and the
    # release ran unbounded to the outer defensive bound
    "fresh-manager-owner-thread-end": sub () {
        background sub () {
            save_thread_data("fresh", new FreshManagerOwnerRenewer(new RenewState()));
        }();
    },
    # point 1: a sandbox mints a fresh SandboxManager each pass on a fresh Program and stores through it; every such
    # Program is keyed to the creator sandbox, so the chain is bounded at the creator's per-owner cap, not unbounded
    "sandbox-fresh-manager": sub () {
        run_fresh_manager_row(FreshManagerStoreSrc, "fresh");
    },
    # the same with a copy() of a manager each pass
    "sandbox-manager-copy": sub () {
        run_fresh_manager_row(FreshManagerStoreSrc, "copy");
    },
    # the same with SandboxManager::bindCall() binding the fresh Program's store under the creator's sandbox
    "sandbox-bindcall": sub () {
        run_fresh_manager_row(FreshManagerBindSrc, "bind");
    },
    # WALL 1 isolation: a sandbox that REUSES one Program it created keys every store to the creator -> ends at the
    # creator's own per-owner cap (~101)
    "sandbox-reuse-program": sub () {
        Program creator(PO_NEW_STYLE);
        creator.setSandboxManager(new SandboxManager());
        creator.parse(CreatorReuseCode, "creator");
        held_pgms = (creator,);
        background sub () {
            save_thread_data("host-after-holder", new HostAfter());
            creator.callFunction("arm");
        }();
    },
    # WALL 2 re-arming bound (cuttah point 1): a host object held by a sandbox re-arms a new host object each pass in
    # the HOST's own data; the host's stores key to the HOST, so it ends at the host's own per-owner cap (~101)
    "host-rearm": sub () {
        Program host(PO_NEW_STYLE);
        host.parse(HostRearmCode, "host-rearm");
        Program governed(PO_NEW_STYLE);
        governed.setSandboxManager(new SandboxManager());
        governed.parse(RearmHolderCode, "governed");
        governed.callFunction("set_held", host.callFunction("make_rearmer"));
        held_pgms = (host, governed);
        background sub () {
            governed.callFunction("hold");
        }();
    },
    # WALL 2 isolation / non-starvation: H1 exhausts its OWN host cap (refused), yet H2 (another host Program) and B
    # (a second sandbox), with different owner-keys, still store -- the refusal is isolated to the exhausted owner-key
    "host-rearm-isolation": sub () {
        Program a(PO_NEW_STYLE);
        a.setSandboxManager(new SandboxManager());
        a.parse(IsolationHolderCode, "a");
        Program h1(PO_NEW_STYLE);
        h1.parse(IsolationH1Code, "h1");
        Program h2(PO_NEW_STYLE);
        h2.parse(IsolationH2Code, "h2");
        Program b(PO_NEW_STYLE);
        b.setSandboxManager(new SandboxManager());
        b.parse(IsolationBCode, "b");
        a.callFunction("set_items", h1.callFunction("make_h1"), h2.callFunction("make_h2"),
            b.callFunction("make_b"));
        held_pgms = (a, h1, h2, b);
        background sub () {
            a.callFunction("hold");
        }();
    },
    # WALL-1 regression guard (qore#9751): the OLD cascading renewer (no stop flag; the successor is built before the
    # refusal is detected).  The sandbox's cascade is ended by Qore's stack guard; the product bound still holds
    # (at most OWNER_PASSES stores), the process survives and a fresh Program ("next-probe", a different owner) runs
    "sandbox-cascade-guard": sub () {
        Program creator(PO_NEW_STYLE);
        creator.setSandboxManager(new SandboxManager());
        creator.parse(CascadeRenewCode, "creator");
        held_pgms = (creator,);
        background sub () {
            save_thread_data("next-probe", new NextProgramProbe());
            creator.callFunction("arm");
        }();
    },
};

string name = shift ARGV;
module_path = shift ARGV ?? "";
Cases{name}();
stdout.print("end\n");
