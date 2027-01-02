# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the EnvReferenceClasses-<n>.qtest tests: each runs one part of them, one execution mode, as each child
# process loads the modules of all connection classes; together they run every case (see addPartCase()).

#! Clients that connections with references to environment variables make in all ways, also for code that is lent them
/** The result with a reference that the host permitted is the result with the path itself
*/
class EnvReferenceClassesBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(1, "ast: clients of all connection classes", \classTest(), ("ast",));
        addPartCase(2, "ir: clients of all connection classes", \classTest(), ("ir",));
        addPartCase(3, "jit: clients of all connection classes", \classTest(), ("jit",));
        addPartCase(4, "tiered: clients of all connection classes", \classTest(), ("tiered",));
        set_return_value(main());
    }

    #! Adds a test case if it belongs to the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    classTest(string mode) {
        if (*string reason = ServiceTlsPki::unavailable()) {
            testSkip(reason);
        }
        TmpDir tmp("env-reference-classes-");
        ServiceTlsPki pki(tmp.path);
        string script_dir = normalize_dir(get_script_dir());
        string child = script_dir + "/ambient-host/EnvReferenceClassesChild.q";
        string out = backquote(sprintf("cd '%s' && QORE_IR_THRESHOLD=1 QGOV_DIR='%s' QORE_MODULE_DIR='%s' '%s' "
            "--exec-mode=%s '%s' 2>'%s/err'", tmp.path, tmp.path,
            (normalize_dir(script_dir + "/../../../../qlib"), ENV.QORE_MODULE_DIR).join(PathSep),
            TestInterpreter::qore_interpreter(), mode, child, tmp.path));
        if (!out.val()) {
            throw "CHILD-ERROR", ReadOnlyFile::readTextFile(tmp.path + "/err");
        }
        list<auto> results = parse_json(out);
        assertGt(700, results.size(), "rows");
        # all rows that differ are given, as the first failed assertion ends the test case
        *hash<auto> differ = map {$1.name: sprintf("%y, not %y", $1.got, $1.want)}, results, $1.got != $1.want;
        assertEq({}, differ ?? {}, "rows that differ");
        foreach hash<auto> row in (results) {
            assertEq(row.want, row.got, row.name);
        }
    }
}
