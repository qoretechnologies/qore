# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the AOTHashdeclParentAcrossFiles-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! A hashdecl and its parent can be in objects that are loaded in any order
/** Each source is compiled to an object of its own.  The parent of a hashdecl is found when the objects of a program
    have all been read: the order in which they are linked has no effect, and a parent that no object has, or a cycle
    of parents, ends the load with an error that names the hashdecl.
*/
class AOTHashdeclParentAcrossFilesBase inherits QUnit::Test {
    public {
        const GrandparentSource = "hashdecl G {
    int g = 1;
}
";

        const ParentSource = "hashdecl P inherits G {
    int x = 2;
}
";

        const ChildSource = "hashdecl C inherits P {
    int y = 3;
}

hash<P> sub as_parent() {
    hash<C> c();
    return c;
}

int sub take(hash<P> p) {
    return p.g + p.x;
}

sub main() {
    hash<C> c();
    printf(\"%d %d %d\\n\", c.g, c.x, c.y);
    hash<P> p = c;
    printf(\"%d %d\\n\", p.g, p.x);
    printf(\"%d\\n\", take(c));
    printf(\"%d\\n\", as_parent().x);
    hash<C> l = <C>{\"g\": 10, \"x\": 20, \"y\": 30};
    printf(\"%y\\n\", (map $1.x + 1, (c, l)));
}
";

        #! the output of the program made from the three sources above
        const Expected = "1 2 3\n1 2\n3\n2\n[3, 21]\n";

        #! a parent without a parent, and its child
        const RootParentSource = "hashdecl P {
    int x = 2;
}
";

        const TwoFileChildSource = "hashdecl C inherits P {
    int y = 3;
}

sub main() {
    hash<C> c();
    printf(\"%d %d\\n\", c.x, c.y);
}
";

        #! two parents: a member of the first one has an initializer that is code
        const DefaultParentSource = "class N {
    public {
        static int count = 0;
    }
}

int sub next_number() {
    return ++N::count;
}

hashdecl P {
    int x = next_number();
}

hashdecl R {
    int r = 9;
}
";

        #! their children
        const DefaultChildSource = "hashdecl C inherits P {
    int y = 3;
}

hashdecl D inherits R {
    int d = 1;
}
";

        #! constant default values that hashes of the children are made from
        const DefaultSource = "hashdecl W {
    list<hash<C>> code = ({\"y\": 7},);
    list<hash<D>> plain = ({\"d\": 4},);
}

class S {
    public {
        static list<hash<C>> items = ({\"y\": 8},);
    }
}

sub main() {
    # first, as the initializer of a static variable can run as late as the first read of the variable
    printf(\"%s %d %d\\n\", S::items.fullType(), S::items[0].y, S::items[0].x);
    hash<W> a();
    hash<W> b();
    printf(\"%s %d %d\\n\", a.code.fullType(), a.code[0].y, a.code[0].x);
    printf(\"%s %d %d\\n\", b.code.fullType(), b.code[0].y, b.code[0].x);
    printf(\"%s %d %d\\n\", a.plain.fullType(), a.plain[0].d, a.plain[0].r);
    printf(\"%d\\n\", N::count);
}
";

        #! the output: the initializer runs once for the static variable, and then for each new hash
        const DefaultExpected = "list<hash<C>> 8 1\nlist<hash<C>> 7 2\nlist<hash<C>> 7 3\nlist<hash<D>> 4 9\n3\n";

        #! hashdecls that are complete only when their source is committed: a constant's name and a type of the source
        const LateSource = "const Def = 5;

hashdecl E {
    int e;
    int f = Def;
}

hashdecl Src {
    int v = Def;
    int n = 1;
}

hashdecl SrcType {
    list<hash<E>> es = ({\"e\": 6},);
    int n = 1;
}
";

        #! constant default values that need them; a plain hash is not accepted for a hashdecl type itself, so they are
        #! elements of lists, whose type is converted
        const LateUserSource = "hashdecl LW {
    list<hash<Src>> v = ({\"n\": 2},);
    list<hash<SrcType>> t = ({\"n\": 3},);
}

class LS {
    public {
        static list<hash<Src>> v = ({\"n\": 4},);
        static list<hash<SrcType>> t = ({\"n\": 5},);
    }
}

sub main() {
    hash<LW> w();
    printf(\"%s %d %d\\n\", w.v.fullType(), w.v[0].v, LS::v[0].v);
    printf(\"%s %d %d\\n\", w.t[0].es.fullType(), w.t[0].es[0].e, w.t[0].es[0].f);
    printf(\"%s %d %d\\n\", LS::t[0].es.fullType(), LS::t[0].es[0].e, LS::t[0].es[0].f);
}
";

        const LateExpected = "list<hash<Src>> 5 5\nlist<hash<E>> 6 5\nlist<hash<E>> 6 5\n";

        #! the host program that runs an aggregate made with --link-qo
        const HostSource = "#include <qore/Qore.h>
#include <qore/QoreAOT.h>
#include <stdio.h>

extern \"C\" void init_HASHDECL_PARENT_qo(QoreProgram*);

int main(int, char**) {
    qore_init(QL_GPL, \"UTF-8\", true);
    QoreProgram* pgm = qore_create_program(PO_NEW_STYLE | PO_STRICT_ARGS);
    if (!pgm) {
        qore_cleanup();
        return 1;
    }
    qore_aot_script_begin_batch(pgm);
    init_HASHDECL_PARENT_qo(pgm);
    int rc = qore_aot_script_end_batch(pgm);
    if (!rc) {
        rc = qore_run_callable(pgm, \"main\", NULL);
        const char* err = rc ? qore_last_error(pgm) : NULL;
        if (err) {
            fprintf(stderr, \"%s\\n\", err);
        }
    }
    qore_destroy_program(pgm);
    qore_cleanup();
    return rc;
}
";

        #! the exit status of qcc when the objects given with -L cannot be loaded
        const PreloadFailed = 78;

        #! the start of the error of a program whose objects cannot be loaded
        const BatchError = "qore_aot_script_end_batch: resolveAll failed: ";
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string env;
        string libqore_dir;
        string source_root;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(TestInterpreter::qore_interpreter());
        source_root = realpath(dirname(get_script_path()) + "/../../..");
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s QORE_INCLUDE_DIR=%s", libqore_dir,
            libqore_dir, libqore_dir, source_root + "/include");

        addPartCase(1, "three objects in every order (-O0)", \testOrders(), 0);
        addPartCase(1, "an aggregate with the parents later (-O0)", \testAggregate(), 0);
        addPartCase(1, "two objects in both orders (-O0)", \testTwoObjects(), 0);
        addPartCase(1, "constant default values that need a member of a parent (-O0)", \testParentDefaults(), 0);
        addPartCase(2, "a parent that no object has (-O0)", \testMissingParent(), 0);
        addPartCase(2, "the parent is compiled against its child (-O0)", \testCompileAgainstChild(), 0);
        addPartCase(2, "a source compiled against default values that need it (-O0)", \testSourceDefaults(), 0);
        addPartCase(2, "a compile against a child without its parent (-O0)", \testCompileMissingParent(), 0);
        addPartCase(2, "a parent's name in another namespace (-O0)", \testNamespaces(), 0);
        addPartCase(3, "a cycle of parents in two objects (-O0)", \testCycle(), 0);
        addPartCase(3, "a cycle of parents met by the compile (-O0)", \testCompileCycle(), 0);
        addPartCase(3, "a member that the parent has as well (-O0)", \testShadowedMember(), 0);
        addPartCase(3, "a member that the parent's parent has as well (-O0)", \testShadowedGrandparentMember(), 0);
        addPartCase(3, "a generic child (-O0)", \testGenericChild(), 0);
        addPartCase(3, "the parent's source uses its generic child (-O0)", \testParentUsesGenericChild(), 0);
        addPartCase(4, "three objects in every order (-O3)", \testOrders(), 3);
        addPartCase(4, "an aggregate with the parents later (-O3)", \testAggregate(), 3);
        addPartCase(4, "two objects in both orders (-O3)", \testTwoObjects(), 3);
        addPartCase(4, "constant default values that need a member of a parent (-O3)", \testParentDefaults(), 3);
        addPartCase(5, "a parent that no object has (-O3)", \testMissingParent(), 3);
        addPartCase(5, "the parent is compiled against its child (-O3)", \testCompileAgainstChild(), 3);
        addPartCase(5, "a source compiled against default values that need it (-O3)", \testSourceDefaults(), 3);
        addPartCase(5, "a compile against a child without its parent (-O3)", \testCompileMissingParent(), 3);
        addPartCase(5, "a parent's name in another namespace (-O3)", \testNamespaces(), 3);
        addPartCase(6, "a cycle of parents in two objects (-O3)", \testCycle(), 3);
        addPartCase(6, "a cycle of parents met by the compile (-O3)", \testCompileCycle(), 3);
        addPartCase(6, "a member that the parent has as well (-O3)", \testShadowedMember(), 3);
        addPartCase(6, "a member that the parent's parent has as well (-O3)", \testShadowedGrandparentMember(), 3);
        addPartCase(6, "a generic child (-O3)", \testGenericChild(), 3);
        addPartCase(6, "the parent's source uses its generic child (-O3)", \testParentUsesGenericChild(), 3);

        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! runs a command; its output on stdout, and on stderr apart from the module loader's warnings
    private hash<ExecModeHarness::ModeRunResult> run(string cmd) {
        return ExecModeHarness::run_command(sprintf("%s %s", env, cmd), NOTHING, "QORE_JIT_TIMING=1");
    }

    private write(string path, string body) {
        File f();
        f.open2(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        f.write(body);
        f.close();
    }

    #! writes a source and compiles it to an object with the objects of a directory; returns the result of qcc
    /** @param opt the optimization level
        @param source the path of the source
        @param body the text of the source
        @param object the path of the object
        @param lib_dir the directory with the objects that the source is compiled against, if any
        @param prefix a command that runs qcc, if any
    */
    private hash<ExecModeHarness::ModeRunResult> tryCompile(int opt, string source, string body, string object,
            *string lib_dir, string prefix = "") {
        write(source, body);
        return run(sprintf("%s%s -O%d -c%s -o %s %s", prefix, TestInterpreter::require_qcc_compiler(), opt,
            lib_dir ? " -L " + lib_dir : "", object, source));
    }

    #! as tryCompile(), for a source that compiles
    private compile(int opt, string source, string body, string object, *string lib_dir) {
        hash<ExecModeHarness::ModeRunResult> r = tryCompile(opt, source, body, object, lib_dir);
        assertEq(0, r.rc, basename(source) + " compiles: " + r.out);
        assertTrue(is_file(object), basename(object) + " is made");
    }

    #! links a program from the given objects in the given order and runs it
    private hash<ExecModeHarness::ModeRunResult> linkAndRun(int opt, string dir, list<string> objects) {
        string program = dir + "/app";
        if (is_file(program)) {
            unlink(program);
        }
        hash<ExecModeHarness::ModeRunResult> r = run(sprintf("%s -O%d -o %s %s",
            TestInterpreter::require_qcc_compiler(), opt, program, objects.join(" ")));
        assertEq(0, r.rc, "the objects link: " + r.out);
        assertTrue(is_file(program), "the program is made");
        return run(program);
    }

    #! checks a program that loads and runs
    private checkRuns(string expected, int opt, string dir, list<string> objects) {
        string label = (map basename($1), objects).join(" ");
        hash<ExecModeHarness::ModeRunResult> r = linkAndRun(opt, dir, objects);
        assertEq(0, r.rc, label + ": exit status: " + r.out);
        assertEq(expected, r.stdout, label + ": stdout");
        assertEq("", r.stderr, label + ": stderr");
    }

    #! checks a program whose objects cannot be loaded: no code of it runs
    private hash<ExecModeHarness::ModeRunResult> checkRefused(int opt, string dir, list<string> objects) {
        string label = (map basename($1), objects).join(" ");
        hash<ExecModeHarness::ModeRunResult> r = linkAndRun(opt, dir, objects);
        assertEq(2, r.rc, label + ": exit status: " + r.out);
        assertEq("", r.stdout, label + ": stdout");
        return r;
    }

    #! compiles the three sources; returns the directory of the objects g.qo, p.qo and c.qo
    private string compileThree(int opt, string dir) {
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/g.qr", GrandparentSource, obj + "/g.qo");
        compile(opt, dir + "/p.qr", ParentSource, obj + "/p.qo", obj);
        compile(opt, dir + "/c.qr", ChildSource, obj + "/c.qo", obj);
        return obj;
    }

    #! compiles the parent without a parent and its child; returns the directory of the objects p.qo and c.qo
    private string compileTwo(int opt, string dir) {
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/p.qr", RootParentSource, obj + "/p.qo");
        compile(opt, dir + "/c.qr", TwoFileChildSource, obj + "/c.qo", obj);
        return obj;
    }

    testOrders(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string obj = compileThree(opt, tmp.path);
        foreach string order in (("g p c", "g c p", "p g c", "p c g", "c g p", "c p g")) {
            checkRuns(Expected, opt, tmp.path, map obj + "/" + $1 + ".qo", order.split(" "));
        }
    }

    testAggregate(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = compileThree(opt, dir);
        string objects = (map obj + "/" + $1 + ".qo", ("c", "p", "g")).join(" ");
        hash<ExecModeHarness::ModeRunResult> r = run(sprintf("%s -O%d --link-qo --aggregate-symbol=HASHDECL_PARENT"
            " -o %s/aggregate.qo %s", TestInterpreter::require_qcc_compiler(), opt, dir, objects));
        assertEq(0, r.rc, "the aggregate is made: " + r.out);

        write(dir + "/host.cpp", HostSource);
        string program = dir + "/host";
        r = run(sprintf("%s -std=c++17 -I%s -I%s %s/host.cpp %s %s/aggregate.qo -L%s -Wl,-rpath,%s -lqore -o %s %s",
            ENV.CXX ?? "g++", source_root + "/include", libqore_dir + "/include", dir, objects, dir, libqore_dir,
            libqore_dir, program, targetFlags().join(" ")));
        assertTrue(is_file(program), "the host program links: " + r.out);
        r = run(program);
        assertEq(0, r.rc, "exit status: " + r.out);
        assertEq(Expected, r.stdout, "stdout");
        assertEq("", r.stderr, "stderr");
    }

    #! the compiler flags that what links with libqore needs: its macOS deployment target and its sanitizer
    private list<string> targetFlags() {
        *list<*string> m = (Qore::CFLAGS =~ x/(-mmacosx-version-min=\S+)/);
        return (m ? (m[0],) : ()) + QoreBuildTree::sanitizer_flags(libqore_dir);
    }

    testTwoObjects(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string obj = compileTwo(opt, tmp.path);
        checkRuns("2 3\n", opt, tmp.path, (obj + "/p.qo", obj + "/c.qo"));
        checkRuns("2 3\n", opt, tmp.path, (obj + "/c.qo", obj + "/p.qo"));
    }

    #! a constant default value is converted with the members of the parent, which is in an object that is read later
    testParentDefaults(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/p.qr", DefaultParentSource, obj + "/p.qo");
        compile(opt, dir + "/c.qr", DefaultChildSource, obj + "/c.qo", obj);
        compile(opt, dir + "/w.qr", DefaultSource, obj + "/w.qo", obj);
        foreach string order in (("w c p", "c w p", "w p c", "p c w")) {
            checkRuns(DefaultExpected, opt, dir, map obj + "/" + $1 + ".qo", order.split(" "));
        }
    }

    #! a source is compiled against an object whose constant default values need hashdecls of the source
    testSourceDefaults(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/s.qr", LateSource, obj + "/s.qo");
        compile(opt, dir + "/w.qr", LateUserSource, obj + "/w.qo", obj);
        # w.qo is loaded for this compile when the source is parsed and not committed yet
        unlink(obj + "/s.qo");
        mkdir(dir + "/new");
        compile(opt, dir + "/s.qr", LateSource, dir + "/new/s.qo", obj);
        checkRuns(LateExpected, opt, dir, (obj + "/w.qo", dir + "/new/s.qo"));
    }

    testMissingParent(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string obj = compileThree(opt, tmp.path);
        hash<ExecModeHarness::ModeRunResult> r = checkRefused(opt, tmp.path, (obj + "/c.qo", obj + "/g.qo"));
        assertEq(BatchError + "cannot resolve parent hashdecl '::P' for hashdecl '::C'\n", r.stderr,
            "the error names the hashdecl and its parent");
    }

    #! the parent is in the source that is compiled, and the object of its child is loaded before it
    testCompileAgainstChild(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = compileThree(opt, dir);

        # the directory has the old object of the parent as well, which qcc leaves out
        mkdir(dir + "/new");
        compile(opt, dir + "/p.qr", ParentSource, dir + "/new/p.qo", obj);
        checkRuns(Expected, opt, dir, (obj + "/c.qo", dir + "/new/p.qo", obj + "/g.qo"));

        # the directory has no object of the parent
        unlink(obj + "/p.qo");
        unlink(dir + "/new/p.qo");
        compile(opt, dir + "/p.qr", ParentSource, dir + "/new/p.qo", obj);
        checkRuns(Expected, opt, dir, (obj + "/c.qo", dir + "/new/p.qo", obj + "/g.qo"));
    }

    testCompileMissingParent(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = compileTwo(opt, dir);
        unlink(obj + "/p.qo");
        hash<ExecModeHarness::ModeRunResult> r = tryCompile(opt, dir + "/u.qr", "sub unrelated() {\n}\n",
            dir + "/u.qo", obj);
        assertEq(PreloadFailed, r.rc, "exit status of qcc: " + r.out);
        assertTrue(r.out.find("cannot resolve parent hashdecl '::P' for hashdecl '::C'") != -1,
            "the error names the hashdecl and its parent: " + r.out);
        assertFalse(is_file(dir + "/u.qo"), "no object is made");
    }

    testNamespaces(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = compileTwo(opt, dir);

        # a hashdecl with the parent's name in another namespace is not the parent
        compile(opt, dir + "/other.qr", "namespace N {\n    hashdecl P {\n        int x = 9;\n    }\n}\n",
            dir + "/other.qo");
        foreach list<string> objects in (((dir + "/other.qo", obj + "/c.qo"), (obj + "/c.qo", dir + "/other.qo"))) {
            hash<ExecModeHarness::ModeRunResult> r = checkRefused(opt, dir, objects);
            assertEq(BatchError + "cannot resolve parent hashdecl '::P' for hashdecl '::C'\n", r.stderr,
                "the error names the hashdecl and its parent");
        }

        # a child in a namespace with the name of its parent
        unlink(obj + "/c.qo");
        compile(opt, dir + "/same.qr", "namespace N {
    hashdecl P inherits ::P {
        int z = 4;
    }
}

sub main() {
    hash<N::P> p();
    printf(\"%d %d\\n\", p.x, p.z);
}
", dir + "/same.qo", obj);
        checkRuns("2 4\n", opt, dir, (dir + "/same.qo", obj + "/p.qo"));
        checkRuns("2 4\n", opt, dir, (obj + "/p.qo", dir + "/same.qo"));
    }

    #! two versions of the sources, each without a cycle, whose objects have one together
    testCycle(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        map mkdir(dir + "/" + $1), ("v1", "v2");
        compile(opt, dir + "/v1/b.qr", "hashdecl B {\n    int b = 1;\n}\n", dir + "/v1/b.qo");
        compile(opt, dir + "/v1/a.qr", "hashdecl A inherits B {\n    int a = 2;\n}\n\n"
            "sub main() {\n    printf(\"code runs\\n\");\n}\n", dir + "/v1/a.qo", dir + "/v1");
        compile(opt, dir + "/v2/a.qr", "hashdecl A {\n    int a = 2;\n}\n", dir + "/v2/a.qo");
        compile(opt, dir + "/v2/b.qr", "hashdecl B inherits A {\n    int b = 1;\n}\n", dir + "/v2/b.qo", dir + "/v2");
        foreach list<string> objects in (((dir + "/v1/a.qo", dir + "/v2/b.qo"),
                (dir + "/v2/b.qo", dir + "/v1/a.qo"))) {
            hash<ExecModeHarness::ModeRunResult> r = checkRefused(opt, dir, objects);
            assertTrue(r.stderr.find("circular hashdecl inheritance detected in hashdecl") != -1,
                "the error is the cycle: " + r.stderr);
        }
    }

    #! the source that is compiled closes the cycle with the object of an older version of it
    testCompileCycle(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/a.qr", "hashdecl A {\n    int a = 2;\n}\n", obj + "/a.qo");
        compile(opt, dir + "/b.qr", "hashdecl B inherits A {\n    int b = 1;\n}\n", obj + "/b.qo", obj);
        # a compile that does not end is an error of its own (exit status 137 or 124)
        hash<ExecModeHarness::ModeRunResult> r = tryCompile(opt, dir + "/a.qr",
            "hashdecl A inherits B {\n    int a = 2;\n}\n", dir + "/a.qo", obj, "timeout -s KILL 120 ");
        assertEq(1, r.rc, "exit status of qcc: " + r.out);
        # which of the two is named depends on the order in which they are initialized
        assertTrue(r.out =~ /circular hashdecl inheritance detected in hashdecl '(A|B)'/,
            "the error is the cycle: " + r.out);
        assertFalse(is_file(dir + "/a.qo"), "no object is made");
    }

    #! the parent gets a member of its child after the child was compiled
    testShadowedMember(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = compileTwo(opt, dir);
        mkdir(dir + "/new");
        compile(opt, dir + "/p.qr", "hashdecl P {\n    int x = 2;\n    int y = 5;\n}\n", dir + "/new/p.qo");
        foreach list<string> objects in (((dir + "/new/p.qo", obj + "/c.qo"), (obj + "/c.qo", dir + "/new/p.qo"))) {
            hash<ExecModeHarness::ModeRunResult> r = checkRefused(opt, dir, objects);
            assertTrue(r.stderr.find("hashdecl member 'y' in 'C' shadows member in parent hashdecl 'P'") != -1,
                "the error names the member: " + r.stderr);
        }
    }

    #! the parent in the source that is compiled gets a parent itself, which has a member of the child
    testShadowedGrandparentMember(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = compileTwo(opt, dir);
        unlink(obj + "/p.qo");
        mkdir(dir + "/new");
        string source = "hashdecl G {\n    int y = 5;\n}\n\nhashdecl P inherits G {\n    int x = 2;\n}\n";
        string message = "hashdecl member 'y' in 'C' shadows member in parent hashdecl 'P'";

        # the compile against the child finds it
        hash<ExecModeHarness::ModeRunResult> r = tryCompile(opt, dir + "/p.qr", source, dir + "/new/p.qo", obj);
        assertEq(PreloadFailed, r.rc, "exit status of qcc: " + r.out);
        assertTrue(r.out.find(message) != -1, "the error names the member: " + r.out);
        assertFalse(is_file(dir + "/new/p.qo"), "no object is made");

        # a compile without the child does not know it; the load finds it
        compile(opt, dir + "/p.qr", source, dir + "/new/p.qo");
        foreach list<string> objects in (((dir + "/new/p.qo", obj + "/c.qo"), (obj + "/c.qo", dir + "/new/p.qo"))) {
            r = checkRefused(opt, dir, objects);
            assertTrue(r.stderr.find(message) != -1, "the error names the member: " + r.stderr);
        }

        # another member is no error
        compile(opt, dir + "/p.qr", replace(source, "int y", "int g"), dir + "/new/p.qo", obj);
        checkRuns("2 3\n", opt, dir, (obj + "/c.qo", dir + "/new/p.qo"));
    }

    #! the source of the parent, compiled against the object of its generic child, makes a concrete form of the child
    testParentUsesGenericChild(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/p.qr", RootParentSource, obj + "/p.qo");
        compile(opt, dir + "/h.qr", "hashdecl H<T> inherits P {
    T t;
}
", obj + "/h.qo", obj);
        unlink(obj + "/p.qo");
        compile(opt, dir + "/p.qr", RootParentSource + "
const PC = new hash<H<int>>({\"t\": 5});

int sub take(hash<H<int>> h) {
    return h.x + h.t;
}

sub main() {
    hash<H<int>> h = new hash<H<int>>({\"t\": 1});
    hash<P> p = h;
    printf(\"%d %d %d %d\\n\", h.x, PC.x, take(h), p.x);
}
", dir + "/p.qo", obj);
        checkRuns("2 2 3 2\n", opt, dir, (obj + "/h.qo", dir + "/p.qo"));
        checkRuns("2 2 3 2\n", opt, dir, (dir + "/p.qo", obj + "/h.qo"));
    }

    testGenericChild(int opt) {
        FsUtil::TmpDir tmp("qore-aot-hd-parent-");
        string dir = tmp.path;
        string obj = dir + "/o";
        mkdir(obj);
        compile(opt, dir + "/p.qr", RootParentSource, obj + "/p.qo");
        compile(opt, dir + "/h.qr", "hashdecl H<T> inherits P {
    T t;
}

const HC = new hash<H<int>>({\"t\": 5});

int sub take(hash<H<int>> h) {
    return h.x + h.t;
}

sub main() {
    hash<H<int>> h = new hash<H<int>>({\"t\": 1});
    printf(\"%d %d %d\\n\", h.x, HC.x, take(h));
}
", obj + "/h.qo", obj);
        checkRuns("2 2 3\n", opt, dir, (obj + "/h.qo", obj + "/p.qo"));
        checkRuns("2 2 3\n", opt, dir, (obj + "/p.qo", obj + "/h.qo"));
    }
}
