#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%allow-weak-references

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires QUnit
%requires ../../../TestInterpreter.qm

%exec-class ListPushAllocFailureTest

#! counts the objects of the test that are made and destroyed
/** The member of a Counted object: it is made before the arguments of the object's constructor, so an object whose
    construction fails while they are made is counted, and one that is not released then is found
*/
class CountToken {
    constructor() {
        ++Counted::created;
    }

    destructor() {
        ++Counted::destroyed;
    }
}

class Counted {
    public {
        #! the objects of the test that were made
        static int created = 0;
        #! the objects of the test that were destroyed
        static int destroyed = 0;
    }

    public {
        #! the key of the object for sorting
        int id;
        #! counts the object
        CountToken token = new CountToken();
    }

    constructor(int id = 0) {
        self.id = id;
    }
}

#! a value pushed to a list that cannot grow is released (qore#8468)
/** qore_list_private::push() and pushStrip() took the value from their holder before the storage of the list grew;
    when the growth failed with std::bad_alloc (debug builds: dbg_fail_allocation()), nobody owned the value, which
    was never released (valgrind: definitely lost).  The IR interpreter's list of the arguments of a \c throw
    statement is made with them, so an object thrown was not destroyed.  Other code that pushed a value that it had
    referenced to a list that could grow had the same order: auto_cast(), the arguments of call_function(), the
    concatenation of typed lists, the implicit argument of map, a list made of a single value and the call of a
    closure with one argument in native code.  An object whose construction failed for lack of memory, as when the
    arguments of its constructor could not be made, was not released either.

    Each test case makes every allocation of a list's or a string's storage of the operation fail in turn and checks
    that every object that the operation made is destroyed, whether the operation fails or not.

    The script runs only with <tt>--exec-mode=ast</tt> and <tt>--exec-mode=ir</tt>, as list-push-alloc-failure.qtest
    runs it: a failure that remains armed when the operation made fewer allocations is taken by the next allocation
    of the code of the test, which native code (the JIT and tiered modes) cannot fail with an exception for every
    operation, so that it ends the process (see the exception handling documentation)
*/
class ListPushAllocFailureTest inherits QUnit::Test {
    public {
        #! the most allocations that the sweep makes fail, one at a time: it ends at the first allocation that the
        #! operation does not make, which must come before it (the operations of the test make up to about 400)
        const Allocations = 2000;
    }

    constructor() : QUnit::Test("ListPushAllocFailure", "1.0", \ARGV) {
        # native code ends the process when the failure that the sweep leaves armed reaches it (see above)
        checkExecMode();
        addTestCase("the list of a throw cannot grow", \throwList());
        addTestCase("a list that a value is pushed to cannot grow", \pushList());
        addTestCase("auto_cast() of a list", \autoCastList());
        addTestCase("the arguments of call_function()", \callFunctionArgs());
        addTestCase("the concatenation of typed lists", \concatenateLists());
        addTestCase("the implicit argument of map", \mapImplicitArg());
        addTestCase("a list made of a single value", \listOfValue());
        addTestCase("a closure called with one argument", \closureOneArg());
        addTestCase("a stable sort", \sortStable());
        addTestCase("splice and extract", \spliceList());
        addTestCase("moves of entries that weak references designate", \weakEntryMoves());
        addTestCase("a hash map and select", \hashMapSelect());
        addTestCase("the operations succeed", \operationsSucceed());
        set_return_value(main());
    }

    #! throws three objects
    private static throwThree() {
        throw new Counted(), new Counted(), new Counted();
    }

    #! returns the objects given
    static list<auto> takeArgs() {
        return argv;
    }

    #! returns a list that holds a new object
    /** a list: its copy allocates the storage of a list, which dbg_fail_allocation() makes fail
    */
    static list<auto> holderOf(int id) {
        return (new Counted(id),);
    }

    #! throws an exception unless the script runs with --exec-mode=ast or --exec-mode=ir
    /** The interpreter applies each \c --exec-mode option in turn, so the last one is the mode; a compiled script
        and a script read from stdin have no interpreter options, and run as native code or in the default mode
    */
    private static checkExecMode() {
        *string mode;
        if (!TestInterpreter::running_compiled()) {
            list<string> opts = TestInterpreter::interpreter_options(get_script_path());
            for (int i = 0; i < opts.size(); ++i) {
                *string m = (opts[i] =~ x/^--exec-mode[=:](.+)$/)[0];
                if (m) {
                    mode = m;
                } else if (opts[i] == "--exec-mode" && i + 1 < opts.size()) {
                    mode = opts[++i];
                }
            }
        }
        if (mode && inlist(mode.lwr(), ("ast", "ir"))) {
            return;
        }
        string how;
        if (TestInterpreter::running_compiled()) {
            how = "a compiled executable";
        } else if (mode) {
            how = "--exec-mode=" + mode;
        } else {
            how = "the default execution mode";
        }
        throw "LIST-PUSH-ALLOC-FAILURE-ERROR", sprintf("the sweeps run with --exec-mode=ast or --exec-mode=ir only "
            "(see list-push-alloc-failure.qtest), not in %s", how);
    }

    #! makes the given allocation of a list's or a string's storage that follows fail
    private static arm(int n) {
        # debug-builtin-guard: sweep(), the only caller, skips without library debugging (HAVE_LIBRARY_DEBUGGING)
        call_function("dbg_fail_allocation", n);
    }

    #! disarms the failure
    /** A call of its own: in the IR execution mode, a failure of an operation of a function fails the call of the
        function, and the allocation of the arguments of the call below is the one that fails when the operation made
        fewer allocations than the one armed
    */
    private static disarm() {
        # debug-builtin-guard: sweep(), the only caller, skips without library debugging (HAVE_LIBRARY_DEBUGGING)
        call_function("dbg_fail_allocation", 0);
    }

    #! makes each allocation of the operation fail in turn and checks that the objects it made are destroyed
    private sweep(string label, code op) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("dbg_fail_allocation() is only in debug builds of the library");
        }
        # a warm-up run: the code paths of the operation make what they allocate once before the failures are armed
        op();
        int failures = 0;
        # set when the operation succeeds with every allocation that it makes armed in turn
        bool completed;
        for (int n = 1; n <= Allocations; ++n) {
            Counted::created = Counted::destroyed = 0;
            *string err;
            # set if the operation made fewer than n allocations: the failure then fires in the call that disarms it
            bool done;
            try {
                # the failure is disarmed whatever happens; it is armed last, so that it counts only the allocations
                # of the operation
                on_exit ListPushAllocFailureTest::disarm();
                ListPushAllocFailureTest::arm(n);
                try {
                    op();
                } catch (hash<ExceptionInfo> ex) {
                    err = ex.err;
                }
            } catch (hash<ExceptionInfo> ex) {
                assertEq("MEMORY-ALLOCATION-ERROR", ex.err, sprintf("%s: allocation %d: the failure fires after the "
                    "operation", label, n));
                assertNothing(err, sprintf("%s: allocation %d: the operation succeeds", label, n));
                done = True;
            }
            if (err) {
                ++failures;
                # an exception that is not an allocation failure fails the test
                assertEq("MEMORY-ALLOCATION-ERROR", err, sprintf("%s: allocation %d", label, n));
            }
            assertEq(Counted::created, Counted::destroyed, sprintf("%s: allocation %d: %d object(s) made, %s "
                "error; every object made is destroyed", label, n, Counted::created, err ?? "no"));
            if (done) {
                completed = True;
                break;
            }
        }
        ListPushAllocFailureTest::disarm();
        assertGt(0, failures, label + ": an allocation of the operation fails");
        assertTrue(completed, sprintf("%s: the sweep reaches the end of the operation within %d allocations", label,
            Allocations));
    }

    throwList() {
        sweep("throw", sub () {
            try {
                ListPushAllocFailureTest::throwThree();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err.typeCode() != NT_OBJECT) {
                    rethrow;
                }
            }
        });
    }

    pushList() {
        sweep("push", sub () {
            list<object<Counted>> l();
            Counted c();
            push l, c;
            push l, new Counted();
        });
    }

    autoCastList() {
        sweep("auto_cast()", sub () {
            list<auto> l = (new Counted(), new Counted(), (new Counted(),));
            auto v = auto_cast(l);
        });
    }

    callFunctionArgs() {
        sweep("call_function()", sub () {
            list<auto> l = call_function(\ListPushAllocFailureTest::takeArgs(), new Counted(), new Counted());
        });
    }

    concatenateLists() {
        sweep("+ of typed lists", sub () {
            list<object<Counted>> l1 = (new Counted(), new Counted());
            list<object<Counted>> l2 = (new Counted(),);
            list<object<Counted>> l3 = l1 + l2;
            list<object<Counted>> l4 = l3 + new Counted();
            list<object<Counted>> l5 = new Counted() + l3;
        });
    }

    mapImplicitArg() {
        sweep("map", sub () {
            list<object<Counted>> l = (new Counted(), new Counted());
            list<auto> l1 = map $1, l;
            list<auto> l2 = map ($1, $#), l;
        });
    }

    listOfValue() {
        sweep("list of a value", sub () {
            Counted c();
            list<object<Counted>> l1 = new list<object<Counted>>(new Counted());
        });
    }

    closureOneArg() {
        sweep("closure", sub () {
            code f = auto sub (auto v) { return v; };
            auto v = f(new Counted());
            Counted c();
            v = f(c);
        });
    }

    sortStable() {
        sweep("sort_stable()", sub () {
            # 40 entries: the halves of the merge sort grow past their first storage
            list<object<Counted>> l = map new Counted(40 - $1), xrange(40);
            list<auto> s = sort_stable(l, int sub (Counted a, Counted b) { return a.id <=> b.id; });
        });
    }

    spliceList() {
        sweep("splice", sub () {
            # more than 15 entries removed: the list of the removed entries grows past its first storage
            list<auto> l = map new Counted(), xrange(40);
            splice l, 2, 20;
            list<auto> e = extract l, 1, 17;
            # a replacement that makes the list longer
            splice l, 1, 1, map new Counted(), xrange(30);
            e = extract l, 0, 20, map new Counted(), xrange(25);
        });
    }

    weakEntryMoves() {
        sweep("weak entries", sub () {
            # a list or hash that a weak reference designates is copied when it is moved to a new list (qore#7342):
            # the copy can fail after the moves of the entries before it
            list<auto> l = map ListPushAllocFailureTest::holderOf($1), xrange(20);
            list<auto> w1 := l[3];
            list<auto> w2 := l[8];
            list<auto> e = extract l, 2, 10;
            list<auto> l2 = map ListPushAllocFailureTest::holderOf(20 - $1), xrange(20);
            list<auto> w3 := l2[4];
            list<auto> s = sort_stable(l2, int sub (list<auto> a, list<auto> b) { return a[0].id <=> b[0].id; });
        });
    }

    hashMapSelect() {
        sweep("hash map and select", sub () {
            list<object<Counted>> l = (new Counted(1), new Counted(2), new Counted(3));
            hash<auto> h = map {$1.id: $1}, l;
            list<auto> s = select l, $1.id > 1;
        });
    }

    operationsSucceed() {
        Counted::created = Counted::destroyed = 0;
        {
            list<object<Counted>> l1 = (new Counted(), new Counted());
            list<object<Counted>> l2 = l1 + (new Counted(),);
            assertEq(3, l2.size());
            assertEq("list<object<Counted>>", l2.fullType());
            list<auto> l3 = call_function(\ListPushAllocFailureTest::takeArgs(), l1[0], l1[1]);
            assertEq(2, l3.size());
            assertEq(l1[0], l3[0]);
            list<auto> l4 = map $1, l1;
            assertEq(l1, l4);
            list<auto> l5 = auto_cast((l1[0], l1[1]));
            assertEq(2, l5.size());
            list<auto> s = sort_stable((new Counted(2), new Counted(1)), int sub (Counted a, Counted b) {
                return a.id <=> b.id; });
            assertEq((1, 2), map $1.id, s);
            list<auto> sl = (1, 2, 3, 4, 5);
            list<auto> e = extract sl, 1, 2, (7, 8, 9);
            assertEq((2, 3), e);
            assertEq((1, 7, 8, 9, 4, 5), sl);
            # a list that a weak reference designates is moved as a copy (qore#7342): the original, which nothing
            # else holds, is released, and the weak reference with it
            list<auto> wl = ((1,), (2,), (3,));
            list<auto> w := wl[1];
            list<auto> we = extract wl, 1, 1;
            assertEq(((2,),), we);
            assertEq(((1,), (3,)), wl);
            assertEq((), w);
            list<auto> ws = sort_stable(((3,), (1,), (2,)), int sub (list<auto> a, list<auto> b) {
                return a[0] <=> b[0];
            });
            assertEq(((1,), (2,), (3,)), ws);
            # a single replacement value that a weak reference designates is stored (as a copy of its own)
            hash<auto> rh = {"a": 1};
            hash<auto> wrh := rh;
            list<auto!> rl = (1, 2, 3);
            list<auto> re = extract rl, 1, 1, rh;
            assertEq((2,), re);
            assertEq((1, {"a": 1}, 3), rl);
            try {
                ListPushAllocFailureTest::throwThree();
            } catch (hash<ExceptionInfo> ex) {
                assertEq("Counted", ex.err.className());
                assertEq("Counted", ex.desc.className());
                assertEq("Counted", ex.arg.className());
            }
        }
        assertEq(Counted::created, Counted::destroyed, "every object is destroyed");
        assertEq(8, Counted::created, "the objects made");
    }
}
