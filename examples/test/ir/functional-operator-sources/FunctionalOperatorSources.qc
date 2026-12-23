# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The test class of FunctionalOperatorSources-<n>.qtest: each test runs one part of the types, so that it takes a short
# time

#! qore#9859: a functional operator gives the same with every source, whatever the declared type of the source tells
/** The declared type of a source tells only in part what it holds: a value of an optional type can be absent, and an
    object of a type that is no iterator class can be an iterator.  A map took every source of a type that is no list
    and no iterator class for one value: its body ran once with no value for a source without a value (map f($1), x
    called f()), and with the iterator itself for an iterator held as an object, a *ListIterator or an object of a base
    class.

    The test makes a script with a function for each declared type and each form of map, select, foldl and foldr, which
    it calls with every kind of value: no value, single values, lists, iterators, and an object that is no iterator.
    Each call prints the result and the calls that the operator made; a value that the type does not take gives the same
    error in every mode.  The output must be that of the AST interpreter in every execution mode and as AOT executables.
*/
public class FunctionalOperatorSourcesTest inherits QUnit::Test {
    public {
        #! the declared types of the sources, by part; the kinds tell which forms can be parsed with the type
        const Types = {
            1: {
                "int": "number",
                "*int": "number",
                "float": "number",
                "*float": "number",
                "string": "other",
                "*string": "other",
                "*bool": "other",
            },
            2: {
                "*date": "other",
                "*binary": "other",
                "hash<auto>": "hash",
                "*hash<auto>": "hash",
                "*hash<string, int>": "hash",
                "*hash<HD>": "hash",
            },
            3: {
                "object": "object",
                "*object": "object",
                "Base": "object",
                "*Base": "object",
                "It": "object",
                "*It": "object",
            },
            4: {
                "AbstractIterator": "object",
                "*AbstractIterator": "object",
                "*ListIterator": "object",
                "union<int, ListIterator>": "other",
                "auto": "any",
            },
            5: {
                "list<auto>": "any",
                "*list<auto>": "any",
                "list<int>": "number",
                "*list<int>": "number",
                "*list<float>": "number",
                "*list<string>": "other",
            },
            6: {
                "list<hash<auto>>": "hash",
                "*list<hash<auto>>": "hash",
                "*list<hash<HD>>": "hash",
                "*list<object>": "object",
                "softlist<int>": "number",
                "*softlist<string>": "other",
            },
        };

        #! the forms for all types; x is the source
        const Forms = {
            "map": "show(map $1, x)",
            "map call": "show(map f($1), x)",
            "map constant": "show(map 5, x)",
            "map index": "show(map $#, x)",
            "map statement": "map f($1), x; show(NOTHING)",
            "map in a condition": "show((map f($1), x) ? \"true\" : \"false\")",
            "map with a try statement": "try { show(map f($1), x); } catch (hash<ExceptionInfo> ex) { show(ex.err); }",
            "map that throws": "try { show(map t($1), x); } catch (hash<ExceptionInfo> ex) { show(ex.err); }",
            "map in a closure": "code c = auto sub () { return map f($1), x; }; show(c())",
            "map of map": "show(map f($1), (map $1, x))",
            "map of select": "show(map f($1), (select x, True))",
            "map select": "show(map f($1), x, True)",
            "map select condition": "show(map 1, x, f($1) > 0)",
            "map select nothing": "show(map f($1), x, False)",
            "map select statement": "map f($1), x, True; show(NOTHING)",
            "select": "show(select x, f($1) > 0)",
            "select nothing": "show(select x, f($1) < 0)",
            "select of map": "show(select (map f($1), x), $1 > 0)",
            "hash map": "show(map {\"k\" + $#: f($1)}, x)",
            "hash map select": "show(map {\"k\" + $#: f($1)}, x, True)",
            "foldl": "show(foldl f($1) + f($2), x)",
            "foldr": "show(foldr f($1) + f($2), x)",
            "foldl of map": "show(foldl $1 + $2, (map f($1), x))",
            "foldr of map": "show(foldr $1 + $2, (map f($1), x))",
            "foldl of select": "show(foldl f($1) + f($2), (select x, True))",
            "foreach of map": "foreach auto i in (map f($1), x) { show(i); }",
        };

        #! the forms that have instructions of their own for numbers
        const NumberForms = {
            "scale": "show(map $1 * 3, x)",
            "offset": "show(map 2 + $1, x)",
            "square": "show(map $1 * $1, x)",
            "scale float": "show(map $1 * 1.5, x)",
            "positive": "show(select x, $1 > 0)",
            "not zero": "show(select x, $1 != 0)",
            "sum": "show(foldl $1 + $2, x)",
            "sum from the right": "show(foldr $1 + $2, x)",
            "product": "show(foldl $1 * $2, x)",
            "sum of scale": "show(foldl $1 + $2, (map $1 * 3, x))",
            "product of scale": "show(foldl $1 * $2, (map $1 * 3, x))",
            "sum of square": "show(foldl $1 + $2, (map $1 * $1, x))",
            "scale of positive": "show(map $1 * 3, (select x, $1 > 0))",
            "maximum": "show(foldl $1 > $2 ? $1 : $2, x)",
        };

        #! the forms that have instructions of their own for hashes
        const HashForms = {
            "key": "show(map $1.a, x)",
            "key scale": "show(map $1.a * 2, x)",
            "positive key": "show(select x, $1.a > 1)",
            "two keys": "show(map {$1.b: $1.a}, x)",
        };

        #! the forms for objects
        const ObjectForms = {
            "member": "show(map $1.n, x)",
            "method": "show(map $1.typeCode(), x)",
        };

        #! the forms for lists: an element of a list as the source
        const ElementForms = {
            "element": "show(map f($1), x[0])",
            "absent element": "show(map f($1), x[9])",
        };

        #! the values that every function is called with, as code, as an iterator can be used once
        const Values = {
            "nothing": "NOTHING",
            "int": "4",
            "zero": "0",
            "float": "2.5",
            "string": "\"s\"",
            "bool": "True",
            "date": "2026-01-02",
            "binary": "<0102>",
            "hash": "{\"a\": 3, \"b\": \"x\"}",
            "int hash": "{\"a\": 3}",
            "hashdecl": "<HD>{\"a\": 2, \"b\": \"y\"}",
            "empty list": "()",
            "int list": "(1, 0, 3)",
            "float list": "(1.5, -2.0)",
            "string list": "(\"p\", \"q\")",
            "hash list": "({\"a\": 1, \"b\": \"p\"}, {\"a\": 2, \"b\": \"q\"})",
            "hashdecl list": "(<HD>{\"a\": 1, \"b\": \"p\"}, <HD>{\"a\": 2, \"b\": \"q\"})",
            "object list": "(new Base(), new It())",
            "object": "new Base()",
            "iterator": "new It()",
            "empty iterator": "new It(0)",
            "list iterator": "new ListIterator((1, 2))",
        };

        #! the first lines of the script
        const Head = "%modern
%disable-all-warnings
class Base { public { int n = 7; } }
class It inherits Base, AbstractIterator {
    private { int i = 0; int m; }
    constructor(int m = 3) { self.m = m; }
    bool next() { if (i == m) { i = 0; return False; } ++i; return True; }
    bool valid() { return i > 0; }
    auto getValue() { return i; }
}
hashdecl HD { int a; string b; }
string calls = \"\";
# the calls that the operator made
int sub f(auto v) { calls += sprintf(\" f(%s)\", desc(v)); return 5; }
auto sub t(auto v) { f(v); throw \"T\"; }
string sub desc(auto v) {
    switch (v.typeCode()) {
        case NT_OBJECT: return v.className();
        case NT_LIST: return \"[\" + (foldl $1 + \", \" + $2, (map desc($1), v)) + \"]\";
        default: return sprintf(\"%y\", v);
    }
}
sub show(auto v) { printf(\" %s\", desc(v)); }
";

        #! the end of the script: calls every function with every value
        const Tail = "
sub main() {
    # the second round runs what the first one compiled
    for (int round = 0; round < 2; ++round) {
        foreach hash<auto> i in (Functions.pairIterator()) {
            foreach hash<auto> v in (Values.pairIterator()) {
                calls = \"\";
                try {
                    auto value = v.value();
                    printf(\"%s, %s:\", i.key, v.key);
                    i.value(value);
                } catch (hash<ExceptionInfo> ex) {
                    printf(\" %s\", ex.err);
                }
                printf(\"%s\\n\", calls);
            }
        }
    }
}
main();
";

        #! the environment of a run with the default thresholds: only the compilation trace, which run_command() takes
        const DefaultEnv = "QORE_JIT_TIMING=1";

        #! lines of the output that do not depend on the AST interpreter being right
        const FixedLines = {
            1: (
                "*int: map call, nothing: null",
                "*int: map call, int: 5 f(4)",
                "*string: map statement, nothing: null",
                "int: map call, int: 5 f(4)",
                "*bool: map statement, nothing: null",
            ),
            2: (
                "*hash<auto>: map constant, nothing: null",
                "*date: map call, nothing: null",
            ),
            3: (
                "object: map, iterator: [1, 2, 3]",
                "*object: map call, list iterator: [5, 5] f(1) f(2)",
                "*object: map call, nothing: null",
                "Base: map, iterator: [1, 2, 3]",
                "Base: map call, object: 5 f(Base)",
            ),
            4: (
                "*ListIterator: map, list iterator: [1, 2]",
                "auto: map, iterator: [1, 2, 3]",
            ),
            5: (
                "*list<int>: scale, nothing: null",
                "*list<int>: scale, int list: [3, 0, 9]",
                "*list<int>: absent element, int list: null",
            ),
            6: (
                "*list<hash<auto>>: key, hash list: [1, 2]",
            ),
        };
    }

    private {
        #! the part of the types
        int test_part;
        string qore_bin;
        string env;
        TmpDir dir("functional-operator-sources-");
        string script;
        #! the output of the AST interpreter
        string expected;
    }

    constructor(int n_part) : QUnit::Test("sources of functional operators, part " + n_part, "1.0", \ARGV) {
        test_part = n_part;
        qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);
        script = dir.path + "/functional-operator-sources.q";
        File f();
        f.open2(script, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(makeScript(test_part));
        f.close();
        expected = run("ast", DefaultEnv);

        addTestCase("the AST interpreter", \astTest());
        # every execution mode with the default thresholds
        foreach string mode in (("ir", "jit", "tiered")) {
            addTestCase(mode, \modeTest(), mode);
        }
        addTestCase("synchronous JIT compilation", \jitTest());
        addTestCase("AOT executables", \aotTest());
        set_return_value(main());
    }

    #! returns the script for the types of a part
    static string makeScript(int test_part) {
        string rv = Head;
        string table = "";
        foreach hash<auto> type in (Types{test_part}.pairIterator()) {
            hash<string, string> forms = Forms;
            if (type.value == "number" || type.value == "any") {
                forms += NumberForms;
            }
            if (type.value == "hash" || type.value == "any") {
                forms += HashForms;
            }
            if (type.value == "object" || type.value == "any") {
                forms += ObjectForms;
            }
            if (type.key =~ /list</) {
                forms += ElementForms;
            }
            foreach hash<auto> form in (forms.pairIterator()) {
                string name = sprintf("t%d_%d", $#, table.size());
                rv += sprintf("sub %s(%s x) { %s; }\n", name, type.key, form.value);
                table += sprintf("    \"%s: %s\": \\%s(),\n", type.key, form.key, name);
            }
        }
        rv += "const Functions = {\n" + table + "};\nconst Values = {\n";
        map rv += sprintf("    \"%s\": auto sub () { return %s; },\n", $1.key, $1.value), Values.pairIterator();
        return rv + "};\n" + Tail;
    }

    #! the output that the other cases compare with has the results that the operators must give
    astTest() {
        list<string> lines = expected.split("\n");
        assertGt(500, lines.size(), "the script ran");
        foreach string line in (FixedLines{test_part}) {
            assertTrue(inlist(line, lines), line);
        }
    }

    modeTest(string mode) {
        compare(run(mode, DefaultEnv), mode);
    }

    #! the functions run as native code from their first call
    jitTest() {
        compare(ExecModeHarness::run(command("jit")), "jit (synchronous)");
    }

    #! the executables of qcc
    aotTest() {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        foreach int opt in (0, 3) {
            string exe = sprintf("%s/functional-operator-sources-O%d", dir.path, opt);
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s -O%d -o %s %s", env,
                qcc_bin, opt, exe, script));
            assertTrue(is_file(exe), sprintf("qcc -O%d compiles the script: %s", opt, r.out));
            compare(ExecModeHarness::run_command(sprintf("%s %s", env, exe), NOTHING, DefaultEnv).out,
                sprintf("qcc -O%d", opt));
        }
    }

    private string command(string mode) {
        return sprintf("%s %s --exec-mode=%s %s", env, qore_bin, mode, script);
    }

    private string run(string mode, string run_env) {
        return ExecModeHarness::run_command(command(mode), NOTHING, run_env).out;
    }

    #! compares an output with that of the AST interpreter, and shows only the lines that differ
    private compare(string out, string label) {
        list<string> exp = expected.split("\n");
        list<string> act = out.split("\n");
        list<string> diffs = ();
        for (int i = 0; i < max(exp.size(), act.size()) && diffs.size() < 20; ++i) {
            if (exp[i] !== act[i]) {
                diffs += sprintf("%d: expected %y, got %y", i + 1, exp[i], act[i]);
            }
        }
        assertEq((), diffs, label);
    }
}
