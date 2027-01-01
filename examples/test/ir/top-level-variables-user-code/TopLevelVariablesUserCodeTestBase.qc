# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! User code that an operation runs without a call changes local variables of the top-level code
/** A destructor that a store or the end of a temporary runs, a member gate, an iterator and an initializer can change
    them.  The IR interpreter and native code keep copies of the values of such variables, which must not be used
    after the operation: in the code that follows, in the condition of a loop, and in a catch block.

    Every operation of the cases changes the variables exactly once, so each of them must give the same results; there
    is no call between the reads and the operation, as code reads the variables again after a call.
*/
class TopLevelVariablesUserCodeTestBase inherits QUnit::Test {
    public {
        #! the variables, one of each type that is copied, and the code that changes them
        const Declarations = "
int i = 1; float f = 1.0; bool b = False; date d = 2026-01-01Z; number n = 1n; binary x = <00>; string s = 'a';
int sub change() {
    ++i; f += 1.0; b = !b; d += 1D; n += 1; x += <00>; s += 'x';
    return i;
}
class D { public { int v = 0; } destructor() { change(); } }
class G {
    auto memberGate(string m) { return change(); }
    auto methodGate(string m) { return change(); }
}
class Raise { auto memberGate(string m) { change(); throw 'E'; } }
class It inherits AbstractIterator {
    public { int p = 0; }
    bool next() { if (!p) { change(); } return ++p < 2; }
    bool valid() { return p == 1; }
    auto getValue() { return p; }
}
class ItValue inherits AbstractIterator {
    public { int p = 0; }
    bool next() { return ++p < 2; }
    bool valid() { return p == 1; }
    auto getValue() { change(); return p; }
}
class M { public { int m = change(); } }
class S { public { auto a; static auto sa; } }
hashdecl H { int m = change(); }
hashdecl O { auto o; }
auto sub mk() { return new D(); }
auto g = new G();
auto raise = new Raise();
S so();
our auto ga;
auto gate_ref = \\g.foo;
";

        #! operations that change the variables, for loops that read the sizes: name: (code before the loop, operation)
        const LoopOperations = {
            "member": ("", "auto z = g.foo;"),
            "method": ("", "auto z = g.foo();"),
            "reference": ("auto r = \\g.foo;", "auto z = r;"),
            "added reference": ("auto r = \\g.foo; int y = 0;", "y += r;"),
            "added any": ("any r = \\g.foo; int y = 0;", "y += r;"),
            "reference added to a softint": ("auto r = \\g.foo; softint y = 0;", "y += r;"),
            "added top-level reference": ("int y = 0;", "y += gate_ref;"),
            "subtracted reference": ("auto r = \\g.foo; int y = 0;", "y -= r;"),
            "temporary": ("", "new D();"),
            "store": ("list<auto> l = (1, mk(), mk(), mk(), mk(), mk(), mk());", "l[c + 1] = 1;"),
        };

        #! groups of operations: name: (code before the first read, operation)
        const Groups = {
            "destructor run by a store": {
                "variable": ("auto w = mk();", "w = 1;"),
                "from a variable": ("auto w = mk(); auto w2 = 1;", "w = w2;"),
                "typed variable": ("*D w = mk();", "w = NOTHING;"),
                "remove": ("*D w = mk();", "remove w;"),
                "delete": ("auto w = mk();", "delete w;"),
                "hash key": ("hash<auto> w = {'a': mk(), 'b': 1};", "w.a = 1;"),
                "dynamic hash key": ("hash<auto> w = {'a': mk(), 'b': 1}; string key = 'a';", "w{key} = 1;"),
                "nested hash key": ("hash<auto> w = {'a': {'b': mk(), 'c': 1}};", "w.a.b = 1;"),
                "list element": ("list<auto> w = (1, mk());", "w[1] = 1;"),
                "remove a key": ("hash<auto> w = {'a': mk(), 'b': 1};", "remove w.a;"),
                "delete a key": ("hash<auto> w = {'a': mk(), 'b': 1};", "delete w.a;"),
                "minus assignment": ("hash<auto> w = {'a': mk(), 'b': 1};", "w -= 'a';"),
                "plus assignment": ("hash<auto> w = {'a': mk(), 'b': 1};", "w += {'a': 1};"),
                "splice": ("list<auto> w = (1, mk());", "splice w, 1;"),
                "extract": ("list<auto> w = (1, mk());", "extract w, 1;"),
                "pop": ("list<auto> w = (1, mk());", "pop w;"),
                "shift": ("list<auto> w = (mk(), 1);", "shift w;"),
                "list": ("list<auto> w = (1, mk());", "w = ();"),
                "typed hash": ("hash<string, D> w = {'a': mk()};", "remove w.a;"),
                "typed list": ("list<D> w = (mk(),);", "w = ();"),
                "beside typed stores": ("auto w = mk(); hash<string, int> h; list<int> l;",
                    "h.a = 1; l[0] = 1; h{'b'} = 1; w = 1;"),
                "key of a hash<string, auto>": ("hash<string, auto> w = {'a': mk(), 'b': 1};", "w.a = 1;"),
                "hashdecl member": ("hash<O> w = <O>{'o': mk()};", "w.o = 1;"),
                "map": ("list<auto> w = (1, mk());", "w = map 1, w;"),
                "member": ("so.a = mk();", "so.a = 1;"),
                "remove a member": ("so.a = mk();", "remove so.a;"),
                "static member": ("S::sa = mk();", "S::sa = 1;"),
                "global variable": ("ga = mk();", "ga = 1;"),
                "reference": ("auto w = mk(); reference<auto> r = \\w;", "r = 1;"),
                "exception": ("auto w = mk();", "try { throw 'A', 'b', remove w; } catch () { }"),
            },
            "destructor run by a temporary or a scope": {
                "member of a new object": ("", "auto z = new D().v;"),
                "statement": ("", "new D();"),
                "scope": ("", "{ D z(); }"),
                "scope with a value": ("", "{ auto z = new D(); }"),
                "hash": ("", "auto z = {'a': new D(), 'b': 1}.b;"),
                "list": ("", "auto z = (new D(), 5)[1];"),
                "nested temporary": ("", "auto z = (new D(), 1 + (5, 6)[1])[1];"),
                "sum of hashes": ("hash<auto> w = {'a': 1};", "auto z = (w + {'b': new D()}).a;"),
                "instanceof": ("", "bool z = new D() instanceof D;"),
                "exists": ("", "bool z = exists new D();"),
                "comparison": ("", "bool z = new D() === 1;"),
                "conditional": ("", "auto z = so ? new D().v : 1;"),
                "map": ("", "auto z = map 1, (new D(),);"),
                "foreach": ("", "foreach auto z in ((new D(),)) { }"),
                "condition": ("auto w = mk();", "bool z = (remove w) ? True : False;"),
                "read beside it": ("", "auto z = (new D(), i, f, b, d, n, x, s)[1];"),
            },
            "gates": {
                "member": ("", "auto z = g.foo;"),
                "expression": ("", "int z = g.foo + 1;"),
                "dynamic member": ("string key = 'foo';", "auto z = g{key};"),
                "object": ("object w = g;", "auto z = w.foo;"),
                "in a hash": ("auto w = {'x': g};", "auto z = w.x.foo;"),
                "method": ("auto w = g;", "auto z = w.foo();"),
                "condition": ("int c = 0;", "if (g.foo) { ++c; }"),
                "reference": ("reference<auto> r = \\g.foo;", "auto z = r;"),
                "reference to an int": ("reference<int> r = \\g.foo;", "int z = r;"),
                "reference in a variable": ("auto r = \\g.foo;", "auto z = r;"),
                "condition with a reference": ("auto r = \\g.foo; int c = 0;", "if (r) { ++c; }"),
                "added reference": ("auto r = \\g.foo; int y = 0;", "y += r;"),
                "reference added to a softint": ("any r = \\g.foo; softint y = 0;", "y += r;"),
                "added top-level reference": ("int y = 0;", "y += gate_ref;"),
                "reference in a closure variable": ("auto r = \\g.foo; code c = auto sub () { return r; };",
                    "auto z = r;"),
            },
            # created before the reads, as the call of a constructor lets the code read the variables again
            "iterators": {
                "foreach": ("It w();", "foreach auto z in (w) { }"),
                "map": ("It w();", "auto z = map 1, w;"),
                "map with a condition": ("It w();", "auto z = map 1, w, True;"),
                "hash map": ("It w();", "auto z = map {'a': $1}, w;"),
                "select": ("It w();", "auto z = select w, True;"),
                "foldl": ("It w();", "auto z = foldl $1, w;"),
                "value in map": ("ItValue w();", "auto z = map $1, w;"),
                "value in foreach": ("ItValue w();", "foreach auto z in (w) { }"),
            },
            # the catch block begins without a call, too
            "exceptions": {
                "gate": ("", "try { auto z = raise.foo; } catch () { }"),
                "read in the catch block": ("int r = 0;",
                    "try { auto z = raise.foo; } catch () { r = i; } if (r != i) { printf('stale: %d ', r); }"),
                "loop in the catch block": ("int r = 0; int e = i;",
                    "try { auto z = raise.foo; } catch () { while (i == e && ++r < 9) { } } "
                    "if (r) { printf('stale '); }"),
            },
            "initializers": {
                "member": ("", "auto z = new M();"),
                "hashdecl": ("", "auto z = <H>{};"),
                "hashdecl variable": ("", "hash<H> z();"),
                "hashdecl cast": ("hash<auto> w = {};", "auto z = cast<hash<H>>(w);"),
            },
        };

        #! @param 1 the code before the first read; 2: the operation; 3: the end with the result
        const Values = "%s
int i0 = i; float f0 = f; bool b0 = b; date d0 = d; number n0 = n; binary x0 = x; string s0 = s;
%s
int i1 = i; float f1 = f; bool b1 = b; date d1 = d; number n1 = n; binary x1 = x; string s1 = s;
%s";

        #! the condition of a loop; it ends after 5 rounds if it does not see the change
        const Loop = "%s
int c0 = 0; int i0 = i;
while (i < i0 + 1) { if (++c0 > 4) { break; } %s }
%s";

        #! a catch block
        const Catch = "%s
int c0 = 0; int c1 = 0; int i0 = i; string s0 = s; int i1; string s1;
try { %s c1 = 1 / c0; } catch () { i1 = i; s1 = s; }
%s";

        #! the results of the three forms: how each variable changed; the rounds; how the variables changed
        const ValuesResult = "sprintf('%d%d%d%d%d%d%d', i1 - i0, f1 - f0, b1 != b0, d1 == d0 + 1D, n1 - n0, "
            "x1.size() - x0.size(), s1.size() - s0.size())";
        const LoopResult = "sprintf('%d', c0)";
        const CatchResult = "sprintf('%d%d', i1 - i0, s1.size() - s0.size())";

        #! the results of every operation
        const Expected = "1111111 1 11";

        #! the code that gets several values of one variable, which changes between the reads
        const ChainDeclarations = "
auto sub num(auto v) { return v.typeCode() == NT_NUMBER ? v.toInt() : v.size(); }
string sub args(auto a, auto x1, auto b, auto x2, auto c, auto x3, auto e) {
    return sprintf('%d%d%d', num(b) - num(a), num(c) - num(b), num(e) - num(c));
}
string sub elems(list<auto> l) { return args(l[0], l[1], l[2], l[3], l[4], l[5], l[6]); }
string sub members(hash<auto> h) { return args(h.a, h.b, h.c, h.d, h.e, h.f, h.g); }
";

        #! operations that change the variables and give a value, without a call: name: expression
        const ChainOperations = {
            "gate": "g.foo",
            "initializer": "<H>{}",
            "iterator": "(map 1, it)",
        };

        #! the expressions with the reads: %1$s is the variable, %2$s the operation
        const ChainForms = (
            "args(%1$s, %2$s, %1$s, %2$s, %1$s, %2$s, %1$s)",
            "elems((%1$s, %2$s, %1$s, %2$s, %1$s, %2$s, %1$s))",
            "members({'a': %1$s, 'b': %2$s, 'c': %1$s, 'd': %2$s, 'e': %1$s, 'f': %2$s, 'g': %1$s})",
        );
    }

    private {
        string qore_bin;
        string qcc_bin;
        string env;
    }

    constructor(int part) : QUnit::Test("top-level variables changed by user code", "1.0", \ARGV) {
        qore_bin = TestInterpreter::qore_interpreter();
        qcc_bin = TestInterpreter::require_qcc_compiler();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);

        # Keep each group intact so every operation still runs in all execution modes.
        if (part == 1 || part == 2) {
            foreach hash<auto> i in (Groups.pairIterator()) {
                if (part == 1) {
                    addTestCase(i.key + ": in functions", \groupTest(), (i.value, False));
                } else {
                    addTestCase(i.key + ": in top-level code", \groupTest(), (i.value, True));
                }
            }
        } else {
            addTestCase("a loop with stores that release no object", \typedStoreTest());
            addTestCase("the sizes of variables in loops: in functions", \loopSizeTest(), False);
            addTestCase("the sizes of variables in loops: in top-level code", \loopSizeTest(), True);
            addTestCase("the target of an addition", \addTargetTest());
            addTestCase("the destructor of a value added: in functions", \addDestructorTest(), False);
            addTestCase("the destructor of a value added: in top-level code", \addDestructorTest(), True);
            # a function without debugging steps can have no instruction that may run user code
            addTestCase("without debugging: gates", \groupTest(), (Groups.gates, False, "%no-debugging\n"));
            addTestCase("without debugging: loops", \loopSizeTest(), (False, "%no-debugging\n"));
            addTestCase("without debugging: functions without calls", \noDebuggingTest());
            addTestCase("several reads in one expression: in functions", \chainTest(), False);
            addTestCase("several reads in one expression: in top-level code", \chainTest(), True);
        }
        set_return_value(main());
    }

    #! A value read stays valid when the variable is read again after user code changed it, however often
    chainTest(bool top_level) {
        string code = ChainDeclarations;
        list<string> lines();
        foreach hash<auto> op in (ChainOperations.pairIterator()) {
            foreach string var in (("s", "x", "n")) {
                foreach string form in (ChainForms) {
                    # an iterator is used up by its first use
                    string expr = replace(replace(form, "%1$s", var), "%2$s", op.value);
                    string decl;
                    if (op.key == "iterator") {
                        for (int no = 1; no < 4; ++no) {
                            decl += sprintf("It it%d(); ", no);
                            splice expr, expr.find("it)"), 3, sprintf("it%d)", no);
                        }
                    }
                    string name = sprintf("%s %s %d", op.key, var, $#);
                    if (top_level) {
                        code += sprintf("{ %sprintf(\"%s: %%s\\n\", %s); }\n", decl, name, expr);
                    } else {
                        code += sprintf("string sub chain_%d() { %sreturn %s; }\nprintf(\"%s: %%s\\n\", chain_%d());\n",
                            lines.size(), decl, expr, name, lines.size());
                    }
                    lines += name + ": 111";
                }
            }
        }
        checkModes(lines.join("\n") + "\n", code);
    }

    #! Stores to containers without objects run no user code, but a call in the loop does
    typedStoreTest() {
        string code = "
string sub loop(int max, bool call) {
    hash<string, int> h; list<int> l; hash<string, hash<string, int>> hh; int sum = 0; string key = 'b';
    for (int c = 0; c < max; ++c) {
        h.a = c; h{key} = c; l[0] = c; hh.x = {'y': c};
        sum += s.size() + i;
        if (call && c == 1) { change(); }
    }
    return sprintf('%d %d %d %d %d', sum, h.a, h.b, l[0], hh.x.y);
}
printf(\"%s\\n\", loop(4, False));
printf(\"%s\\n\", loop(4, True));
";
        # s.size() + i is 2, and 4 after the change
        checkModes("8 3 3 3 3\n12 3 3 3 3\n", code);
    }

    #! The size of a variable, which can be read once before a loop, changes in the loop
    loopSizeTest(bool top_level, string directives = "") {
        string code;
        string expected;
        foreach hash<auto> op in (LoopOperations.pairIterator()) {
            string body = sprintf("%s
int s0 = s.size(); int x0 = x.size(); int t = 0; int u = 0; int n = 0;
for (int c = 0; c < 3; ++c) { %s t = t * 10 + s.size() - s0; u = u * 10 + x.size() - x0; }
int c = 3;
while (s.size() < s0 + 6) { if (++n > 6) { break; } %s ++c; }
", op.value[0], op.value[1], op.value[1]);
            if (top_level) {
                code += sprintf("{ %s printf(\"%s: %%d %%d %%d\\n\", t, u, n); }\n", body, op.key);
            } else {
                code += sprintf("string sub loop_%d() { %s return sprintf('%%d %%d %%d', t, u, n); }\n"
                    "printf(\"%s: %%s\\n\", loop_%d());\n", $#, body, op.key, $#);
            }
            expected += op.key + ": 123 123 3\n";
        }
        checkModes(expected, code, directives);
    }

    #! The addition of a reference is the only instruction of a function that can run user code
    noDebuggingTest() {
        checkModes("1 1 False\n", "
int sub added() { int x0 = i; int y = 0; y += gate_ref; return i - x0; }
int sub parameter(auto r) { int x0 = i; int y = 0; y += r; return i - x0; }
bool sub same() { string s0 = s; int y = 0; y += gate_ref; return s0 == s; }
printf(\"%d %d %y\\n\", added(), parameter(\\g.foo), same());
", "%no-debugging\n");
    }

    #! The value added is read first, as its read can change the target
    addTargetTest() {
        checkModes("4 4\n", "
int sub add() { auto r = \\g.foo; i = 1; i += r; return i; }
int a = add();
auto r = \\g.foo;
i = 1;
i += r;
printf(\"%d %d\\n\", a, i);
");
    }

    #! The value added is an object, or a list with one, whose destructor changes the target: it runs at the end of the
    #! statement, after the value of the operation has been read, also if it raises an exception
    addDestructorTest(bool top_level) {
        list<string> statements = (
            "int z = (i += r); printf('%d %d; ', z, i);",
            "int z = (i += l); printf('%d %d; ', z, i);",
            "int y = 0; auto z = (y += r, i); printf('%y %d %d; ', z, y, i);",
            "i += r; printf('%d; ', i);",
            "i += l; printf('%d; ', i);",
            "try { i += t; } catch (hash<auto> ex) { printf('%s %d; ', ex.err, i); }",
            "int z = 5; try { z = (i += t); } catch (hash<auto> ex) { printf('%s %d %d; ', ex.err, z, i); }",
            # the sum is stored before the object is released: the variable had no value
            "int u; try { u += t; } catch (hash<auto> ex) { printf('%s %y; ', ex.err, u); }",
        );
        string code = "
class DT { destructor() { change(); throw 'DT'; } }
class GD { auto memberGate(string m) { return m == 'obj' ? new D() : m == 'list' ? (1, new D()) : new DT(); } }
GD gd();
";
        string vars = "i = 1; auto r = \\gd.obj; auto l = \\gd.list; auto t = \\gd.raise;";
        map code += top_level
            ? sprintf("{ %s %s }\n", vars, $1)
            : sprintf("sub add_%d() { %s %s }\nadd_%d();\n", $#, vars, $1, $#), statements;
        checkModes("1 2; 1 2; [0, 1] 0 2; 2; 2; DT 2; DT 1 2; DT 0; ", code);
    }

    groupTest(hash<auto> operations, bool top_level, string directives = "") {
        # one line for each operation
        checkModes((foldl $1 + "\n" + $2, (map $1 + ": " + Expected, keys operations)), program(operations, top_level),
            directives);
    }

    #! Runs the code in every mode and compares the output
    private checkModes(string expected, string code, string directives = "") {
        TmpDir dir("top-level-variables-");
        string script = dir.path + "/case.q";
        {
            File file();
            file.open2(script, O_CREAT | O_WRONLY | O_TRUNC);
            file.write("%modern\n" + directives + Declarations + code);
        }

        foreach string mode in (("ast", "ir", "jit", "tiered")) {
            assertEq(expected, ExecModeHarness::run_command(command(script, mode)).out, mode);
        }
        # native code from the first call
        assertEq(expected, ExecModeHarness::run(command(script, "jit")), "jit (synchronous)");

        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        foreach int opt in (0, 3) {
            string exe = sprintf("%s/case-O%d", dir.path, opt);
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s -O%d -o %s %s",
                env, qcc_bin, opt, exe, script));
            assertTrue(is_file(exe), sprintf("qcc -O%d compiles the script: %s", opt, r.out));
            assertEq(expected, ExecModeHarness::run_command(sprintf("%s %s", env, exe)).out, sprintf("qcc -O%d", opt));
        }
    }

    #! Returns the code that prints a line with the results of each operation
    private string program(hash<auto> operations, bool top_level) {
        string rv;
        list<hash<auto>> forms = (
            {"code": Values, "result": ValuesResult},
            {"code": Loop, "result": LoopResult},
            {"code": Catch, "result": CatchResult},
        );
        foreach hash<auto> op in (operations.pairIterator()) {
            string line_end = $# + 1 < operations.size() ? "\\n" : "";
            int no = $#;
            if (top_level) {
                rv += sprintf("printf('%s:');\n", op.key);
                map rv += "{\n" + sprintf($1.code, op.value[0], op.value[1],
                    sprintf("printf(' %%s', %s);", $1.result)) + "\n}\n", forms;
                rv += sprintf("printf(\"%s\");\n", line_end);
            } else {
                map rv += sprintf("string sub run_%d_%d() {\n", no, $#) + sprintf($1.code, op.value[0], op.value[1],
                    sprintf("return %s;", $1.result)) + "\n}\n", forms;
                rv += sprintf("printf(\"%s: %%s %%s %%s%s\", run_%d_0(), run_%d_1(), run_%d_2());\n", op.key, line_end,
                    no, no, no);
            }
        }
        return rv;
    }

    private string command(string script, string mode) {
        return sprintf("%s QORE_IR_THRESHOLD=1 %s --exec-mode=%s %s", env, qore_bin, mode, script);
    }
}
