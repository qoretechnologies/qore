# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the TypeLimits-<n>.qtest tests: each runs one part of them, so that each takes a short time, and together
# they run every case (see addPartCase()); one test with every case took 293 s in a debug build.  Part 2 has the case
# that makes 1000 declarations in each execution mode, and part 4 the case with threads that have small stacks

#! the limits of types: 128 levels of type arguments and a name of 16384 characters
/** The levels of soft lists and references, and all levels of a name with a generic class, have a limit of 6, and the
    types in these levels have a total of 256.  A type beyond a limit is a parse error where it is written or named by a
    declaration, and an exception when a call or a new object needs it at run time.  The Program can be used afterwards.
*/
class TypeLimitsBase inherits QUnit::Test {
    public {
        #! the most levels of type arguments
        const Levels = 128;

        #! the most levels of soft lists and references, and of all type arguments of a name with a generic class
        const ComparedLevels = 6;

        #! the greatest total of the types in a name, each doubled for each level around it that ComparedLevels limits
        const ComparedSize = 256;

        #! levels of the declarations whose type arguments double, the fewest with a name that is over the limit (one more
        #! for classes, whose names are shorter)
        const Doublings = 10;

        #! the most bytes of the text of a type
        const TextSize = 65536;

        #! the longest name of a type
        const NameSize = 16384;

        #! declarations for the written types
        const Decls = "public class G<T> { public { *T v; } static int s() { return 1; } }\n"
            "public hashdecl H<T> { *T v; }\npublic class P<A, B> { public { *A a; *B b; } }\nsub g<T>() { }\n";

        #! written types: name, text of each level before and after the inner type, levels in each of them, the most levels
        const Nested = (
            ("hash", "hash<string, ", ">"),
            ("list", "list<", ">"),
            ("list or nothing", "list<*", ">"),
            ("soft list", "softlist<", ">", 1, ComparedLevels),
            ("reference", "reference<", ">", 1, ComparedLevels),
            ("union and list", "union<int, list<", ">>", 2),
            ("callable type", "code<", "()>"),
            ("callable type with a parameter", "code<int(", ")>"),
            ("union", "union<int, ", ">"),
            ("generic class", "G<", ">", 1, ComparedLevels),
            ("generic class with its type", "object<G<", ">>", 1, ComparedLevels),
            ("builtin generic class", "Queue<", ">", 1, ComparedLevels),
            ("builtin generic hashdecl", "hash<KeyValueInfo<", ">>", 2),
            ("wildcard", "G<? extends ", ">", 1, ComparedLevels),
            ("soft lists and hashes of lists", "softlist<hash<string, list<", ">>>", 1, ComparedLevels),
            ("reference to a union", "reference<union<int, ", ">>", 1, ComparedLevels),
            ("optional soft list in a callable type", "code<*softlist<", ">()>", 1, ComparedLevels),
            ("wildcard in a list", "list<G<? super ", ">>", 2, ComparedLevels),
        );

        #! declarations that use the type T
        const Uses = (
            "sub t() { *T x; }",
            "int sub t(*T x) { return 1; }",
            "typedef X = T;\nsub t() { *X x; }",
            "auto sub t(auto v) { return cast<*T>(v); }",
            "class M { public { *T m; } }",
            "hashdecl M { *T m; }",
            "sub t() { g<T>(); }",
            "int sub t() { return G<T>::s(); }",
            "class M inherits G<T> { }",
            "hashdecl M inherits H<T> { int m; }",
            "auto sub t() { return new G<T>(); }",
            "sub t() { G<T> x(); }",
            "bool sub t(auto v) { return v instanceof T; }",
            "auto sub t() { return int sub (*T x) { return 1; }; }",
            "auto sub t() { return *T sub () { return NOTHING; }; }",
            "sub t(list<auto> l) { foreach *T x in (l) { } }",
            "our *T x;",
            "class M { public { static *T m; } }",
            "class M { *T m(*T x) { return x; } }",
            "class M { public { const *T m = NOTHING; } }",
            "sub t<X = T>(*X x) { }",
            # the text of a type parameter of a class can have 3 levels of its own
            "typedef Y = T;\nclass M<X = Y> { public { *X x; } }",
            "sub t(*T x) { }\nsub t(string x) { }",
        );

        #! a source with declarations that make types grow while they are called: name, source, error
        const Growing = (
            ("function", "int sub f<T>() { return f<P<T, T>>(); }\nf<int>();", "f"),
            ("inferred type argument", "int sub f<T>(T v) { P<T, T> x(); return f(x); }\nf(1);", "f"),
            ("static method", "class C<T> { static int s() { return C<P<T, T>>::s(); } }\nC<int>::s();", "C::s"),
            ("method", "class C { int m<T>() { return self.m<P<T, T>>(); } }\nnew C().m<int>();", "m"),
            ("new object", "class C<T> { constructor() { C<P<T, T>> x(); } }\nC<int> x();", "C"),
            ("list", "int sub f<T>(int i) { return f<G<list<T>>>(i + 1); }\nf<int>(1);", "f"),
        );
    }

    private {
        #! traces code that does not run on the IR tier with --exec-mode=ir
        const IRTraceEnv = ExecModeHarness::TraceEnv + " QORE_IR_TRACE_FALLBACK=1 QORE_IR_TRACE_AST_TIER=1";

        string qore_bin = TestInterpreter::qore_interpreter();
        string tmp = make_tmp_dir();

        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;

        addPartCase(1, "written types", \testWritten());
        addPartCase(1, "declarations that use a type", \testUses());
        addPartCase(1, "types in expressions and type names", \testText());
        addPartCase(1, "levels and total of types that are compared", \testCompared());
        addPartCase(1, "generic hashdecls in each other", \testHashDecls());
        addPartCase(1, "texts of types at run time", \testRuntimeTexts());
        addPartCase(1, "malformed texts of types at run time", \testMalformedTexts());
        addPartCase(1, "types of serialized values", \testSerialized());
        addPartCase(1, "levels of saved data", \testSavedDataLevels());
        addPartCase(2, "text of errors as a type", \testErrorText());
        addPartCase(2, "generic hashdecls that name each other", \testHashDeclChain());
        addPartCase(3, "types of values", \testValueTypes());
        addPartCase(3, "declarations with growing types", \testDeclarations());
        addPartCase(3, "types that grow at run time", \testGrowing());
        addPartCase(4, "types in threads with small stacks", \testSmallStacks());
        set_return_value(main());
    }

    #! Adds the case if this test runs its part
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalTearDown() {
        remove_tree(tmp);
    }

    testWritten() {
        foreach list<auto> n in (Nested) {
            int most = n[4] ?? Levels;
            string half = checkSource(n[0], Decls + "sub t() { *" + nested(n, most / 2) + " x; }");
            assertEq("ok\nafter 42\n", half, n[0]);
            assertEq("ok\nafter 42\n", checkSource(n[0], Decls + "sub t() { *" + nested(n, most) + " x; }"), n[0]);
            assertEq("PARSE-TYPE-ERROR limit\nafter 42\n",
                checkSource(n[0], Decls + "sub t() { *" + nested(n, most + 1) + " x; }"), n[0]);
        }
    }

    testUses() {
        # the kind of the levels and the most levels
        foreach list<auto> kind in (((("", "G<", ">"), ComparedLevels), (("", "softlist<", ">"), ComparedLevels),
                (("", "list<", ">"), Levels))) {
            foreach string use in (Uses) {
                bool generic = use =~ /[GH]<T>/;
                if (generic && kind[0][1] != "G<") {
                    # the generic class makes all levels count
                    continue;
                }
                string at = use;
                at =~ s/\bT\b/@/g;
                foreach list<auto> i in (((kind[1], "ok"), (kind[1] + 1, "PARSE-TYPE-ERROR limit"))) {
                    # G<T> has one level more than T, and the type of the hashdecl H<T> is hash<H<T>>
                    int levels = i[0] - (generic ? (use =~ /H<T>/ ? 2 : 1) : 0);
                    assertEq(i[1] + "\nafter 42\n",
                        checkSource("use", Decls + replace(at, "@", nested(kind[0], levels))), kind[0][1] + " " + use);
                }
            }
        }
    }

    testText() {
        foreach list<auto> n in (Nested) {
            foreach list<auto> i in (((n[4] ?? Levels, "ok ok ok"), ((n[4] ?? Levels) + 1, "limit limit limit"))) {
                assertEq(i[1] + "\n43\n", run("%modern\n%requires reflection\n" + Decls + '
string sub result(code<nothing()> f) {
    try {
        f();
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.desc =~ /at most (LEVELS levels|COMPARED levels|256)/ && ex.desc.size() < 2000 ? "limit"
            : ex.err + (ex.desc.size() < 400 ? " short" : " long");
    }
}
our string type = File::readTextFile(ARGV[0]);
Program p(PO_NEW_STYLE);
p.parse("public class G<T> { public { *T v; } }", "decls");
string type_expr = sprintf("call_function(\"rand\") instanceof %s", type);
printf("%s %s %s\n", result(sub () { Expression e = p.getExpression(type_expr, "e"); remove e; }),
    result(sub () { Expression e(p, type_expr, "e"); }), result(sub () { Type t(type); }));
printf("%d\n", p.getExpression("42 + 1", "e").eval());
', NOTHING, nested(n, i[0])), n[0] + " " + i[0]);
            }
        }
    }

    testCompared() {
        # types of 100 alternatives without soft lists, references and generic classes
        list<string> alternatives = ();
        foreach string type in ("int", "string", "bool", "date") {
            alternatives += map strmul("list<", $1) + type + strmul(">", $1), xrange(1, 26);
        }
        assertEq(100, alternatives.size());
        hash<string, string> types = {
            "union<" + alternatives.join(", ") + ">": "ok",
            "softlist<union<" + alternatives.join(", ") + ">>": "ok",
            # 64 types that count as 4, and one more
            "softlist<softlist<union<" + alternatives[0..63].join(", ") + ">>>": "ok",
            "softlist<softlist<union<" + alternatives[0..64].join(", ") + ">>>": "total",
            # the return type of a callable type counts as any other type
            "union<" + (map strmul("reference<", 6) + "code<" + $1 + "()>" + strmul(">", 6),
                ("int", "string", "bool", "date")).join(", ") + ">": "ok",
            "union<" + (map strmul("reference<", 6) + "code<" + $1 + "()>" + strmul(">", 6),
                ("int", "string", "bool", "date", "float")).join(", ") + ">": "total",
            "union<int, list<softlist<softlist<union<" + alternatives[0..63].join(", ") + ">>>>>": "total",
            # different kinds have one limit, with any levels between them
            "softlist<softlist<hash<string, softlist<list<reference<union<int, *reference<list<reference<int>>>>>>>>>>": "ok",
            "softlist<softlist<hash<string, softlist<list<softlist<reference<union<int, *reference<list<reference<int>>>>>>>>>>>": "levels",
            # each way down has levels of its own
            "union<" + strmul("softlist<", 6) + "int" + strmul(">", 6) + ", " + strmul("reference<", 6) + "string"
                + strmul(">", 6) + ">": "ok",
            # all levels of a name with a generic class count, also outside of it, but not those of a generic hashdecl
            strmul("list<", 5) + "G<int>" + strmul(">", 5): "ok",
            strmul("list<", 6) + "G<int>" + strmul(">", 6): "levels",
            strmul("list<", 5) + "object<G<int>>" + strmul(">", 5): "ok",
            strmul("hash<string, ", 3) + "Queue<list<list<list<int>>>>" + strmul(">", 3): "levels",
            strmul("list<", 20) + "hash<H<int>>" + strmul(">", 20): "ok",
            strmul("list<", 20) + "hash<Qore::KeyValueInfo<int>>" + strmul(">", 20): "ok",
            "hash<H<" + strmul("list<", 20) + "int" + strmul(">", 22): "ok",
            "hash<H<" + strmul("list<", 5) + "G<int>" + strmul(">", 7): "levels",
            # a generic class around generic hashdecls makes all of their levels count
            "G<" + strmul("hash<H<", 2) + "list<int>" + strmul(">", 5): "ok",
            "G<" + strmul("hash<H<", 2) + "list<list<int>>" + strmul(">", 5): "levels",
            "G<" + strmul("hash<H<", 3) + "int" + strmul(">", 7): "levels",
            # nested hashes do not count, a reference to them is one level
            strmul("hash<string, ", 6) + "hash<auto>" + strmul(">", 6): "ok",
            "reference<" + strmul("hash<string, ", 5) + "bool" + strmul(">", 6): "ok",
            "*reference<" + strmul("hash<string, ", 5) + "hash<auto>" + strmul(">", 6): "ok",
        };
        # the error names the limit that the type is beyond
        hash<string, string> reasons = {
            "levels": sprintf("its soft lists or references are nested too deeply; these, and all type arguments in the "
                "name of a type with a generic class, can be nested in at most %d levels", ComparedLevels),
            "total": sprintf("it has too many types; the types in a name can have a total of at most %d, where each soft "
                "list and reference around a type doubles it, as does each type argument in the name of a type with a "
                "generic class", ComparedSize),
        };
        foreach hash<auto> i in (types.pairIterator()) {
            string shown = i.key.size() > 200 ? substr(i.key, 0, 200) + "..." : i.key;
            string rv = run("%modern\n%requires reflection\n" + Decls + '
string type = File::readTextFile(ARGV[0]);
try {
    Type t(type);
    printf("ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.desc);
}
Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_HASHDECLS);
p.parse("public class G<T> { public { *T v; } }\npublic hashdecl H<T> { *T v; }", "decls");
try {
    p.parse("sub t(" + type + " x) { }", "code");
    printf("ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s: %s\n", ex.err, ex.desc);
}
', NOTHING, i.key);
            list<string> lines = rv.split("\n");
            if (i.value == "ok") {
                assertEq(("ok", "ok"), lines[0..1], shown);
            } else {
                assertEq(sprintf("cannot resolve '%s' to any known type: %s", shown, reasons{i.value}), lines[0], shown);
                assertEq(sprintf("PARSE-TYPE-ERROR: cannot use type '%s': %s", shown, reasons{i.value}), lines[1], shown);
            }
        }
        # two types at the limit can be compared in both orders
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("ok\n", run('%modern
%requires reflection
string code_types = (map sprintf("code<%sint%s()>", strmul("list<", $1), strmul(">", $1)), xrange(1, 60)).join(", ");
list<Type> l = map new Type($1), (
    strmul("softlist<", 6) + "union<int, string, date, binary>" + strmul(">", 6),
    "softlist<softlist<union<" + (map strmul("list<", $1) + "int" + strmul(">", $1), xrange(1, 60)).join(", ") + ">>>",
    "union<" + code_types + ">", "code",
    strmul("reference<", 6) + "union<int, string, date, binary>" + strmul(">", 6),
    strmul("reference<", 6) + "union<int, string, date, float>" + strmul(">", 6),
    strmul("list<", 5) + "Queue<any>" + strmul(">", 5), strmul("list<", 5) + "Queue<auto>" + strmul(">", 5),
);
foreach Type a in (l) {
    foreach Type b in (l) {
        a.isAssignableFrom(b);
    }
}
printf("ok\n");
', mode), mode);
        }
    }

    #! the levels of generic hashdecls do not count for the limit of 6 levels, and their values are used as before
    testHashDecls() {
        int rows = 0;
        # the number of hashdecls, which are two levels each, the innermost type, its value, and all levels
        foreach list<auto> i in (((3, "int", "7", 6), (3, "softlist<int>", "(7,)", 7), (4, "int", "7", 8),
                (4, "softlist<int>", "(7,)", 9))) {
            string type = i[1];
            string source = sprintf("%%modern\n%%requires reflection\nhashdecl H<T> { *T v; }\nauto v0 = %s;\n", i[2]);
            for (int n = 1; n <= i[0]; ++n) {
                type = "hash<H<" + type + ">>";
                source += sprintf("%s v%d();\nv%d.v = v%d;\n", type, n, n, n - 1);
            }
            assertEq(i[3], type.size() - replace(type, "<", "").size(), type);
            source += sprintf("Type t(%y);\nprintf(\"%%y %%y %%y\\n\", v%d%s, v%d.fullType() == t.getName(), t.getName() == %y);\n",
                type, i[0], strmul(".v", i[0]), i[0], type);
            source += sprintf("auto wrong = {\"q\": 1};\ntry {\n    v1.v = wrong;\n    printf(\"no error\\n\");\n"
                "} catch (hash<ExceptionInfo> ex) {\n    printf(\"%%s\\n\", ex.err);\n}\n");
            foreach string mode in (ExecModeHarness::ExecModes) {
                assertEq(sprintf("%s True True\nRUNTIME-TYPE-ERROR\n", i[1] == "int" ? "7" : "[7]"), run(source, mode),
                    type + " " + mode);
                ++rows;
            }
        }
        assertEq(16, rows);
        # wildcards in them: each level is matched with the bound of the wildcard
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("12 rows\n", run('%modern
%requires reflection
hashdecl H<T> { *T v; }
string sub nested(string wildcard, int count, string inner) {
    return strmul("hash<H<" + wildcard, count) + inner + strmul(">>", count);
}
int rows = 0;
foreach int count in ((2, 3, 4)) {
    # the innermost types, and if the first accepts the second; a value of a soft type is made from a string
    foreach list<auto> i in ((("int", "int", True), ("int", "string", False), ("date", "date<absolute>", True),
            ("softint", "string", True))) {
        Type wild(nested("? extends ", count, i[0]));
        Type other_wild(nested("? extends ", count, i[1]));
        Type concrete(nested("", count, i[1]));
        list<bool> l = (wild.isAssignableFrom(concrete), wild.isAssignableFrom(other_wild),
            concrete.isAssignableFrom(wild), wild.isEqual(other_wild));
        if (l != (i[2], i[2], False, i[0] == i[1])) {
            printf("%d levels, %s from %s: %y\n", 2 * count, i[0], i[1], l);
        }
        ++rows;
    }
}
printf("%d rows\n", rows);
', mode), mode);
        }
    }

    #! each way in which the text of a type is read at run time, with texts at the limits and one above them
    testRuntimeTexts() {
        # a type is written by its path in serialized data, and both names are limited
        string name = strmul("n", NameSize - "list<hash<::>>".size());
        string expected = "levels ok ok ok ok ok\nlevels limit limit limit limit limit\n"
            "soft lists ok ok ok ok ok\nsoft lists limit limit limit limit limit\n"
            "generic class ok ok ok ok ok\ngeneric class limit limit limit limit limit\n"
            "size ok ok ok ok ok\nsize limit limit limit limit limit\n"
            "size in an inner type ok ok ok ok ok\nsize in an inner type limit limit limit limit limit\n"
            "name ok ok ok ok ok\nname limit limit limit limit limit\nint\n";
        string source = replace(replace('%modern
%allow-debugger
%requires reflection
%exec-class T
public hashdecl HASHDECL1 { int i; }
public hashdecl HASHDECL2 { int i; }
class T {
    constructor() {
        string levels = strmul("list<", LEVELS - 1) + "int" + strmul(">", LEVELS - 1);
        Program p(PO_NEW_STYLE);
        p.parse("sub find(" + levels + " v) {\n    printf(\"%y\", v);\n}\n"
            "sub find(list<hash<string, int>> v) {\n    printf(\"%y\", v);\n}\n"
            "sub find(list<hash<HASHDECL1>> v) {\n    printf(\"%y\", v);\n}\n"
            "sub find(" + strmul("softlist<", COMPARED) + "int" + strmul(">", COMPARED) + " v) {\n    printf(\"%y\", v);\n}\n"
            "sub find(" + strmul("list<", COMPARED - 1) + "Queue<int>" + strmul(">", COMPARED - 1)
            + " v) {\n    printf(\"%y\", v);\n}\n", "find");
        ProgramControl pc = p.getProgram();
        int space = TEXTSIZE - "list<hash<string, int>>".size();
        list<string> texts = (
            "levels", levels,
            "levels", "list<list<" + levels + ">>",
            "soft lists", strmul("softlist<", COMPARED) + "int" + strmul(">", COMPARED),
            "soft lists", strmul("softlist<", COMPARED + 1) + "int" + strmul(">", COMPARED + 1),
            "generic class", strmul("list<", COMPARED - 1) + "Queue<int>" + strmul(">", COMPARED - 1),
            "generic class", strmul("list<", COMPARED) + "Queue<int>" + strmul(">", COMPARED),
            "size", "list<" + strmul(" ", space) + "hash<string, int>>",
            "size", "list<" + strmul(" ", space + 1) + "hash<string, int>>",
            "size in an inner type", "list<hash<string, " + strmul(" ", space) + "int>>",
            "size in an inner type", "list<hash<string, " + strmul(" ", space + 1) + "int>>",
            "name", "list<hash<HASHDECL1>>",
            "name", "list<hash<HASHDECL2>>",
        );
        for (int i = 0; i < texts.size(); i += 2) {
            string text = texts[i + 1];
            printf("%s %s %s %s %s %s\n", texts[i], result(sub () { Type t(text); }),
                result(sub () { deserializeType(text); }),
                result(sub () { deserialize((), "_list", text); }),
                result(sub () { deserialize({}, "_hash", "^" + text); }),
                result(sub () { pc.findFunctionStatementId("find", (text,)); }));
        }
        # the types can be used afterwards
        printf("%s\n", new Type("int").getName());
    }

    # reads a serialized Type object after its name was replaced
    static deserializeType(string text) {
        hash<SerializationInfo> h = Serializable::serializeToData(new Type("list<int>"));
        string index = (keys h._index)[0];
        h._index{index}._class_data = replaceName(h._index{index}._class_data, text);
        if (cast<Type>(Serializable::deserialize(h)).getName() == "list<int>") {
            throw "NOT-REPLACED", "the name was not replaced";
        }
    }

    static auto replaceName(auto v, string text) {
        return v.typeCode() == NT_HASH
            ? map {$1.key: replaceName($1.value, text)}, v.pairIterator()
            : (v === "list<int>" ? text : v);
    }

    static deserialize(auto v, string key, string text) {
        hash<SerializationInfo> h = Serializable::serializeToData(v);
        string index = (keys h._index)[0];
        h._index{index}{key} = text;
        Serializable::deserialize(h);
    }

    static string result(code<nothing()> f) {
        try {
            f();
        } catch (hash<ExceptionInfo> ex) {
            return ex.desc =~ /at most (LEVELS levels|COMPARED levels|256)/ && ex.desc.size() < 700 ? "limit"
                : sprintf("%s:%s", ex.err, ex.desc.substr(0, 200));
        }
        return "ok";
    }
}
', "HASHDECL1", name), "HASHDECL2", name + "n");
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq(expected, run(source, mode), mode);
        }
    }

    #! a malformed text of a type names no type at run time, and code that is parsed afterwards has no error from it
    testMalformedTexts() {
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("list<int>: list<list<int>>, 1\n"
            "list< *int>: list<list<*int>>, 1\n"
            "hash<KeyValueInfo<int>>: list<hash<KeyValueInfo<int>>>, 1\n"
            "Queue<? extends int>: list<object<Queue<? extends int>>>, 1\n"
            "code<list<int>()>: list<code<list<int>()>>, 1\n"
            "list<<int>>: unknown, 1\n"
            "hash<string, list<<int>>>: unknown, 1\n"
            "hash<list<<int>>, string>: unknown, 1\n"
            "hash<KeyValueInfo<<int>>>: unknown, 1\n"
            "KeyValueInfo<<int>>: unknown, 1\n"
            "list<int, >: unknown, 1\n"
            "hash<string, list<int, >>: unknown, 1\n"
            "hash<string, list<list<int>, >>: unknown, 1\n"
            "list<, int>: unknown, 1\n"
            "list<list<int>: unknown, 1\n"
            "Queue<? extends >: unknown, 1\n"
            "list<Queue<? super >>: unknown, 1\n"
            "code<list<int, >()>: unknown, 1\n"
            "code<int(list<<int>>)>: unknown, 1\n", run('%modern
const Code = "
string sub get(string text) {
    try {
        return Serializable::deserialize(<SerializationInfo>{
            \"_data\": <ListSerializationInfo>{\"_list\": text, \"_elements\": ()},
        }).fullType();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err == \"DESERIALIZATION-ERROR\" && ex.desc =~ /known type/ ? \"unknown\" : ex.err + \" \" + ex.desc;
    }
}";
foreach string text in ("list<int>", "list< *int>", "hash<KeyValueInfo<int>>", "Queue<? extends int>", "code<list<int>()>",
    "list<<int>>", "hash<string, list<<int>>>", "hash<list<<int>>, string>", "hash<KeyValueInfo<<int>>>",
    "KeyValueInfo<<int>>", "list<int, >", "hash<string, list<int, >>", "hash<string, list<list<int>, >>",
    "list<, int>", "list<list<int>", "Queue<? extends >", "list<Queue<? super >>", "code<list<int, >()>",
    "code<int(list<<int>>)>") {
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    p.parse(Code, "get");
    printf("%s: ", text);
    # the text is read by code of the Program that is parsed again
    printf("%s, ", p.callFunction("get", text));
    p.parse("int sub later() { return 1; }", "later");
    printf("%d\n", p.callFunction("later"));
}
', mode), mode);
        }
    }

    #! a value can get a type with more levels than the text of a type can have: it is not written, as it cannot be read
    testSerialized() {
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("5 read\n6 read\n7 not written\nafter read\n", run('%modern
%exec-class T
class V<T> inherits Serializable { public { *T v; } }
class T {
    constructor() {
        auto v = (new V<int>(),);
        list<auto> all = ();
        for (int i = 1; i < 8; ++i) {
            all += (v,);
            v = (v,);
        }
        # the class is one more level, and the type that is written for a list is the type of its elements
        foreach int i in ((5, 6, 7)) {
            printf("%d %s\n", i, T::save(all[i - 1]));
        }
        printf("after %s\n", T::save(all[0]));
    }

    static string save(auto v) {
        try {
            auto r = Serializable::deserialize(Serializable::serialize(v));
            return r.fullType() == v.fullType() ? "read" : "read with the type " + r.fullType();
        } catch (hash<ExceptionInfo> ex) {
            return ex.err == "SERIALIZATION-ERROR" && ex.desc =~ /at most COMPARED levels/ ? "not written"
                : ex.err + ": " + ex.desc;
        }
    }
}
', mode), mode);
        }
    }

    #! the type of nested data has as many levels as the data, often more than types in sources: it must be read back
    testSavedDataLevels() {
        string source = '%modern
class Holder inherits Serializable { public { auto v; } constructor(auto x) { v = x; } }
sub check(string what, auto v) {
    auto r = Serializable::deserialize((new Holder(v)).serialize()).v;
    printf("%s: %d %y %y\n", what, (v.fullType() =~ x/(<)/g).size(), r.fullType() == v.fullType(), r === v);
}
check("literal", {"a": {"a": {"a": {"a": {"a": {"a": {"a": {"a": {"a": {"a": 1}}}}}}}}}});
auto h = 1;
auto l = 1;
for (int i = 1; i <= 12; ++i) {
    h = {"a": h};
    l = (l,);
    if (i >= 9) {
        check("hash", h);
        check("list", l);
    }
}
';
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("literal: 10 True True\nhash: 9 True True\nlist: 9 True True\nhash: 10 True True\n"
                "list: 10 True True\nhash: 11 True True\nlist: 11 True True\nhash: 12 True True\n"
                "list: 12 True True\n", run(source, mode), mode);
        }
    }

    #! a type at the limit is read, or refused with an ordinary error, in a thread with a small stack
    testSmallStacks() {
        if (!HAVE_MANAGE_STACK) {
            testSkip("stack management is not available");
        }
        foreach int kb in ((128, 256, 512)) {
            foreach list<auto> n in (Nested) {
                int most = n[4] ?? Levels;
                foreach int levels in ((most, most + 1)) {
                    string rv = run("%modern\n%requires reflection\n" + sprintf("const Size = %d;\n", kb * 1024) + Decls + '
string sub result(code<nothing()> f) {
    try {
        f();
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.desc =~ /at most (LEVELS levels|COMPARED levels|256)/ ? "limit" : (ex.desc =~ /stack/ ? "stack" : ex.err);
    }
}
our string type = File::readTextFile(ARGV[0]);
our Queue q();
sub test() {
    q.push(result(sub () { Type t(type); }));
    q.push(result(sub () {
        Program p(PO_NEW_STYLE);
        p.parse("public class G<T> { public { *T v; } }\nsub t() { *" + type + " x; }", "code");
    }));
}
int size = get_default_thread_stack_size();
set_default_thread_stack_size(Size);
background test();
set_default_thread_stack_size(size);
printf("%s %s\n", q.get(1m), q.get(1m));
', NOTHING, nested(n, levels));
                    assertRegex(levels == most ? "^(ok|stack) (ok|stack)$" : "^(limit|stack) (limit|stack)$",
                        rv, sprintf("%s %d levels, %d KB: %s", n[0], levels, kb, rv));
                    # these threads are large enough
                    if (kb == 512) {
                        assertEq(levels == most ? "ok ok\n" : "limit limit\n", rv, n[0] + " " + levels);
                    }
                }
            }
        }
    }

    #! names that are no types are ordinary errors
    testErrorText() {
        foreach string name in ("refused type: ", "refused type: 1 int", "refused type: 1") {
            string rv = checkSource("name", "sub t() { *list<" + name + "> x; }");
            assertRegex("^PARSE-[A-Z-]+ (?!limit)", rv, name);
            assertRegex("after 42\n$", rv, name);
        }
        # the error names the place in the source, the type, and the limit
        foreach list<auto> kind in ((("softlist<", ComparedLevels), ("list<", Levels))) {
            string type = strmul(kind[0], kind[1] + 1) + "int" + strmul(">", kind[1] + 1);
            assertEq(sprintf("PARSE-TYPE-ERROR source.q:3 %s at most %d levels\n", kind[0], kind[1]), run('%modern
try {
    new Program(PO_NEW_STYLE).parse(File::readTextFile(ARGV[0]), "source.q");
    printf("ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s %s:%d %s %s\n", ex.err, ex.file, ex.line, (ex.desc =~ x/cannot use type .\*?([a-z]+<)/)[0],
        (ex.desc =~ x/(at most [0-9]+ levels)/)[0]);
}
', NOTHING, "sub t() {\n    int i = 1;\n    *" + type + " x;\n}\n"));
        }
    }

    #! the declarations that the members of a generic hashdecl name are made with it
    testHashDeclChain() {
        if (!HAVE_MANAGE_STACK) {
            testSkip("stack management is not available");
        }
        # in a thread with a small stack first, then in one with room for all declarations
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("small: stack\nlarge: ok\nvalue: refused\nafter: ok\n", run('%modern
string sub result(code<nothing()> f) {
    try {
        f();
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err =~ /STACK-LIMIT-EXCEEDED/ ? "stack" : (ex.err == "RUNTIME-TYPE-ERROR" ? "refused" : ex.err + ": " + ex.desc);
    }
}
Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
string src = "hashdecl C1000<T> { *T v; }\n";
for (int i = 999; i >= 0; --i) {
    src += sprintf("hashdecl C%d<T> { *hash<C%d<T>> v; }\n", i, i + 1);
}
p.parse(src, "chain");
our Queue q();
sub use(string name, int kb) {
    int size = get_default_thread_stack_size();
    set_default_thread_stack_size(kb * 1024);
    background sub () {
        q.push(result(sub () { p.parse("auto sub " + name + "(auto v) { hash<C0<int>> h(); h.v = v; return h; }", name); }));
    }();
    set_default_thread_stack_size(size);
    printf("%s: %s\n", name, q.get(2m));
}
use("small", 256);
use("large", 32 * 1024);
printf("value: %s\n", result(sub () { p.callFunction("large", {"v": {"v": "x"}}); }));
printf("after: %s\n", result(sub () { p.callFunction("large", NOTHING); }));
', mode), mode);
        }
    }

    #! values get types beyond the limit without an error; a generic declaration that needs one raises the error
    testValueTypes() {
        foreach string mode in (ExecModeHarness::ExecModes) {
            assertEq("ok 7\nTYPE-LIMIT-ERROR\n", run('%modern
auto w = {"a": 7};
for (int i = 0; i < LEVELS + 1; ++i) {
    w = (map $1, {"x": w}.pairIterator())[0];
}
auto v = w;
while (exists v.key) {
    v = v.value;
}
printf("ok %d\n", v.a);
class G<T> { public { *T v; } constructor(T v) { self.v = v; } }
sub g<T>(T v) { G<T> x(v); }
try {
    g(w);
    printf("no error\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}
', mode), mode);
        }
    }

    testDeclarations() {
        foreach list<auto> i in (((Doublings - 1, "ok"), (Doublings, "PARSE-TYPE-ERROR limit"))) {
            foreach string kind in (keys doubled(1)) {
                # a typedef names a type like its text does: 4 levels have 16 types that count as 16 each
                int count = kind == "typedefs" ? i[0] - Doublings + 5 : i[0] + (kind == "inherited classes" ? 1 : 0);
                assertEq(i[1] + "\nafter 42\n", checkSource(kind, Decls + doubled(count){kind}), kind + " " + count);
            }
        }
        # typedefs that name each other have no levels of type arguments
        string chain = "typedef A0 = int;\n";
        for (int i = 0; i < 2 * Levels; ++i) {
            chain = sprintf("typedef A%d = A%d;\n", i + 1, i) + chain;
        }
        assertEq("ok\nafter 42\n", checkSource("typedefs", chain + sprintf("sub t() { *A%d x; }", 2 * Levels)));
        # typedefs that each add a level
        foreach list<auto> i in (((Levels, "ok", "code<A%d()>"), (Levels + 1, "PARSE-TYPE-ERROR limit", "code<A%d()>"),
                # a list in more than 64 levels is a list<auto>
                (Levels, "ok", "list<A%d>"), (Levels + 1, "ok", "list<A%d>"),
                (ComparedLevels, "ok", "G<A%d>"), (ComparedLevels + 1, "PARSE-TYPE-ERROR limit", "G<A%d>"),
                (ComparedLevels, "ok", "softlist<A%d>"),
                (ComparedLevels + 1, "PARSE-TYPE-ERROR limit", "softlist<A%d>"))) {
            chain = "typedef A0 = int;\n";
            for (int l = 0; l < i[0]; ++l) {
                chain = sprintf("typedef A%d = " + i[2] + ";\n", l + 1, l) + chain;
            }
            assertEq(i[1] + "\nafter 42\n",
                checkSource("typedefs", Decls + chain + sprintf("sub t() { *A%d x; }", i[0])),
                sprintf("typedefs %s %d", i[2], i[0]));
        }
        # the same with few levels
        assertEq("ok\nafter 42\n", checkSource("typedefs",
            Decls + "typedef A = P<int, int>;\ntypedef B = P<A, A>;\ntypedef C = P<B, B>;\nsub t() { *C x; }"));
    }

    testGrowing() {
        foreach list<auto> g in (Growing) {
            list<string> lines = g[1].split("\n");
            string source = "%modern\n" + Decls + lines[0] + "\ntry {\n    " + lines[1] + '
} catch (hash<ExceptionInfo> ex) {
    printf("%s %y %y\n", ex.err, ex.desc =~ /at most (LEVELS levels|COMPARED levels|256)/, ex.desc.size() < 2000);
}
P<int, int> p();
printf("%s\n", p.fullType());
';
            foreach string mode in (ExecModeHarness::ExecModes) {
                assertEq("TYPE-LIMIT-ERROR True True\nobject<P>\n", run(source, mode), g[0] + " " + mode);
            }
        }
        # a chain of classes, each of which uses the next one with a type argument that is twice as long
        foreach list<auto> i in ((("new object", "constructor() { NEXT<P<T, T>> x(); }", "C0<int> x();"),
                ("static method", "static int s() { return NEXT<P<T, T>>::s(); }", "C0<int>::s();"))) {
            string classes = sprintf("class C%d<T> { static int s() { return 1; } }\n", Doublings);
            for (int c = Doublings - 1; c >= 0; --c) {
                classes += sprintf("class C%d<T> { %s }\n", c, replace(i[1], "NEXT", sprintf("C%d", c + 1)));
            }
            string source = "%modern\n" + Decls + classes + "try {\n    " + i[2] + '
    printf("no error\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s %y\n", ex.err, ex.desc =~ /at most (LEVELS levels|COMPARED levels|256)/ && ex.desc.size() < 2000);
}
';
            foreach string mode in (ExecModeHarness::ExecModes) {
                assertEq("TYPE-LIMIT-ERROR True\n", run(source, mode), i[0] + " of a chain of classes " + mode);
            }
        }
    }

    #! returns sources with declarations that double a type argument the given number of times
    private static hash<string, string> doubled(int count) {
        string typedefs = sprintf("typedef T%d = int;\n", count);
        string classes = sprintf("class C%d<T> { public { *T v; } }\n", count);
        string hashdecls = sprintf("hashdecl D%d<T> { *T v; }\n", count);
        string members = sprintf("hashdecl M%d<T> { *T v; }\n", count);
        for (int i = count - 1; i >= 0; --i) {
            typedefs += sprintf("typedef T%d = P<T%d, T%d>;\n", i, i + 1, i + 1);
            classes += sprintf("class C%d<T> inherits C%d<P<T, T>> { }\n", i, i + 1);
            hashdecls += sprintf("hashdecl D%d<T> inherits D%d<P<T, T>> { *int w%d; }\n", i, i + 1, i);
            members += sprintf("hashdecl M%d<T> { *hash<M%d<P<T, T>>> v; }\n", i, i + 1);
        }
        return {
            "typedefs": typedefs + "sub t() { *T0 x; }",
            "inherited classes": classes + "sub t() { *C0<int> x; }",
            "inherited hashdecls": hashdecls + "sub t() { *hash<D0<int>> x; }",
            "members of hashdecls": members + "sub t() { *hash<M0<int>> x; }",
        };
    }

    #! returns the type with the given number of levels
    private static string nested(list<auto> n, int levels) {
        # some forms have two levels
        int each = n[3] ?? 1;
        return strmul(n[1], levels / each) + (levels % each ? "list<int>" : "int") + strmul(n[2], levels / each);
    }

    #! parses the source in a Program, then uses the Program
    private string checkSource(string name, string source) {
        return run('%modern
Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
try {
    p.parse(File::readTextFile(ARGV[0]), "code");
    printf("ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s %s\n", ex.err, ex.desc =~ /at most (LEVELS levels|COMPARED levels|256)/ && ex.desc.size() < 4000 ? "limit" : substr(ex.desc, 0, 500));
}
p.parse("public int sub later(int i) { list<hash<string, int>> l = ({\"a\": i},); return l[0].a + 1; }", "later");
printf("after %d\n", p.callFunction("later", 41));
', NOTHING, source);
    }

    #! runs the script and returns its output; without a mode for scripts that check what the parser accepts
    /** With a mode, the trace must show that code was compiled to native code with JIT execution, that none was with the
        AST and IR interpreters, and that all calls ran on the IR tier with the IR interpreter
    */
    private string run(string script, *string mode, *string data) {
        foreach hash<auto> i in ({"LEVELS": Levels, "COMPARED": ComparedLevels, "TEXTSIZE": TextSize, "NAMESIZE": NameSize}.pairIterator()) {
            script = replace(script, i.key, string(i.value));
        }
        write(tmp + "/script.q", script);
        write(tmp + "/data", data ?? "");
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s %s %s",
            shellQuote(qore_bin), mode ? "--exec-mode=" + mode : "", shellQuote(tmp + "/script.q"),
            shellQuote(tmp + "/data")), NOTHING, mode == "ir" ? IRTraceEnv : NOTHING);
        if (mode && !r.rc) {
            ExecModeHarness::check_native(r, ExecModeHarness::NativeCheck::Jit);
        }
        return r.rc ? sprintf("exit %d: %s", r.rc, r.stderr) : r.stdout;
    }

    private static write(string path, string data) {
        File f();
        f.open2(path, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(data);
    }

    private static string shellQuote(string value) {
        return "'" + replace(value, "'", "'\\''") + "'";
    }
}
