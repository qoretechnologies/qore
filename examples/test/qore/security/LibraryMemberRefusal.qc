# -*- mode: qore; indent-tabs-mode: nil -*-
# the cases of LibraryMemberRefusal-<part>.qtest: each part test runs the cases of one part (see addPartCase()), so
# that each test takes a short time, and together they run every case

# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Library members that declare functional domains refuse restricted callers by every route (qore#8205)
/** A library module (one that the module search finds in the process-wide module path) is parsed with its own
    options, whatever Program loads it (qore#6874), so a Program restricted from a functional domain can load the
    debugger, language server, REPL and downloader modules; only their members that declare the domain keep it from
    using the domain through them.  Each such member is called by Programs that are restricted from one of its
    domains, by each route that code has to call it:
    - a direct call, through a typed and through an untyped object
    - a call reference, a closure, call_function() and call_function_args() with a call reference
    - call_object_method(), call_object_method_args(), call_static_method(), call_static_method_args(),
      call_function() and call_function_args() with a name, create_object() and create_object_args()
    - the Reflection module's calls of methods (on the restricted code's own objects), functions, constructors and
      their variants; Reflection refuses calls of methods of the host's objects to code with fewer privileges than
      the host
    - an object of a subclass of the restricted code, a method of the subclass that calls the library method of its
      parent class, an abstract method of the restricted code that the library method implements, and the implicit
      and explicit calls of a library constructor by a subclass's constructor
    - the library's own commands that call the member for the caller, on the restricted code's own object

    A member that reaches a domain only for some of its arguments or commands (a session file, the script of a
    debugged program read from a file or standard input, the REPL's \c /cd command) does so through a private member
    that declares the domain: its calls, on the restricted code's own objects, are refused when the private member is
    entered, before the member has done anything (checked after each refused call, with the working directory), with
    the same text for a file or directory that does not exist as for one that does; its other uses (no session file,
    a script given as text) are allowed to callers restricted from the domain.  The debugger gives the source of a
    program that it created from its text, to the commands of its clients and for the stops of its threads, and reads
    the file of another program only for code that may use the file system: a debugger that restricted code creates
    for a program of its own, run to its first statement, gives no source of the program's file, with the same
    refusal for a missing file as for an existing one, and an unrestricted one does.

    Most calls are made on objects that the host creates and gives to the restricted code.  Each call is refused, when
    the restricted code is parsed if the call is bound then, otherwise when it is made, with an error that names the
    member and the refused domain.  The same calls by a Program restricted from another domain only, and by an
    unrestricted one, are allowed and reach the member: they succeed, or fail with the member's own error for the
    arguments of the test.  The calls are made in a child process for each execution mode of the Programs (AST, IR,
    JIT and tiered), in which a Program restricted from all the domains loads the modules first; the child's standard
    input is empty, so the members that read it return at its end.
*/
class LibraryMemberRefusalBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        string qore_bin;
        string libqore_dir;
        string qlib_dir;
        string child;
        #! links to the binary modules that the modules of the cases load
        string binary_dir;

        TmpDir tmp("qore-library-member-refusal-");

        const Modes = ("ast", "ir", "jit", "tiered");
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        qlib_dir = realpath(get_script_dir() + "/../../../../qlib");
        child = get_script_dir() + "/library-member-refusal/refusal-child.q";
        binary_dir = tmp.path + "/binary-modules";
        mkdir(binary_dir);
        linkBinaryModules();

        foreach string mode in (Modes) {
            addPartCase(1, "the capture of the process's output: " + mode, \check(), (mode,));
            addPartCase(2, "the debugger's command lines and the debug adapter: " + mode, \check(), (mode,));
            addPartCase(3, "the control of debugged programs and the debug sessions: " + mode, \check(), (mode,));
            addPartCase(4, "the language server, the REPL and the downloader: " + mode, \check(), (mode,));
        }

        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! links the binary modules that the modules of the part load into the module directory of the child
    private linkBinaryModules() {
        load_module("reflection");
        foreach string mod in (LibraryMemberRefusalCases::modules(part)) {
            load_module(mod);
        }
        foreach hash<auto> m in (get_module_hash().iterator()) {
            if (!m.user && m.filename) {
                symlink(m.filename, binary_dir + "/" + basename(m.filename));
            }
        }
    }

    private static string shellQuote(string str) {
        return "'" + replace(str, "'", "'\\''") + "'";
    }

    #! runs the child for the part in the execution mode and checks the outcome of each call
    check(string mode) {
        string dir = tmp.path + "/" + mode;
        mkdir(dir);
        string result = dir + "/result.txt";
        string err_path = dir + "/child.err";
        int rc;
        backquote(sprintf("env -u QORE_PROVIDER_INDEX_DIR -u QORE_DATA_PROVIDERS QORE_MODULE_DIR_ONLY=1 HOME=%s "
            "LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s QORE_MODULE_DIR=%s %s -b --enable-debug %s %s %d "
            "%s %s </dev/null >%s 2>%s", shellQuote(dir), shellQuote(libqore_dir), shellQuote(libqore_dir),
            shellQuote(libqore_dir), shellQuote(qlib_dir + ":" + binary_dir), shellQuote(qore_bin), shellQuote(child),
            mode, part, shellQuote(result), shellQuote(dir), shellQuote(dir + "/child.out"), shellQuote(err_path)),
            \rc);
        string err = ReadOnlyFile::readTextFile(err_path) ?? "";
        assertEq(0, rc, "the child process ends normally; stderr: " + err.substr(0, 4000));

        hash<string, string> observed;
        hash<string, string> texts = {};
        hash<string, string> paused = {};
        list<string> loaded = ();
        foreach string line in (ReadOnlyFile::readTextFile(result).split("\n")) {
            if (!line.val()) {
                continue;
            }
            list<string> l = line.split("|");
            if (l[0] == "paused") {
                paused{l[1] + "|" + l[2]} = l[3..].join("|");
                continue;
            }
            if (l[0] == "text") {
                texts{l[1] + "|" + l[2] + "|" + l[3]} = l[4..].join("|");
                continue;
            }
            if (l[0] == "load") {
                assertEq("ok", l[2..].join("|"), sprintf("%s: a restricted Program loads %s", mode, l[1]));
                push loaded, l[1];
                continue;
            }
            # the outcome can be the text of a library error, which can contain the separator
            observed{l[0] + "|" + l[1] + "|" + l[2]} = l[3..].join("|");
        }
        assertEq(sort(LibraryMemberRefusalCases::modules(part)), sort(loaded),
            mode + ": a restricted Program loads each module of the part first");

        int count = 0;
        foreach hash<MemberTarget> t in (LibraryMemberRefusalCases::targets(part)) {
            foreach string restriction in (keys LibraryMemberRefusalCases::restrictions(t)) {
                foreach string route in (LibraryMemberRefusalCases::routes(t)) {
                    string key = t.id + "|" + restriction + "|" + route;
                    assertEq(LibraryMemberRefusalCases::expected(t, restriction, route), remove observed{key},
                        sprintf("%s: %s %s %s", mode, t.id, restriction, route));
                    ++count;
                }
            }
        }
        assertEq({}, observed, mode + ": the child made no other calls");

        # a refusal does not tell a missing file or directory from an existing one
        foreach hash<MemberTarget> t in (LibraryMemberRefusalCases::targets(part)) {
            if (!t.twin) {
                continue;
            }
            hash<MemberTarget> twin = (map $1, LibraryMemberRefusalCases::Targets, $1.id == t.twin)[0];
            foreach string restriction in (keys LibraryMemberRefusalCases::restrictions(t)) {
                if (restriction !~ /^no-/ || !LibraryMemberRefusalCases::restrictions(twin){restriction}) {
                    continue;
                }
                foreach string route in (LibraryMemberRefusalCases::routes(t)) {
                    if (!inlist(route, LibraryMemberRefusalCases::routes(twin))) {
                        continue;
                    }
                    string key = t.id + "|" + restriction + "|" + route;
                    assertEq("same", remove texts{key}, sprintf("%s: the refusal text of %s %s %s", mode, t.id,
                        restriction, route));
                }
            }
        }
        # a restricted debugger that debugs a program of its own
        if (part == 3) {
            foreach string pcase in (keys LibraryMemberRefusalCases::PausedCases) {
                foreach string restriction in (keys LibraryMemberRefusalCases::PausedRestrictions) {
                    assertEq(LibraryMemberRefusalCases::expected_paused(pcase, restriction),
                        remove paused{pcase + "|" + restriction}, sprintf("%s: paused %s %s", mode, pcase,
                        restriction));
                    if (restriction =~ /^no-/ && LibraryMemberRefusalCases::PausedTwins{pcase}) {
                        assertEq("same", remove texts{"paused " + pcase + "|" + restriction + "|thread/source"},
                            sprintf("%s: the refusal text of paused %s %s", mode, pcase, restriction));
                    }
                }
            }
        }
        assertEq({}, paused, mode + ": no other paused cases ran");
        assertEq({}, texts, mode + ": no other refusal texts were compared");
        assertGt(0, count);
    }
}
