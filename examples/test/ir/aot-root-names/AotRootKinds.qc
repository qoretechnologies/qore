# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the AotRootKinds-*.qtest tests: each runs one part of them, so that each takes a short time, and
# together they run every case (see addPartCase())

#! Tests one small program for each kind of declaration that has the name of a builtin one (qore#10145)
/** Each program names its own declaration as \c ::Name or \c N::Name.  It gives the expected output when it is
    interpreted and when it is compiled.
*/
class AotRootKindsBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin;
        *string qcc_bin;
        TmpDir tmp("qore-aot-root-kinds-");

        #! the programs, each with its expected output
        const Programs = {
            "class": {
                "code": 'class Mutex { string who() { return "own"; } }
sub t() { ::Mutex m(); printf("%s\n", m.who()); }
t();',
                "out": "own\n",
            },
            "class_child": {
                "code": 'class Sub inherits ::Queue { string s() { return "sub " + who(); } }
class Queue { string who() { return "own"; } }
sub t() { Sub s(); printf("%s %y\n", s.s(), s instanceof ::Queue); }
t();',
                "out": "sub own True\n",
            },
            "class_const": {
                "code": 'class Queue { public { const C = "own"; static string sv = "sv"; int size = 4711; } }
sub t() { ::Queue q(); printf("%s %s %d\n", ::Queue::C, ::Queue::sv, q.size); }
t();',
                "out": "own sv 4711\n",
            },
            "class_ns": {
                "code": 'namespace N { class Queue { string who() { return "N"; } } }
sub t() { N::Queue q(); printf("%s\n", q.who()); }
t();',
                "out": "N\n",
            },
            "class_static": {
                "code": 'class Mutex { static string who() { return "own"; } }
sub t() { printf("%s\n", ::Mutex::who()); }
t();',
                "out": "own\n",
            },
            "const": {
                "code": 'const M_PIn = "own";
sub t() { printf("%y %y\n", ::M_PIn, Qore::M_PIn.typeCode() == NT_NUMBER); }
t();',
                "out": "\"own\" True\n",
            },
            "enum": {
                "code": 'enum DateUnit { Own = 77, Day = 78 }
sub t() { ::DateUnit e = ::DateUnit::Own; printf("%d %d\n", int(e), int(::DateUnit::Day)); }
t();',
                "out": "77 78\n",
            },
            "enum_ns": {
                "code": 'namespace N { enum DateUnit { Own = 7 } }
sub t() { printf("%d\n", int(N::DateUnit::Own)); }
t();',
                "out": "7\n",
            },
            # a function name without a path is searched for in the Qore namespace first
            "func": {
                "code": 'string sub toupper(string s) { return "own " + s; }
sub t() { printf("%s %s %s\n", ::toupper("a"), toupper("a"), Qore::toupper("a")); }
t();',
                "out": "own a A A\n",
            },
            "func_ns": {
                "code": 'namespace N { string sub toupper(string s) { return "N " + s; } }
sub t() { printf("%s\n", N::toupper("a")); }
t();',
                "out": "N a\n",
            },
            "func_ref": {
                "code": 'string sub toupper(string s) { return "own " + s; }
sub t() { code c = \::toupper(); printf("%s\n", c("a")); }
t();',
                "out": "own a\n",
            },
            # the members of the builtin StatInfo have no initializers, so a new hash has none of its keys
            "hashdecl": {
                "code": 'hashdecl StatInfo { string own = "own"; }
sub t() {
    hash<::StatInfo> h();
    printf("%y\n", h);
    hash<Qore::StatInfo> q();
    printf("%y\n", q.hasKey("inode"));
}
t();',
                "out": "{own: \"own\"}\nFalse\n",
            },
            "hashdecl_child": {
                "code": 'hashdecl H2 inherits ::StatInfo { string more = "m"; }
hashdecl StatInfo { string own = "own"; }
sub t() { hash<H2> h(); printf("%y %y %d\n", h.own, h.more, h.size()); }
t();',
                "out": "\"own\" \"m\" 2\n",
            },
            "hashdecl_ns": {
                "code": 'namespace N { hashdecl StatInfo { string own = "N"; } }
sub t() { hash<N::StatInfo> h(); printf("%y\n", h); }
t();',
                "out": "{own: \"N\"}\n",
            },
            "hashdecl_param": {
                "code": 'hashdecl StatInfo { string own = "own"; }
string sub f(hash<::StatInfo> h) { return h.own; }
printf("%y\n", f(<::StatInfo>{}));',
                "out": "\"own\"\n",
            },
            "typedef": {
                "code": 'typedef UserHash = hash<::StatInfo>;
hashdecl StatInfo { string own = "own"; }
sub t() { UserHash h(); printf("%y\n", h); }
t();',
                "out": "{own: \"own\"}\n",
            },
            # stdout is a builtin constant
            "var": {
                "code": 'our string stdout = "own";
sub t() { printf("%s\n", ::stdout); ::stdout = "new"; printf("%s\n", ::stdout); }
t();',
                "out": "own\nnew\n",
            },
            "var_ns": {
                "code": 'namespace N { our string stdout; }
N::stdout = "N";
sub t() { printf("%s\n", N::stdout); }
t();',
                "out": "N\n",
            },
            # the initializer of a variable with the name of a builtin variable does not change the builtin one, which
            # the name without a path means
            "var_env": {
                "code": 'our hash<auto> ENV = {"own": "own"};
sub t() { printf("%y %y %y\n", ::ENV, ENV.own ?? "builtin", Qore::ENV.own ?? "builtin"); }
t();',
                "out": "{own: \"own\"} \"builtin\" \"builtin\"\n",
            },
            "var_argv": {
                "code": 'our list<auto> ARGV = ("own",);
sub t() { printf("%y %y %y\n", ::ARGV, ARGV[0] ?? "builtin", Qore::ARGV[0] ?? "builtin"); }
t();',
                "out": "[\"own\"] \"builtin\" \"builtin\"\n",
            },
            # a builtin hashdecl with type parameters has the name
            "hashdecl_generic": {
                "code": 'hashdecl KeyValueInfo<V> { string own = "own"; *V v; }
sub t() {
    hash<::KeyValueInfo<int>> h();
    h.v = 3;
    printf("%y %y\n", h.own, h.v);
    printf("%y\n", (new hash<::KeyValueInfo<string>>()).own);
    auto v = {"own": "x", "v": 4};
    printf("%y\n", cast<hash<::KeyValueInfo<int>>>(v).own);
}
t();',
                "out": "\"own\" 3\n\"own\"\n\"x\"\n",
            },
            # own and builtin declarations with one name as type arguments, in one program
            "hashdecl_generic_args": {
                "code": 'hashdecl StatInfo { string own = "own"; }
class Mutex { string name() { return "own Mutex"; } }
hashdecl HoldInfo<V> { string own = "hold"; *V v; }
sub t() {
    hash<::HoldInfo<hash<::StatInfo>>> a();
    a.v = new hash<::StatInfo>();
    hash<::HoldInfo<hash<::Qore::StatInfo>>> b();
    b.v = <::Qore::StatInfo>{"inode": 5};
    printf("%y %y\n", a.v.own, b.v.inode);
    hash<::HoldInfo<::Mutex>> c();
    c.v = new ::Mutex();
    hash<::HoldInfo<::Qore::Thread::Mutex>> d();
    d.v = new ::Qore::Thread::Mutex();
    printf("%y %y\n", c.v.name(), d.v.trylock());
    d.v.unlock();
}
t();',
                "out": "\"own\" 5\n\"own Mutex\" 0\n",
            },
            # the same in the defaults of members, also as arguments of another construction, which are read before the
            # hashdecls of the program, and in a default argument
            "hashdecl_generic_member": {
                "code": 'hashdecl StatInfo { string own = "own"; }
hashdecl HoldInfo<V> { string own = "hold"; *V v; }
class Taker {
    public { hash<::HoldInfo<hash<::Qore::StatInfo>>> got; }
    constructor(hash<::HoldInfo<hash<::Qore::StatInfo>>> h) { got = h; }
}
class OwnTaker {
    public { hash<::StatInfo> got; hash<::HoldInfo<hash<::StatInfo>>> box; }
    constructor(hash<::StatInfo> h, hash<::HoldInfo<hash<::StatInfo>>> b) { got = h; box = b; }
}
class Holder {
    public {
        hash<::HoldInfo<hash<::StatInfo>>> a();
        hash<::HoldInfo<hash<::Qore::StatInfo>>> b();
        hash<::HoldInfo<int>> c({"v": 7});
        hash<::HoldInfo<int>> e = cast<hash<::HoldInfo<int>>>({"own": "cast", "v": 6});
        Taker t(new hash<::HoldInfo<hash<::Qore::StatInfo>>>());
        OwnTaker o(new hash<::StatInfo>(), new hash<::HoldInfo<hash<::StatInfo>>>());
    }
}
sub t(hash<::HoldInfo<int>> d = new hash<::HoldInfo<int>>({"v": 8})) {
    Holder h();
    h.a.v = new hash<::StatInfo>();
    h.b.v = <::Qore::StatInfo>{"inode": 5};
    printf("%y %y %y\n", h.a.own, h.a.v.own, h.b.v.inode);
    printf("%y %y %y\n", h.c.own, h.c.v, d.v);
    h.t.got.v = <::Qore::StatInfo>{"inode": 4};
    printf("%y %y %y %y\n", h.e.own, h.e.v, h.t.got.own, h.t.got.v.inode);
    h.o.box.v = h.o.got;
    printf("%y %y\n", h.o.got.own, h.o.box.v.own);
}
t();',
                "out": "\"hold\" \"own\" 5\n\"hold\" 7 8\n\"cast\" 6 \"hold\" 4\n\"own\" \"own\"\n",
            },
        };

        const ModuleSource = '%modern
module RootKindsMod {
    version = "1.0";
    desc = "declarations with the names of builtin ones";
    author = "Qore";
    url = "http://qore.org";
    license = "MIT";
}
public class Mutex {
    public { static string text = "module static"; }
    static string who() { return "module who"; }
    string name() { return "module Mutex"; }
}
public our hash<auto> ENV;
public class SubMutex inherits ::Mutex {}
public hashdecl DirStatInfo { string own = "module DirStatInfo"; }
public hashdecl SubDirStatInfo inherits ::DirStatInfo { int more = 1; }
public enum DateUnit { Own = 78 }
public hashdecl KeyValueInfo<V> { string own = "module KeyValueInfo"; *V v; }
public typedef DirInfo = hash<::DirStatInfo>;
public namespace RootKindsMod {
    public list<auto> sub get_values() {
        SubMutex m();
        hash<SubDirStatInfo> h();
        DirInfo d();
        hash<::KeyValueInfo<int>> kv();
        ::DateUnit unit = ::DateUnit::Own;
        ::ENV = {"own": "module ENV"};
        return (m.name(), ::Mutex::text, m instanceof ::Mutex, h.own, d.own, kv.own, int(unit), ::Mutex::who(),
            SubMutex::who(), ::ENV.own, ENV.own ?? "builtin", Qore::ENV.own ?? "builtin");
    }
}
';
        const ModuleUserSource = '%modern
%requires RootKindsMod
printf("%y\n", RootKindsMod::get_values());
sub t() {
    ::Mutex m();
    hash<::DirStatInfo> h();
    ::DateUnit unit = ::DateUnit::Own;
    printf("%y %y %y %y\n", m.name(), ::Mutex::text, h.own, int(unit));
    DirInfo d();
    printf("%y %y %y\n", ::Mutex::who(), d.own, ::ENV.own);
}
t();
';
        # ENV without a path is the builtin variable, also in the code of the module: "a user-defined symbol can never
        # shadow a symbol in the Qore namespace when the symbol is used without a namespace path" (step 1 of the search
        # for unqualified symbols in the reference, doxygen/lang/205_namespaces.dox.tmpl)
        const ModuleOutput = '["module Mutex", "module static", True, "module DirStatInfo", "module DirStatInfo", '
            '"module KeyValueInfo", 78, "module who", "module who", "module ENV", "builtin", "builtin"]
"module Mutex" "module static" "module DirStatInfo" 78
"module who" "module DirStatInfo" "module ENV"
';
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        qcc_bin = TestInterpreter::qcc_compiler();

        foreach string program in (keys Programs) {
            addPartCase(1, program + ", interpreted", \checkInterpreted(), (program,));
            addPartCase(1, program + ", compiled with -O0", \checkCompiled(), (program, "-O0"));
            addPartCase(2, program + ", compiled with -O3", \checkCompiled(), (program, "-O3"));
        }
        addPartCase(1, "module, compiled with -O0", \checkModule(), ("-O0",));
        addPartCase(2, "module, compiled with -O3", \checkModule(), ("-O3",));

        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private writeFile(string path, string text) {
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(text);
    }

    private string writeProgram(string program) {
        string path = sprintf("%s/%s.q", tmp.path, program);
        writeFile(path, "%modern\n" + Programs{program}.code + "\n");
        return path;
    }

    private check(string label, string command, string expected) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command);
        assertEq(0, r.rc, sprintf("%s: exit code: %s", label, r.stderr));
        assertEq(expected, r.stdout, label);
    }

    private compile(string label, string command) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command);
        assertEq(0, r.rc, sprintf("%s: compiled: %s", label, r.out));
    }

    checkInterpreted(string program) {
        check(program, sprintf("%s -b --exec-mode=ast %s", qore_bin, writeProgram(program)), Programs{program}.out);
    }

    checkCompiled(string program, string level) {
        if (!qcc_bin) {
            testSkip("qcc is not available");
        }
        string bin = tmp.path + "/" + program;
        compile(program, sprintf("%s %s -o %s %s", qcc_bin, level, bin, writeProgram(program)));
        check(program, bin + " -b", Programs{program}.out);
    }

    #! a compiled module, used by an interpreted and by a compiled program; its source is not in the module directory
    checkModule(string level) {
        if (!qcc_bin) {
            testSkip("qcc is not available");
        }
        string src_dir = tmp.path + "/src";
        string mod_dir = tmp.path + "/mods";
        mkdir(src_dir, 0700);
        mkdir(mod_dir, 0700);
        writeFile(src_dir + "/RootKindsMod.qm", ModuleSource);
        string user = src_dir + "/user.q";
        writeFile(user, ModuleUserSource);
        string env = sprintf("QORE_MODULE_DIR=%s", src_dir);
        check("module source", sprintf("%s %s -b --exec-mode=ast %s", env, qore_bin, user), ModuleOutput);

        compile("module", sprintf("%s %s -m -o %s/RootKindsMod.qmod %s/RootKindsMod.qm", qcc_bin, level, mod_dir,
            src_dir));
        env = sprintf("QORE_MODULE_DIR=%s", mod_dir);
        check("compiled module", sprintf("%s %s -b --exec-mode=ast %s", env, qore_bin, user), ModuleOutput);
        compile("program", sprintf("%s %s %s -o %s/user %s", env, qcc_bin, level, tmp.path, user));
        check("compiled module and program", sprintf("%s %s/user -b", env, tmp.path), ModuleOutput);
    }
}
