# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Regression test for qore#6843: no public method changes a shared REST or AsyncAPI schema for a tenant
/** A tenant (a sandboxed Program) calls every public method of every object of a shared Swagger, OpenAPI 3 and
    AsyncAPI schema, including the methods that they inherit, with arguments of the types that they accept; a snapshot
    of the schema's objects (identities only, without the caches that it builds from itself) is unchanged after each
    call.

    SharedSchemaSweep.q checks these calls; its output must be the one in SharedSchemaSweep.expected in every execution
    mode, and in programs compiled with qcc -O0 and -O3.
*/
class SharedSchemaSweepTestBase inherits QUnit::Test {
    private {
        string qore_bin = TestInterpreter::qore_interpreter();
        string fixture = get_script_dir() + "/SharedSchemaSweep.q";
        string expected = ReadOnlyFile::readTextFile(get_script_dir() + "/SharedSchemaSweep.expected");
    }

    constructor(int part) : QUnit::Test("shared schema sweep", "1.0", \ARGV) {
        foreach string mode in (ExecModeHarness::ExecModes) {
            # Each mode runs the whole sweep. Keep the two native builds in their own file.
            int mode_part = (mode == "ast" || mode == "ir") ? 1 : 2;
            if (part != mode_part) {
                continue;
            }
            string execution_mode = mode;
            addTestCase("execution mode " + mode, sub () {
                # the checks run in child Programs and in the library modules, whose code (the catalog worker that
                # builds the lazy values) chooses its own execution, so the native compilation is not checked
                assertEq(expected, ExecModeHarness::run(command(execution_mode), ExecModeHarness::NativeCheck::None));
            });
        }
        # no IR tier case: the library modules' own code (the catalog worker) is compiled to native code there too
        if (part == 3) {
            addTestCase("qcc -O0", sub () { checkQcc(0); });
            addTestCase("qcc -O3", sub () { checkQcc(3); });
        }

        set_return_value(main());
    }

    private string command(string mode) {
        return sprintf("%s --enable-debug --exec-mode=%s %s", shellQuote(qore_bin), mode, shellQuote(fixture));
    }

    #! compiles the fixture with qcc and compares the output of the program
    private checkQcc(int opt) {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string dir = make_tmp_dir();
        on_exit remove_tree(dir);
        string program = dir + "/shared-schema-sweep";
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
