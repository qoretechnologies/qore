# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the SharedSchemaTenantBuilds-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! Regression test for qore#6843: a tenant builds the types of shared REST schemas, which they cache for it
/** A tenant (a sandboxed Program) builds the types of shared Swagger, OpenAPI 3 and Stripe schemas, which the schemas
    cache in update scopes, and validates requests and responses with them, as trusted code does.

    SharedSchemaTenantBuilds.q checks these builds; its output must be the one in SharedSchemaTenantBuilds.expected in
    every execution mode, and in programs compiled with qcc -O0 and -O3.  Each case runs the fixture in a child process
    (in its execution mode, or compiled with qcc), which takes about a minute in a debug build: each part runs one
    case
*/
class SharedSchemaTenantBuildsBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin = TestInterpreter::qore_interpreter();
        string fixture = get_script_dir() + "/SharedSchemaTenantBuilds.q";
        string expected = ReadOnlyFile::readTextFile(get_script_dir() + "/SharedSchemaTenantBuilds.expected");
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        # the checks run in child Programs and in the library modules, whose code (the catalog worker that builds the
        # lazy values) chooses its own execution, so the native compilation is not checked
        addPartCase(1, "execution mode ast", \checkMode(), "ast");
        addPartCase(2, "execution mode ir", \checkMode(), "ir");
        addPartCase(3, "execution mode jit", \checkMode(), "jit");
        addPartCase(4, "execution mode tiered", \checkMode(), "tiered");
        # no IR tier case: the library modules' own code (the catalog worker) is compiled to native code there too
        addPartCase(5, "qcc -O0", \checkQcc(), 0);
        addPartCase(6, "qcc -O3", \checkQcc(), 3);

        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! runs the fixture in a child process in the given execution mode and compares its output
    private checkMode(string mode) {
        assertEq(expected, ExecModeHarness::run(command(mode), ExecModeHarness::NativeCheck::None));
    }

    private string command(string mode) {
        return sprintf("%s --enable-debug --exec-mode=%s %s", shellQuote(qore_bin), mode, shellQuote(fixture));
    }

    #! compiles the fixture with qcc and compares the output of the program
    private checkQcc(int opt) {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string dir = make_tmp_dir();
        on_exit remove_tree(dir);
        string program = dir + "/shared-schema-tenant-builds";
        string output = backquote(sprintf("%s -O%d -o %s %s 2>&1", shellQuote(qcc_bin), opt, shellQuote(program),
            shellQuote(fixture)));
        assertTrue(is_file(program), "the fixture compiled: " + output);
        # the output of the fixture only: a library module that the program loads from source because its binary
        # module was built for another Qore library warns on stderr
        assertEq(expected, backquote(shellQuote(program) + " 2>/dev/null"));
    }

    private static string shellQuote(string value) {
        return "'" + replace(value, "'", "'\\''") + "'";
    }
}
