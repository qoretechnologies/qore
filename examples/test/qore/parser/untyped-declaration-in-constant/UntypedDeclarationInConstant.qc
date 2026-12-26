# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the UntypedDeclarationInConstant-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! a local variable declared without a type in code that is refused gives the parse error of the code
class UntypedDeclarationInConstantBase inherits QUnit::Test {
    public {
        #! sources that are refused: name, source, error
        const Errors = (
            ("an assignment", "const X = (my q = 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("in a list", "const X = (1, (my q = 1));", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("a list of variables", "const X = (my (q, r) = (1, 2));", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("another assignment operator", "const X = (my q += 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("a member", "const X = ((my q).a = 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("a class constant", "class C { public { const X = (my q = 1); } }", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("with a type", "const X = (int q = 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("an argument", "const X = strlen(my q = \"a\");", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("an operand", "const X = cast<int>(my q = 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("two declarations", "const X = (my q = my r = 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("an element", "const X = ((my q)[0] = 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("extract", "const X = (extract (my q), 0, 1);", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("chomp", "const X = (chomp (my q));", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("an enum member", "enum E { A = (my q = 1) }", "^ILLEGAL-VARIABLE-REFERENCE"),
            ("another declaration as the value", "const X = (my q = my r);", "^ILLEGAL-VARIABLE-REFERENCE"),
            # the assignment is refused before the expression is parsed as a constant
            ("an assignment in a case expression", "sub f(int a) { switch (a) { case (my q = 1): break; } }",
                "^PARSE-EXCEPTION: case expression needs run-time evaluation"),
            ("a case expression", "sub f(int a) { switch (a) { case (my q): break; } }",
                "^ILLEGAL-VARIABLE-REFERENCE"),
            ("a case expression with a type", "sub f(int a) { switch (a) { case (int q): break; } }",
                "^ILLEGAL-VARIABLE-REFERENCE"),
            ("an operand in a case expression", "sub f(int a) { switch (a) { case (my q) + 1: break; } }",
                "^ILLEGAL-VARIABLE-REFERENCE"),
        );
        #! code that uses a call that cannot be resolved; %s is the call
        const CallPlaces = (
            "const X = (map %s, (1, 2));", "enum E { A = (map %s, (1, 2)) }",
            "auto sub f() { return map %s, (1, 2); }", "auto sub f() { return map (%s) + 1, (1, 2); }",
            "sub f() { map print(%s), (1, 2); }", "class C { public { auto m = (map %s, (1, 2)); } }",
            "our auto g = (map %s, (1, 2));", "sub f(auto a = (map %s, (1, 2))) { }",
            "sub f() { code c = auto sub () { return map %s, (1, 2), $1 > 0; }; }",
            "auto sub f() { return map {$1: %s}, (1, 2); }", "auto sub f() { return select (1, 2), %s; }",
            "auto sub f() { return foldl %s, (1, 2); }",
        );
        #! calls that cannot be resolved and have a declaration as an argument, which is not parsed then
        const Calls = ("nofunc(%s)", "nofunc(1, %s)", "NoNamespace::nofunc(%s)", "nofunc(nofunc(%s))");
        #! what the types of the declarations below name
        const Types = "class Foo { public { int a; } constructor(auto x) { } } hashdecl HD { int a; } "
            "class Gen<T> { public { T v; } } ";
        #! declarations with a type that is resolved when the declaration is parsed; the last ones name no type
        const TypedDeclarations = (
            "Foo q", "*Foo q", "my Foo q", "hash<HD> q", "hash<Foo> q",
            "list<Foo> q", "hash<string, Foo> q", "reference<Foo> q", "code<int (Foo)> q", "Gen<Foo> q",
            "(Foo q, HD r)", "Foo q(1)", "hash<HD> q()", "list<Foo> q()", "Nope q", "list<Nope> q", "Nope q()",
        );
        #! declarations of global and thread-local variables with such a type
        const TypedGlobalDeclarations = (
            "our Foo q", "our hash<Foo> q", "our list<Foo> q", "our Nope q", "our Foo q(1)",
            "thread_local Foo q", "thread_local hash<Foo> q", "thread_local list<Foo> q", "thread_local Nope q",
            "thread_local Foo q(1)",
        );
        #! expressions that use a declaration as an operand; %s is the declaration
        const Expressions = (
            "map (%s = $1), (1, 2)", "map (%s), (1, 2)", "map $1, (%s = (1, 2))", "map (%s = $1), (1, 2), $1 > 0",
            "map $1, (1, 2), (%s = $1)", "map {$1: (%s = $1)}, (1, 2)", "map {(%s = $1): 1}, (\"a\", \"b\")",
            "map {$1: (%s = $1)}, (1, 2), $1 > 0", "foldl (%s = $1), (1, 2)", "foldr (%s = $1), (1, 2)",
            "foldl $1 + $2, (%s = (1, 2))", "foldl $1 + $2, (map (%s = $1), (1, 2))",
            "select (1, 2), (%s = $1)", "select (%s = (1, 2)), $1 > 0", "exists (%s)", "elements (%s = (1, 2))",
            "(%s = 1) ?? 2", "(%s = 1) ? 1 : 2", "1 ? (%s = 1) : 2", "(%s = 1) == 1", "(%s = 1) instanceof int",
            "!(%s = 1)", "-(%s = 1)", "~(%s = 1)", "(%s) + 1", "(%s)++", "--(%s)", "(%s = \"a\") =~ /a/",
            "(%s) =~ s/a/b/", "keys (%s = {})", "(%s = {}).a", "(%s = (1, 2))[0]", "(%s = (1, 2))[0..1]",
            "{\"a\": (%s = 1)}", "((%s = 1), 2)", "\\(%s)", "push (%s), 1", "pop (%s)", "shift (%s)",
            "unshift (%s), 1", "splice (%s), 0, 1", "trim (%s)", "delete (%s)", "remove (%s)", "new list(%s = 1)",
            "cast<list<int>>(%s = (1, 2))", "call_function(\"strlen\", %s = \"a\")", "(%s).foo()", "background (%s = 1)",
        );
        #! the assignment operators, each used on a declaration with and without a type
        const Operators = ("=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=");
        #! sources that are accepted
        const Accepted = (
            ("in a closure of a constant", "const X = (int sub () { my q = 1; return q; })();"),
            ("in a function with every operator", "sub f() { " + (foldl $1 + $2, (map sprintf("my q%d %s 1; ", $#, $1), Operators)) + "}"),
            ("in a function", "sub f() { my q = 1; q = \"a\"; my (r, s) = (1, 2); if (my t = r) { s = t; } }"),
        );

        #! parses a file in a restricted Program and in one without restrictions, then other code, and prints the errors
        const Host = '
%modern
%no-child-restrictions
string source = File::readTextFile(ARGV[0]);
foreach int po in ((PO_NEW_STYLE, PO_NEW_STYLE | PO_LOCKDOWN)) {
    Program p(po);
    try {
        p.parse(source, "code");
        printf("parsed\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
        p.parse("int sub later() { return 2; }", "later");
        printf("%d\n", p.callFunction("later"));
    }
}
';
    }

    private {
        string qore_bin = TestInterpreter::qore_interpreter();
        string tmp = make_tmp_dir();
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        {
            File f();
            f.open2(tmp + "/host.q", O_CREAT | O_TRUNC | O_WRONLY);
            f.write(Host);
        }
        addPartCase(1, "errors", \testErrors());
        addPartCase(1, "assignment operators", \testOperators());
        addPartCase(1, "operands", \testExpressions());
        addPartCase(2, "arguments of calls that cannot be resolved", \testCalls());
        addPartCase(2, "declarations with a type as arguments of such calls", \testTypedCalls());
        addPartCase(1, "accepted sources", \testAccepted());
        addPartCase(2, "global declarations with a type as arguments of such calls", \testTypedGlobalCalls());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalTearDown() {
        remove_tree(tmp);
    }

    testErrors() {
        foreach list<auto> source in (Errors) {
            checkError(source[0], source[1], source[2]);
        }
    }

    testOperators() {
        foreach string op in (Operators) {
            foreach string decl in (("my q", "int q", "our q")) {
                checkError(decl + " " + op, sprintf("const X = (%s %s 1);", decl, op), "^ILLEGAL-VARIABLE-REFERENCE");
            }
        }
    }

    testExpressions() {
        foreach string expression in (Expressions) {
            foreach string decl in (("my q", "int q", "auto q")) {
                string code = replace(expression, "%s", decl);
                checkError(code, sprintf("const X = (%s);", code), "^(ILLEGAL-|PARSE-)");
                checkError("enum " + code, sprintf("enum E { A = (%s) }", code),
                    "^(ILLEGAL-|PARSE-)");
            }
        }
    }

    testCalls() {
        foreach string place in (CallPlaces) {
            foreach string call in (Calls) {
                foreach string decl in (("my q", "int q", "my (q, r)")) {
                    string source = replace(place, "%s", replace(call, "%s", decl));
                    checkError(source, source, "^(ILLEGAL-|PARSE-)");
                }
            }
        }
    }

    testTypedCalls() {
        checkTypedCalls(TypedDeclarations);
    }

    testTypedGlobalCalls() {
        checkTypedCalls(TypedGlobalDeclarations);
    }

    #! checks the calls with each of the declarations as the argument
    private checkTypedCalls(list<string> decls) {
        foreach string place in (CallPlaces) {
            foreach string decl in (decls) {
                string source = replace(place, "%s", sprintf("nofunc(%s)", decl));
                checkError(source, Types + source, "^(ILLEGAL-|PARSE-|UNKNOWN-)");
            }
        }
    }

    #! checks that the source is refused with the given error in both Programs, which can then parse other code
    private checkError(string name, string source, string error) {
        hash<ExecModeHarness::ModeRunResult> r = parse(source);
        assertEq(0, r.rc, name + ": " + r.stderr);
        list<string> lines = r.stdout.split("\n");
        for (int i = 0; i < 4; i += 2) {
            assertRegex(error, lines[i] ?? "", name);
            assertEq("2", lines[i + 1], name);
        }
    }

    testAccepted() {
        foreach list<auto> source in (Accepted) {
            hash<ExecModeHarness::ModeRunResult> r = parse(source[1]);
            assertEq(0, r.rc, source[0] + ": " + r.stderr);
            assertEq("parsed\nparsed\n", r.stdout, source[0]);
        }
    }

    private hash<ExecModeHarness::ModeRunResult> parse(string source) {
        string path = tmp + "/source.q";
        {
            File f();
            f.open2(path, O_CREAT | O_TRUNC | O_WRONLY);
            f.write(source);
        }
        return ExecModeHarness::run_command(sprintf("%s %s %s", shellQuote(qore_bin), shellQuote(tmp + "/host.q"),
            shellQuote(path)));
    }

    private static string shellQuote(string value) {
        return "'" + replace(value, "'", "'\\''") + "'";
    }
}
