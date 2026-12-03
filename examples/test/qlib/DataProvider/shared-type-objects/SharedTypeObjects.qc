# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Regression test for qore#6843: sandboxed code cannot change a data type, data field or REST schema that code no
#! sandbox governs created, which every Program of the process can share
/** A tenant (a sandboxed Program) is refused when it changes a type and a field created outside a sandbox and a
    request field and a type of a schema that a module builds on first use, also when the tenant used it first; it can
    change a type of its own, and code outside a sandbox can change any type.

    SharedTypeObjects.q checks these changes; its output must be the one in SharedTypeObjects.expected in every
    execution mode, and in programs compiled with qcc -O0 and -O3.
*/
class SharedTypeObjectsBase inherits QUnit::Test {
    private {
        int part;
        string qore_bin = TestInterpreter::qore_interpreter();
        string fixture = get_script_dir() + "/SharedTypeObjects.q";
        string expected = ReadOnlyFile::readTextFile(get_script_dir() + "/SharedTypeObjects.expected");
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        # JIT and tiered each compile the provider modules in the child. Give each its own runner budget.
        addPartCase(1, "execution mode ast", \checkMode(), "ast");
        addPartCase(1, "execution mode ir", \checkMode(), "ir");
        addPartCase(2, "execution mode jit", \checkMode(), "jit");
        addPartCase(3, "execution mode tiered", \checkMode(), "tiered");
        addPartCase(1, "qcc -O0", \checkQcc(), 0);
        addPartCase(1, "qcc -O3", \checkQcc(), 3);

        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private checkMode(string mode) {
        # The library's catalog worker chooses its own execution mode, so a native compilation count is not
        # evidence that the fixture itself was compiled.
        string command = sprintf("%s --enable-debug --exec-mode=%s %s", shellQuote(qore_bin), mode, shellQuote(fixture));
        assertEq(expected, ExecModeHarness::run_stdout(command, ExecModeHarness::NativeCheck::None));
    }

    #! compiles the fixture with qcc and compares the output of the program
    private checkQcc(int opt) {
        string qcc_bin = ENV.QCC_BIN ?? dirname(qore_bin) + "/qcc";
        if (!is_file(qcc_bin)) {
            qcc_bin = "qcc";
        }
        string dir = make_tmp_dir();
        on_exit remove_tree(dir);
        string program = dir + "/shared-type-objects";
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
