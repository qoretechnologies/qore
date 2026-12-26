# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%requires FsUtil
%requires ../../TestInterpreter.qm
%requires ../../ExecModeHarness.qm

#! The values that code stores again each time that the values of an ending thread are released (qore#9751)
/** Destructors can save new thread-local data and give top-level local variables new values, and thread resource
    handlers can set new resources, while the thread's values are released.  The release runs in passes; the code of a
    Program that stored new values in too many passes of the release is refused more, so that the release ends.  A
    refused save of thread-local data is dropped without an exception (as on develop); a refused thread resource or
    first entry into a Program raises an exception.  The code of the Programs that no sandbox governs is refused
    together after a common number of passes, so that a release in which a fresh Program stores in each pass ends as
    well; a mark is never refused.  A chain of values that each store one value is released completely.  A builtin lock
    that a handler takes is not refused, also after the limit: it is released and reported when the values are
    released, and no lock stays held.

    Each case of thread-end-release-bound/cases.q runs in a process of its own; the process ends normally, which waits
    for its threads, so no case waits for a time.  Each execution mode and the qcc-compiled executable have a test file
    of their own: the cases create a Program in each of about 100 passes, which takes minutes with ThreadSanitizer.
*/
public class ThreadEndReleaseBoundTest inherits QUnit::Test {
    public {
        #! the exception of a refused thread resource
        const ResourceRefused = "THREAD-RESOURCE-ERROR: cannot set a thread resource while the thread's values are "
            "released: the limit of 100 passes of a release in which the code can store new values has been reached";

        #! the exception of a refused first entry into a Program
        const EntryRefused = "PROGRAM-ERROR: the code of the Program cannot run while the thread's values are "
            "released: the limit of 256 passes of a release in which the code can store new values has been reached";

        #! the per-owner cap on a release's regular stores (OWNER_PASSES in lib/thread.cpp)
        const OwnerPasses = 100;

        #! for each case: the events other than "+pass", in order, and the exact number of "+pass" lines
        const Expected = {
            # one owner saves a new value each pass: its save is refused silently after OWNER_PASSES (100) passes of
            # its own, so the release ends without an exception (qore#9751, as on develop)
            "data-renews": {"events": (), "passes": 101},
            "chain": {"events": ("~A", "~B", "~C"), "passes": 0},
            # each store is made in the deletion of a Program that the release runs: the outer release counts it too;
            # the save is refused silently after the owner's 100 passes
            "nested-delete": {"events": (), "passes": 101},
            # each pass releases the variable twice: its value, while the thread has its data in the Program (the new
            # value needs no first entry), then with that data (the destructor makes a first entry, which is counted);
            # the first entries of the one owner are refused after FIRST_ENTRY_PASSES (256) of its own, so ~2*256 passes
            "local-renews": {"events": (EntryRefused,), "passes": 513},
            "own-local-renews": {"events": (EntryRefused,), "passes": 513},
            # the same in a Program that is deleted with the argument of a resource, or by the handler of a resource:
            # one first entry each pass, refused at 256
            "argument-renews": {"events": ("+handler called", EntryRefused), "passes": 257},
            "argument-renews-function": {"events": ("+handler called", "+caught " + EntryRefused),
                "passes": 257},
            # the resource is one of the deleted Program, which its cleanup can enter once more
            "own-argument-renews": {"events": ("+handler called", EntryRefused), "passes": 258},
            # the cleanup of an object runs in the Program of the class that it inherits the method from, an imported
            # class or a class of a module; the last one runs too, after the thread's data in this Program has been
            # released; the renewing resource is refused after the owner's 100 passes
            "inherited-cleanup": {"events": ("+refused THREAD-RESOURCE-ERROR",), "passes": 101},
            "inherited-module-cleanup": {"events": ("+refused THREAD-RESOURCE-ERROR",), "passes": 101},
            # the thread is one of a third Program: the last cleanup enters only the Program of the class (see
            # "inherited-cleanup-two-entries" for both Programs)
            "inherited-cleanup-third-program": {"events": ("+refused THREAD-RESOURCE-ERROR",), "passes": 101},
            # both Programs of the resource are entered again by its last cleanup
            "inherited-cleanup-two-entries": {"events": ("+entry object", "+entry class", "+cleaned by a destructor",
                "+entry object", "+entry class", "+refused THREAD-RESOURCE-ERROR"), "passes": 101},
            "data-in-last-pass": {"events": ("+saved in the last pass", "+refused THREAD-RESOURCE-ERROR"),
                "passes": 101},
            "handler-renews": {"events": ("+handler called", EntryRefused), "passes": 257},
            "handler-renews-function": {"events": ("+handler called", "+caught " + EntryRefused),
                "passes": 257},
            # the data and then the resources of a signal handler are released after each run of it: the save is
            # refused silently (no DESTRUCTOR-ERROR), the renewing resource is refused after 100 passes
            "signal-handler": {"events": (ResourceRefused, "+next signal: none"),
                "passes": 102, "signals": True},
            "two-resources": {"events": (ResourceRefused, ResourceRefused), "passes": 202},
            # the lock errors are counted (see checkCases()): one for each lock that a handler left locked
            "locks": {"events": (ResourceRefused, "+last free", "+pass lock free"), "passes": 101,
                "locks": True},
            "locks-function": {"events": ("+refused THREAD-RESOURCE-ERROR", "+last free", "+pass lock free"),
                "passes": 101, "locks": True},
            # each mark takes one pass: the resource set by the routine of the 101st one is refused (a mark itself is
            # never refused, qore#9751)
            "marks-at-limit": {"events": (map "+other resource", xrange(100)), "passes": 100},
            "marks-over-limit": {"events": (map "+other resource", xrange(100)) + ("+caught " + ResourceRefused,),
                "passes": 101},
            # a mark is never refused: the chain ends at the resource it also sets, refused after 100 passes
            "mark-renews": {"events": (ResourceRefused,), "passes": 101},
            "call-async": {"events": (), "passes": 101},
            # between two tasks of a pool worker, the data is cleared: a value saved while the values saved during the
            # clearing are freed is refused at once, before the limit of the passes is reached (qore#7265)
            "thread-pool": {"events": ("+refused DESTRUCTOR-ERROR", "+next task: none"), "passes": 2},
            # at the end of the process, the data of the main thread is released when the main Program is deleted; the
            # save is refused silently after the owner's 100 passes
            "main-thread": {"events": (), "passes": 101},
            # a fresh unsandboxed Program stores in each pass, so each store is a new HOST owner that the per-owner cap
            # (100) never reaches: the host-pass ceiling (RELEASE_PASS_CEILING) is the one bound that ends it, since the
            # common count was dropped -- a host owner is bounded by its own caps plus the ceiling (qore#9751 variant B;
            # restores qore#9789).  The count is at the ceiling to show the ceiling, not a per-owner cap, ends it.
            # confirmed by the variant-B build in all four modes (ast/ir/jit/tiered): the host-pass ceiling ends it
            "fresh-owner-thread-end": {"events": (), "passes": 1025},
            # the same at the end of the process, when the main Program is deleted
            "fresh-owner-process-end": {"events": (), "passes": 1025},
            # B1 (qore#9751): a fresh GOVERNED Program (host-created, a NEW SandboxManager each pass -> no creator key, a
            # new governed owner each pass) stores in each pass.  Before the fix a governed owner was exempt from the
            # host ceiling and the release ran unbounded (to the ~2000 outer defensive bound).  The fix bounds a new
            # owner by the ceiling whether governed or not, so the release ends at RELEASE_PASS_CEILING + 1 (1025)
            # passes, NOT the outer bound; no "+defensive bound" line may appear (that would mean the ceiling did not
            # fire for a governed owner)
            "fresh-manager-owner-thread-end": {"events": (), "passes": 1025},
            # between two tasks of a pool worker (and at stopWait()) the fresh-owner save is refused at once by the
            # clearing-save guard (qore#7265), before the host-pass ceiling is reached: the release ends after 2 passes
            "fresh-owner-pool-task": {"events": ("+refused DESTRUCTOR-ERROR", "+next task: none"), "passes": 2},
            "fresh-owner-stopwait": {"events": ("+refused DESTRUCTOR-ERROR",), "passes": 2},
            # point 1 (qore#9751): a sandbox that mints a fresh manager (or a copy, or a bindCall) on a fresh Program
            # each pass is bounded at the CREATOR's own per-owner cap (OWNER_PASSES, 100) -- the store keys to the
            # creator, not to the fresh manager -- so the chain ends and the host object's own store still works.
            # no "+escaped" line may appear (that would mean a fresh manager escaped the creator key)
            "sandbox-fresh-manager": {"guard": True, "events": ("+host after: resource set", "+host after: data saved"),
                "passes": 101},
            "sandbox-manager-copy": {"guard": True, "events": ("+host after: resource set", "+host after: data saved"),
                "passes": 101},
            # bindCall keys the store to the creator too: the 101 sandbox stores all key to the creator, op caps
            # at OWNER_PASSES; the fixture must use "code sub get_store()" (a bare "code get_store()" parses as a
            # variable declaration, which the guard below now catches)
            "sandbox-bindcall": {"guard": True, "events": ("+host after: resource set", "+host after: data saved"),
                "passes": 101},
            # WALL 1 isolation: a sandbox reusing ONE Program keys every store to the creator -> creator's own cap
            "sandbox-reuse-program": {"guard": True, "events": ("+host after: resource set", "+host after: data saved"),
                "passes": 101},
            # WALL 2 re-arming (cuttah point 1): a host object re-arms in the HOST's own data each pass during a
            # sandbox-triggered release -> ends at the HOST's own cap, only the host owner refused
            "host-rearm": {"guard": True, "events": (), "passes": 101},
            # WALL 2 isolation / non-starvation: H1 exhausts its own host cap (refused) yet H2 (another host Program)
            # and B (a second sandbox) still store -- refusal isolated to the one exhausted owner-key.  The "+h2 stored"
            # and "+b stored" events are deterministic (single stores, own caps intact); only their ORDER relative to
            # "+h1 refused at its own cap" depends on the release order.  "+h2 stored" and "+b stored" MUST appear
            # (never "+h2 refused"/"+b refused"), proving the refusal is not shared across owners
            "host-rearm-isolation": {"guard": True,
                "events": ("+h2 stored", "+b stored", "+h1 refused at its own cap"), "passes": 101},
            # WALL-1 regression guard (qore#9751): the OLD cascading renewer (no stop flag; successor built
            # before the refusal is seen).  Qore's stack guard ends the recursion; only invariants are
            # checked (the cascade branch of checkCases): at most OwnerPasses successful stores (product
            # bound), the process survives, and a fresh Program still runs afterward ("+next ok"); the
            # +pass depth and the stack-guard reports are mode-dependent and are not asserted
            "sandbox-cascade-guard": {"guard": True, "cascade": True},
        };
    }

    private {
        string cases;
        #! the path of the module of the case "inherited-module-cleanup"
        string module_path;
    }

    #! creates the test of one execution mode, or of a compiled executable without one
    constructor(string name, *string mode) : QUnit::Test(name, "1.0", \ARGV) {
        string dir = get_script_dir() + DirSep + "thread-end-release-bound" + DirSep;
        cases = dir + "cases.q";
        module_path = dir + "RenewedResourceModule.qm";
        if (mode) {
            addTestCase("the release of an ending thread's values ends: " + mode, \testMode(), mode);
        } else {
            addTestCase("the release of an ending thread's values ends: qcc", \testCompiled());
        }
        set_return_value(main());
    }

    #! checks each case in one execution mode
    testMode(string mode) {
        checkCases(TestInterpreter::qore_interpreter(), sprintf("--exec-mode=%s %s", mode, cases), mode);
    }

    #! checks each case in a compiled executable
    testCompiled() {
        *string qcc = TestInterpreter::qcc_compiler();
        if (!qcc) {
            testSkip("qcc is not available");
        }
        TmpDir tmp("qore-thread-end-release-bound-");
        string exe = tmp.path + DirSep + "cases";
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s -o %s %s", qcc, exe, cases));
        assertEq(0, r.rc, "qcc: " + r.stderr);
        checkCases(exe, "", "qcc");
    }

    #! runs each case with the given executable and arguments and checks its exit status and what ran
    private checkCases(string bin, string args, string label) {
        foreach hash<auto> i in (Expected.pairIterator()) {
            if (i.value.signals && !Option::HAVE_SIGNAL_HANDLING) {
                continue;
            }
            # all exceptions of a report are checked: by default it ends after 10
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(
                sprintf("QORE_EXCEPTION_REPORT_LIMIT=1000 %s%s %s %s %s", bin, i.value.signals ? "" : " -b", args,
                    i.key, module_path));
            string name = sprintf("%s: %s", label, i.key);
            assertEq(0, r.rc, name + ": exit status: " + r.stderr);
            assertEq("end\n", r.stdout, name + ": the main thread ended");
            list<string> lines = map $1.split(", arg: ")[0], r.stderr.split("\n"), $1 =~ /^([~+]|[A-Z-]+: )/;
            int passes = (select lines, $1 == "+pass").size();
            list<string> events = (select lines, $1 != "+pass") ?? ();
            if (i.value.guard) {
                # (qore#9751 robustness) the point-1 rows: the inner Programs must parse -- a swallowed parse error
                # (as in the first bindcall fixture) made the row churn with no store -- and at least one store must
                # be counted, so a row that silently does nothing fails loudly; both are checked before the pass
                # count, and a parse error's text reaches the failure message
                list<string> parse_errs = (select r.stderr.split("\n"), $1 =~ /PARSE-EXCEPTION/) ?? ();
                assertEq((), parse_errs, name + ": the inner Program parsed (no swallowed parse exception)");
                int stored = (select events, $1 == "+stored").size();
                assertTrue(stored > 0, name + ": at least one store was counted");
                events = (select events, $1 != "+stored") ?? ();
                if (i.value.cascade) {
                    # the OLD cascading renewer: the product bound holds (at most OwnerPasses successful stores), the
                    # process survives (rc 0 and stdout "end" above), and a fresh Program still runs afterward in
                    # another owner's budget ("+next ok"); the +pass depth and stack-guard reports are not asserted
                    assertTrue(stored <= OwnerPasses, name + ": the sandbox stored at most OwnerPasses (product bound)");
                    assertTrue(inlist("+next ok", events), name + ": a fresh Program runs afterward (no cross-owner draw)");
                } else {
                    assertEq(i.value.events, events, name);
                    assertEq(i.value.passes, passes, name + ": passes");
                }
            } else if (i.value.locks) {
                # each handler left one lock locked, and the refused one a second lock; the main thread gets a lock when
                # it is released, before or after it is reported: the order of its lines and the reports is not fixed
                assertEq(passes + 1, (select events, $1 =~ /^LOCK-ERROR: /).size(), name + ": each lock is reported");
                events = sort((select events, $1 !~ /^LOCK-ERROR: /) ?? ());
                assertEq(sort(i.value.events), events, name);
                assertEq(i.value.passes, passes, name + ": passes");
            } else {
                assertEq(i.value.events, events, name);
                assertEq(i.value.passes, passes, name + ": passes");
            }
        }
    }
}
