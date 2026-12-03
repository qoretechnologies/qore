# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the AOTMethodDispatchGuards-*.qtest tests: each runs one part of them, so that each takes a short time,
# and together they run every case (see addPartCase())
#
# The fixtures in aot-method-dispatch/ are the method dispatch tests of the performance branch (PR #5578, theme C),
# ported as guards for the AOT method dispatch of qore#5578 step 5a: method calls on exact classes, overrides,
# subclasses, deleted objects and objects being destroyed, member reads and updates, zero-argument getters, calls of
# methods whose results are boxed or name-dispatched, debuggers attached before and during the calls (in qcc -g code),
# and threads reading the call stacks of the threads that make the calls (dbg_read_stacks_at_frame(), DEBUG builds).
# Some were adapted to develop, each as its header says: develop refuses a wider return type in an override, a
# reachable end of a block without a return, and a deleted object for an object<X> parameter, and its AOT code keeps
# parameters and scalar locals in native code, so set_local_var_value() cannot replace them (see "Local Variables of
# AOT-Compiled Code" in the execution modes documentation); AOTReflectiveLoopReload, which only replaces such locals,
# and AOTResolvedMethodEntry, which qore#8272 refuses, are not ported.
# Each fixture prints its results and an "ok" line; it gives the same output in every execution mode and as a qcc
# executable at -O0 and -O3.

class AOTMethodDispatchGuardsBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin;
        string libqore_dir;
        string qcc_bin;
        string fixture_dir;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        qcc_bin = ENV.QCC ?? ENV.QORE_QCC ?? ENV.QORE_QCC_EXECUTABLE
            ?? (is_file(libqore_dir + "/qcc") ? libqore_dir + "/qcc" : dirname(qore_bin) + "/qcc");
        fixture_dir = get_script_dir() + "/aot-method-dispatch";

        # receivers of the exact class, overrides and subclasses; deleted objects and objects being destroyed
        addPartCase(1, "exact receiver identity", \checkFixture(), ("AOTExactReceiverIdentity",
            "110:1001:101:101:24:110\n110\nexact-receiver-identity: ok\n"));
        addPartCase(1, "class-typed parameters", \checkFixture(), ("AOTClassParamCache",
            "6:1022:1:RUNTIME-TYPE-ERROR:1:101:110:15\n10:10:1:10\n60\n51\n1\n110:102:110\n1:OBJECT-ALREADY-DELETED\n"
            "class-param-cache: ok\n"));
        addPartCase(1, "a pinned base-class receiver stays valid", \checkFixture(), ("AOTPinnedBaseValidity",
            "pinned-base-validity: ok\n"));
        addPartCase(1, "class-typed locals and loops over receivers", \checkFixture(), ("AOTPinnedClassLocal",
            "12:7\n903:941:300:657\n40:40\n32,31,30\n32,31,30\n72:50:1\npinned-class-local: ok\n"));
        addPartCase(1, "polymorphic scalar calls", \checkFixture(), ("AOTPolymorphicScalar",
            "polymorphic-scalar: ok\n"));
        addPartCase(1, "receivers forwarded to int methods", \checkFixture(), ("AOTReceiverEntry",
            "receiver-entry: ok\n"));
        addPartCase(1, "receivers forwarded to float methods", \checkFixture(), ("AOTFloatReceiverEntry",
            "float-receiver-entry: ok\n"));
        # results that are boxed or name-dispatched
        addPartCase(2, "boxed results of name-dispatched methods", \checkFixture(), ("AOTNameMethodBoxedResult",
            "name-method-boxed-result: ok\n"));
        addPartCase(2, "name-dispatched calls with int and other results", \checkFixture(),
            ("AOTNameMethodContinuation", "name-method-continuation: ok\n"));
        addPartCase(2, "results of methods assigned to typed locals", \checkFixture(), ("AOTAssignedMethodFastEntry",
            "0:7:381:381:3033:PSEUDO-METHOD-DOES-NOT-EXIST:PSEUDO-METHOD-DOES-NOT-EXIST:REJECTED-ARGUMENT\n"
            "assigned-return-contracts: ok\n"));
        addPartCase(2, "the return type check of scalar methods", \checkFixture(), ("MethodScalarReturnGuard",
            "method-scalar-return: ok\n"));
        # member reads, updates and getters, also from many threads
        addPartCase(2, "scalar member reads", \checkFixture(), ("AOTScalarMemberEntry", "scalar-member-entry: ok\n"));
        addPartCase(2, "scalar member reads in threads", \checkFixture(), ("AOTScalarMemberThreads",
            "scalar-member-threads: ok\n"));
        addPartCase(2, "member updates in threads", \checkFixture(), ("AOTEffectMemberThreads",
            "effect-member-threads: ok\n"));
        addPartCase(2, "member updates", \checkFixture(), ("AOTEffectMemberEntry", "effect-member-entry: ok\n"));
        addPartCase(2, "zero-argument scalar getters", \checkFixture(), ("AOTZeroArgScalarGetter",
            "zero-arg-getter: ok\n"));
        # threads reading the call stacks of the calling threads
        addPartCase(3, "call stack readers of int method calls", \checkFixture(), ("AOTNativeMethodFrameReaders",
            "native-method-frame-readers: ok\n"));
        addPartCase(3, "call stack readers of float method calls", \checkFixture(),
            ("AOTNativeFloatMethodFrameReaders", "native-float-method-frame-readers: ok\n"));
        addPartCase(3, "call stack readers of forwarded float calls", \checkFixture(),
            ("AOTFloatReceiverFrameReaders", "float-forward-frame-readers: ok\n"));
        # debuggers attached before and during the calls; qcc code without -g gives no function events
        addPartCase(4, "debugger and int method calls", \checkFixture(), ("AOTNativeMethodDebugger",
            "native-method-debugger: ok\n", True));
        addPartCase(4, "debugger and float method calls", \checkFixture(), ("AOTNativeFloatMethodDebugger",
            "native-float-method-debugger: ok\n", True));
        addPartCase(4, "debugger and forwarded float calls", \checkFixture(), ("AOTFloatReceiverDebugger",
            "float-forward-debugger: ok\n", True));
        addPartCase(4, "debugger and inlined overrides", \checkFixture(), ("AOTOverrideDebugger",
            "override-debugger: ok\n", True));

        # int and float methods of exact classes, overrides and subclasses, resolved and parameter-typed receivers
        addPartCase(5, "int method calls", \checkFixture(), ("AOTNativeMethodEntry",
            "165672\nnative-method-entry: ok\n"));
        addPartCase(5, "float method calls", \checkFixture(), ("AOTNativeFloatMethodEntry",
            "native-float-method-entry: ok\n"));
        addPartCase(5, "methods resolved at parse time", \checkFixture(), ("AOTResolvedNativeMethod",
            "resolved-native-method: ok\n"));
        addPartCase(5, "object-typed parameters", \checkFixture(), ("AOTObjectParamCache",
            "6:101\n10:10:1:10\n60\n1\n1:OBJECT-ALREADY-DELETED\nobject-param-cache: ok\nobject-param-extra: ok\n"));

        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private static string quote(string value) {
        return "'" + replace(value, "'", "'\"'\"'") + "'";
    }

    #! runs a fixture in every execution mode and as a qcc executable, and checks its output
    /** @param name the name of the fixture in aot-method-dispatch/, without its extension
        @param expected the output of the fixture
        @param debug the fixture attaches a debugger: its executables are compiled with qcc -g, as code compiled
        without it gives the debugger no function events
    */
    private checkFixture(string name, string expected, *bool debug) {
        string source = fixture_dir + "/" + name + ".qr";
        foreach string mode in (ExecModeHarness::ExecModes) {
            string cmd = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s %s -b --exec-mode=%s %s",
                quote(libqore_dir), quote(libqore_dir), quote(qore_bin), mode, quote(source));
            assertEq(expected, ExecModeHarness::run(cmd), name + " " + mode);
        }
        TmpDir dir("qore-aot-method-dispatch-");
        foreach string level in (("-O0", "-O3")) {
            string exe = dir.path + "/" + name + level;
            int rc;
            string compile = backquote(sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s %s %s%s --strip-source "
                "-o %s %s 2>&1", quote(libqore_dir), quote(libqore_dir), quote(qcc_bin), debug ? "-g " : "", level,
                quote(exe), quote(source)), \rc);
            assertEq(0, rc, name + " qcc " + level + ": " + compile);
            if (rc) {
                continue;
            }
            hash<ModeRunResult> r = ExecModeHarness::run_command(sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s "
                "%s", quote(libqore_dir), quote(libqore_dir), quote(exe)), NOTHING, "QORE_JIT_TIMING=1");
            assertEq(expected, r.out, name + " aot " + level);
            assertEq(0, r.rc, name + " aot " + level + " exit status");
        }
    }
}
