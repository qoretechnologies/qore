# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

%requires FsUtil
%requires ../../../TestInterpreter.qm
%requires ../../../ExecModeHarness.qm

#! The cases of the DataBreakpointMembers-<n>.qtest tests: each runs one part of them, so that each takes a short
#! time, and together they run every case (see addPartCase())
#! The data breakpoints of the members of objects, of closure-bound variables, of writers that cannot be stopped, and
#! the size limit of watched values, in every execution mode and in AOT-compiled code (qore#5565)
/** DataBreakpointMembers.q debugs its own Program: it watches a member of an object through a global variable and
    through \c self, a closure-bound variable, a global variable and a member that another Program, which is not
    debugged, writes, also in a thread of its own, a member at the end of a path through three objects, a global
    variable that another debugged Program writes, with and without data breakpoints of its own, a disabled data
    breakpoint of a member whose object is deleted, two data breakpoints of a closure-bound variable, the members that
    code whose parse options restrict a functional domain and the code of a tenant whose sandbox trusts it with
    uncontrolled APIs can watch, the member of an object whose class has a functional domain that the parse options of
    its Program restrict (the error names only that domain), values with more elements than allowed, and a global
    variable that the bodies of loops write; it prints what the debugger saw, which is
    the output of the AST interpreter in every execution mode.
*/
class DataBreakpointMembersBase inherits QUnit::Test {
    public {
        #! the end of the name of each case
        const ModeCase = ": members, closures, foreign writers and limits";

        #! the output of DataBreakpointMembers.q
        const Expected = "member of an object:\n"
            "  stop gc \"x\": 0 -> 1 in main\n"
            "  stop gc \"x\": 1 -> 5 in main\n"
            "  stop gc \"x\": 5 -> 6 in other\n"
            "object deleted:\n"
            "  ended gc \"x\" (object) last 6\n"
            "self.x:\n"
            "  stop self \"x\": 0 -> 3 in main\n"
            "self deleted:\n"
            "  ended self \"x\" (object) last 3\n"
            "closure-bound variable:\n"
            "  stop cv -: 0 -> 1 in main\n"
            "  stop cv -: 1 -> 10 in main\n"
            "closure after its frame:\n"
            "  stop cv -: 10 -> 11 in main\n"
            "closure ended:\n"
            "  ended cv - (closure) last 11\n"
            "another program:\n"
            "  foreign gi -: 0 -> 7 foreign by main in main\n"
            "  foreign gc \"x\": 0 -> 8 foreign by main in main\n"
            "a thread of another program:\n"
            "  foreign gi -: 7 -> 9 foreign by other in main\n"
            "a debugged thread in another program:\n"
            "  foreign gi -: 9 -> 10 foreign by other in other\n"
            "path through objects:\n"
            "  stop gt \"outer\".\"inner\".\"y\": 0 -> 4 in main\n"
            "check: member 4\n"
            "a thread of a debugged program without data breakpoints:\n"
            "  foreign gi -: 10 -> 11 foreign by other\n"
            "data breakpoints of two programs:\n"
            "  foreign gi -: 11 -> 12 foreign by main in main [other program]\n"
            "  foreign gi -: 12 -> 13 foreign by main in main\n"
            "  stop gi -: 11 -> 12 in main\n"
            "  stop gi -: 12 -> 13 in main [other program]\n"
            "a program that watches only a local variable:\n"
            "  foreign gi -: 13 -> 21 foreign by main in main [other program]\n"
            "  foreign go \"x\": 0 -> 31 foreign by main in main [other program]\n"
            "  foreign go \"t\": 1 -> null foreign by main in main [other program]\n"
            "the destructor of the replaced value:\n"
            "  stop gbox \"a\": {<Dtor object>: {}} -> 1 in main (destructor statements run: 0)\n"
            "disabled data breakpoint of a deleted object:\n"
            "  ended c \"x\" (object) last 0\n"
            "two data breakpoints of a closure-bound variable:\n"
            "  stop cv2 -: 0 -> 1 in main\n"
            "  stop cv2 -: 0 -> 1 in main\n"
            "both ended:\n"
            "  ended cv2 - (closure) last 1\n"
            "  ended cv2 - (closure) last 1\n"
            "restricted, public member: member 1\n"
            "restricted, private member: member 2\n"
            "sandboxed, private member: REFLECTION-ACCESS-ERROR\n"
            "private member: member 2\n"
            "private member of this program: member\n"
            "trusted tenant, private member of its object: member 3\n"
            "trusted tenant, private member of an object of another program: REFLECTION-ACCESS-ERROR\n"
            "trusted tenant, private member of an object that its sandbox does not own: SANDBOX-OBJECT-ACCESS-ERROR\n"
            "class of a restricted domain: REFLECTION-ACCESS-ERROR: the class's Program's sandboxing restrictions do "
                "not allow access to the members of the 'FileSocket' class; functional domain: NETWORK (restricted by "
                "PO_NO_NETWORK)\n"
            "100001 elements: DATA-BREAKPOINT-ERROR\n"
            "max_elements 0: DATA-BREAKPOINT-ERROR\n"
            "max_elements 100001: DATA-BREAKPOINT-ERROR\n"
            "max_elements 2: DATA-BREAKPOINT-ERROR\n"
            "check: global 3 not added\n"
            "max_elements 3:\n"
            "  stop gsmall -: {a: 1, b: 2, c: 3} -> {a: 1, b: 2, c: 4} in main\n"
            "  stop gsmall -: {a: 1, b: 2, c: 4} -> {a: 1, b: 2, c: 4, d: 5} in main\n"
            "  ended gsmall - (size) last {a: 1, b: 2, c: 4}\n"
            "active: False\n"
            "list index of an object: DATA-BREAKPOINT-ERROR\n"
            "member: added\n"
            "member that is not declared: added\n"
            "key of a member: added\n"
            "key of a member:\n"
            "  stop gc \"h\".\"k\": null -> 1 in main\n"
            "global variable in a loop:\n"
            "  stop gloop -: null -> 1 in main\n"
            "  stop gloop -: 1 -> 2 in main\n"
            "  stop gloop -: 2 -> 3 in main\n"
            "  stop gloop -: 3 -> 4 in main\n"
            "  stop gloop -: 4 -> 5 in main\n";
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        #! the arguments of the cases of every part, by the name of the case (see addPartCase())
        hash<string, softlist<auto>> all_cases;
        string qore_bin;
        string fixture;
    }

    #! creates the test and runs its part of the cases
    /** @param name the name of the test
        @param part the part of the cases that it runs: each part takes a similar time under ThreadSanitizer, where
        the whole set took most of the time limit of a test (issue #9227)
    */
    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        fixture = get_script_dir() + "/DataBreakpointMembers.q";
        # the cases of the execution modes are added one by one, so that the part of each is seen in the source
        addPartCase(1, "ast" + ModeCase, \modeTest(), "ast");
        addPartCase(1, "ir" + ModeCase, \modeTest(), "ir");
        addPartCase(2, "jit" + ModeCase, \modeTest(), "jit");
        addPartCase(2, "tiered" + ModeCase, \modeTest(), "tiered");
        addPartCase(3, "AOT (qcc -g)" + ModeCase, \aotTest());
        # every part refuses to run if an execution mode has no case in any part that runs that mode
        *list<string> missing = select ExecModeHarness::ExecModes, all_cases{$1 + ModeCase} != ($1,);
        if (missing) {
            throw "TEST-ERROR", sprintf("the execution modes %y have no case that runs that mode: add one to a part",
                missing);
        }
        set_return_value(main());
    }

    #! adds a test case if it is in the part of the cases that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
        all_cases{name} = args ?? ();
    }

    modeTest(string mode) {
        assertEq(Expected, ExecModeHarness::run(sprintf("QORE_JIT_SYNC_COMPILE=1 QORE_IR_THRESHOLD=1 "
            "QORE_JIT_THRESHOLD=1 %s -b --exec-mode=%s %s", qore_bin, mode, fixture), NativeCheck::Jit), mode);
    }

    aotTest() {
        *string qcc = TestInterpreter::qcc_compiler();
        if (!qcc) {
            testSkip("qcc is not available");
        }
        string dir = make_tmp_dir();
        on_exit remove_tree(dir);
        foreach int opt in (0, 3) {
            string exe = dir + "/members-" + opt;
            string log = backquote(sprintf("%s -O%d -g -o %s %s 2>&1", qcc, opt, exe, fixture));
            assertTrue(is_file(exe), log);
            assertEq(Expected, ExecModeHarness::run_any(exe + " -b"), "qcc -O" + opt);
        }
    }
}
