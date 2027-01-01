# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

#! The cases of the RestSchemaModuleLazyTypes-<n>.qtest tests: each runs one part of them, so that each takes a short
#! time, and together they run every case (see addPartCase())
/** Verifies that every provider module building REST-schema actions builds its options and output types on first use,
    and that they are the types built at load.  Each module is loaded twice, in separate processes: once with
    @ref RestSchemaActions::RestSchemaActionSet::setEagerResponseTypes() "RestSchemaActionSet::setEagerResponseTypes()"
    forcing every type to be built at construction, and once as shipped.  Every action's output type,
    options and other metadata must be identical.

    Part n compares the modules whose index in the sorted list of modules is n - 1 modulo Parts; part 1 also checks
    that every module opts in.
*/
class RestSchemaModuleLazyTypesBase inherits QUnit::Test {
    public {
        #! The number of parts that the modules are compared in
        const Parts = 14;
    }

    private {
        #! The module sources
        string qlib = normalize_dir(get_script_dir() + "/../../../../qlib");

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        #! The modules that change the options of their actions before they register them, so that they build them then
        const OwnOptionModules = ("GoogleDocumentAiDataProvider", "TogetherDataProvider");
    }

    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "every REST-schema module opts in", \optInTest());
        addPartCase(1, "lazy types equal eager ones, part 1", \modulesTest(), 1);
        addPartCase(2, "lazy types equal eager ones, part 2", \modulesTest(), 2);
        addPartCase(3, "lazy types equal eager ones, part 3", \modulesTest(), 3);
        addPartCase(4, "lazy types equal eager ones, part 4", \modulesTest(), 4);
        addPartCase(5, "lazy types equal eager ones, part 5", \modulesTest(), 5);
        addPartCase(6, "lazy types equal eager ones, part 6", \modulesTest(), 6);
        addPartCase(7, "lazy types equal eager ones, part 7", \modulesTest(), 7);
        addPartCase(8, "lazy types equal eager ones, part 8", \modulesTest(), 8);
        addPartCase(9, "lazy types equal eager ones, part 9", \modulesTest(), 9);
        addPartCase(10, "lazy types equal eager ones, part 10", \modulesTest(), 10);
        addPartCase(11, "lazy types equal eager ones, part 11", \modulesTest(), 11);
        addPartCase(12, "lazy types equal eager ones, part 12", \modulesTest(), 12);
        addPartCase(13, "lazy types equal eager ones, part 13", \modulesTest(), 13);
        addPartCase(14, "lazy types equal eager ones, part 14", \modulesTest(), 14);
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Returns the modules in the source tree that build REST-schema action sets or register their actions
    /** @return module name -> whether the module builds an action set without opting in to lazy types
    */
    private hash<string, bool> getModules() {
        hash<string, bool> rv = {};
        Dir top();
        top.chdir(qlib);
        foreach string name in (top.listDirs()) {
            string path = qlib + DirSep + name;
            if (name == "RestSchemaActions" || !is_file(path + DirSep + name + ".qm")) {
                continue;
            }
            Dir dir();
            dir.chdir(path);
            bool builds;
            bool registers;
            bool lazy;
            foreach string file in (dir.listFiles("\\.q[cm]$")) {
                string src = ReadOnlyFile::readTextFile(path + DirSep + file);
                builds = builds || RestSchemaModuleLazyTypesBase::constructsSet(src);
                # a module registering the actions of a set another module builds
                registers = registers || src.find(".getActionInfoList(") >= 0;
                lazy = lazy || src.find("RestSchemaActionSet::LazyTypes") >= 0
                    || (inlist(name, OwnOptionModules) && src.find("RestSchemaActionSet::LazyResponseTypes") >= 0);
            }
            if (builds || registers) {
                rv{name} = builds && !lazy;
            }
        }
        return rv;
    }

    #! Returns @ref True if the source constructs a REST-schema action set
    private static bool constructsSet(string src) {
        foreach string line in (src.split("\n")) {
            if (line =~ /new\s+(RestSchemaActions::)?RestSchemaActionSet\s*\(/) {
                return True;
            }
            # a declaration that constructs one, as opposed to a method returning one
            if (line =~ /^\s+(RestSchemaActions::)?RestSchemaActionSet\s+\w+\s*\(/
                    && line !~ /^\s*(static|private|public)\b/ && line !~ /\)\s*\{\s*$/) {
                return True;
            }
        }
        return False;
    }

    #! Loads the modules in a new process and returns what it writes
    private hash<auto> dump(string mode, list<string> modules) {
        string dir = make_tmp_dir();
        on_exit remove_tree(dir);
        string output = dir + DirSep + mode + ".json";
        string qore = TestInterpreter::qore_interpreter();
        string cmd = sprintf("%s --enable-debug %s %s %s %s 2>&1", qore, get_script_dir() + DirSep + "RestSchemaModuleTypes.q",
            mode, output, modules.join(" "));
        string log = backquote(cmd);
        if (!is_file(output)) {
            throw "TEST-ERROR", sprintf("%s did not write %s: %s", cmd, output, log);
        }
        return parse_json(ReadOnlyFile::readTextFile(output));
    }

    #! Checks that the REST-schema modules are found and that every one building an action set opts in
    optInTest() {
        hash<string, bool> modules = getModules();
        assertGt(20, modules.size(), "the REST-schema modules are found");
        assertEq((), (map $1.key, modules.pairIterator(), $1.value) ?? (),
            "every module building a REST-schema action set opts in to lazy types");
    }

    #! Compares the lazy and eager types of the modules of the given part
    modulesTest(int n) {
        list<string> all = sort(keys getModules());
        list<string> names = map all[$1], xrange(n - 1, all.size(), Parts);
        assertGt(0, names.size(), sprintf("part %d has modules", n));
        hash<auto> eager = dump("eager", names);
        hash<auto> lazy = dump("lazy", names);

        assertEq(keys eager.apps, keys lazy.apps, "the same applications are registered");
        assertGt(0, eager.apps.size(), sprintf("part %d registers applications", n));
        hash<string, int> lazy_actions = {};
        hash<string, int> lazy_options = {};
        # every difference, so that a failure names all of them: app -> action -> part
        hash<string, hash<string, list<string>>> differences = {};
        list<string> errors = ();
        foreach hash<auto> i in (eager.apps.pairIterator()) {
            string app = i.key;
            hash<auto> e = i.value;
            *hash<auto> l = lazy.apps{app};
            if (e.error) {
                push errors, sprintf("%s (eager): %s", app, e.error);
            }
            if (l.error) {
                push errors, sprintf("%s (lazy): %s", app, l.error);
            }
            foreach hash<auto> a in (e.actions.pairIterator()) {
                *hash<auto> la = l.actions{a.key};
                foreach string part in (("metadata", "output_type")) {
                    if (la{part} != a.value{part}) {
                        differences{app}{a.key} += part;
                    }
                }
                foreach string option in (keys (a.value.options + la.options)) {
                    if (la.options{option} != a.value.options{option}) {
                        differences{app}{a.key} += "option " + option;
                    }
                }
            }
            map differences{app}{$1} += "missing when eager", keys (l.actions - keys e.actions);
            foreach hash<auto> a in (l.actions.pairIterator()) {
                if (a.value.registered_lazy && !e.actions{a.key}.registered_lazy) {
                    ++lazy_actions{e.module};
                }
                if (a.value.registered_lazy_options && !e.actions{a.key}.registered_lazy_options) {
                    ++lazy_options{e.module};
                }
                if (a.value.registered_both || a.value.unresolved) {
                    differences{app}{a.key} += "not resolved, or not marked as such";
                }
            }
        }
        assertEq((), errors, "every type is built");
        assertEq({}, differences, "the lazy actions equal the eager ones");
        # a module registering applications registers output types built on first use; a module that builds sets
        # for another one to register is covered by that one
        foreach string mod in (sort(keys (map {$1.module: True}, eager.apps.iterator()))) {
            if (inlist(mod, names)) {
                assertGt(0, lazy_actions{mod} ?? 0, mod + " registers output types built on first use");
                if (!inlist(mod, OwnOptionModules)) {
                    assertGt(0, lazy_options{mod} ?? 0, mod + " registers options built on first use");
                }
            }
        }
    }
}
