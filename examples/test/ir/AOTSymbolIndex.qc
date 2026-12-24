# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

# the cases of the AOTSymbolIndex-<n>.qtest tests: each runs one part of them, so that each takes a short time, and
# together they run every case (see addPartCase()); the whole test took 45 s of CPU time alone in a debug build
# and was killed at the runner's 300 s limit under load

class AOTSymbolIndexBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        string qore_bin;
        string libqore_dir;
        string env;
        string tmp_dir;
        string last_out;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);

        addPartCase(1, "definitions and native symbols", \testDefinitionsAndNativeSymbols());
        addPartCase(1, "symbol hash behavior", \testHashBehavior());
        addPartCase(1, "complex constant value hashing", \testComplexConstantValueHashing());
        addPartCase(1, "symbol index JSON dump", \testDumpIndexJson());
        addPartCase(1, "slot-map dump parses global slot flags", \testDumpInfoGlobalSlotFlags());
        addPartCase(1, "source parse defines in symbol index", \testSourceParseDefines());
        addPartCase(1, "standalone global import resolves at link time", \testStandaloneGlobalImport());
        addPartCase(1, "qo link accepts builtin runtime imports", \testQoLinkBuiltinRuntimeImports());
        addPartCase(1, "standalone deferred global lvalue paths resolve at link time",
            \testStandaloneDeferredGlobalLValuePathImport());
        addPartCase(1, "standalone class type import resolves at link time", \testStandaloneClassTypeImport());
        addPartCase(1, "source symbol manifest defers shadowed loaded classes",
            \testSourceSymbolManifestDefersShadowedLoadedClasses());
        addPartCase(1, "source symbol manifest records exact callable providers",
            \testSourceSymbolManifestRecordsExactCallableProviders());
        addPartCase(1, "source symbol manifest records typedefs and refreshes old caches",
            \testSourceSymbolManifestTypedefs());
        addPartCase(1, "exec-class is a reference and preserves global type contracts in partial parses",
            \testExecClassPreservesGlobalTypeContract());
        addPartCase(1, "source symbol manifest preserves namespaces across scanner edge tokens",
            \testSourceSymbolManifestPreservesNamespacesAcrossListIndexToken());
        addPartCase(1, "source-order cache incrementally refreshes changed providers and consumers",
            \testSourceOrderCacheIncrementalRefresh());
        addPartCase(1, "source order requires static parameter default providers",
            \testSourceOrderRequiresStaticParameterDefaultProvider());
        addPartCase(1, "standalone abstract returns match deferred class types",
            \testStandaloneDeferredAbstractReturnTypes());
        addPartCase(1, "manifest-deferred abstract returns match rooted loaded class types",
            \testManifestDeferredAbstractReturnTypes());
        addPartCase(1, "a deferred constant is not cached as a known NOTHING value",
            \testDeferredParseValueIsNotNothing());
        addPartCase(2, "standalone deferred class overload types stay distinct",
            \testStandaloneDeferredClassOverloadTypes());
        addPartCase(2, "standalone static complex defaults preserve nested object types",
            \testStandaloneStaticComplexDefaultTypeImport());
        addPartCase(2, "sibling object defaults resolve during source preload",
            \testSiblingObjectDefaultPreloadImport());
        addPartCase(2, "resolved constructor defaults retain sibling class imports",
            \testResolvedConstructorDefaultClassImport());
        addPartCase(2, "sibling namespaced object type import resolves at link time",
            \testSiblingNamespacedObjectTypeImport());
        addPartCase(2, "standalone hashdecl type import resolves at link time", \testStandaloneHashdeclTypeImport());
        addPartCase(2, "standalone hashdecl implied constructor resolves at link time",
            \testStandaloneHashdeclImpliedConstructorImport());
        addPartCase(2, "standalone constructor import resolves at link time", \testStandaloneConstructorImport());
        addPartCase(2, "per-file class signatures match a fresh parse", \testPerFileClassSignature());
        addPartCase(2, "linked returns check deferred classes", \testDeferredClassReturn());
        addPartCase(2, "compound types with deferred declarations", \testDeferredCompoundTypes());
        addPartCase(2, "standalone cast import resolves at link time", \testStandaloneCastImport());
        addPartCase(2, "standalone implied constructor import resolves at link time",
            \testStandaloneImpliedConstructorImport());
        addPartCase(2, "standalone static method import resolves at link time", \testStandaloneStaticMethodImport());
        addPartCase(2, "standalone static method call reference resolves at link time",
            \testStandaloneStaticMethodCallReferenceImport());
        addPartCase(2, "standalone static member import resolves at link time", \testStandaloneStaticMemberImport());
        addPartCase(2, "inherited static class members are linkable aliases",
            \testInheritedStaticMemberAliases());
        addPartCase(2, "standalone deferred switch constants resolve at link time",
            \testStandaloneDeferredSwitchConstantImport());
        addPartCase(2, "static member constant initializer resolves at link time",
            \testStaticMemberConstantInitializerImport());
        addPartCase(2, "pending static constant base constructor args stay typed",
            \testPendingStaticConstantBaseConstructorArgs());
        addPartCase(2, "static member variable initializer resolves at link time",
            \testStaticMemberVariableInitializerImport());
        addPartCase(2, "static member object initializer resolves at link time",
            \testStaticMemberObjectInitializerImport());
        addPartCase(2, "reflection class initializer resolves at link time",
            \testReflectionClassInitializerImport());
        addPartCase(2, "standalone namespaced suffix imports resolve at link time",
            \testStandaloneNamespacedSuffixImports());
        addPartCase(2, "standalone function import resolves at link time", \testStandaloneFunctionImport());
        addPartCase(2, "serialized constructor function calls defer during preload",
            \testSerializedConstructorFunctionCallPreload());
        addPartCase(2, "a subset parse resolves providers it is compiling itself",
            \testSubsetParseResolvesItsOwnProviders());
        addPartCase(2, "a parse against shells publishes the whole-group parse's declarations",
            \testShellParseDeclarationsMatchGroupParse());
        addPartCase(2, "an object carries one copy of its AOT metadata",
            \testSingleMetadataBlobPerObject());
        addPartCase(2, "qo link aggregate", \testQoLinkAggregate());
        addPartCase(2, "prelinked call disable switch", \testPrelinkedCallDisableSwitch());

        set_return_value(main());
    }

    #! adds the test case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! runs a command in its default environment; returns its output on stdout and stderr apart from the warnings of
    #! the module loader and the native compilation trace, which are not output of the command
    private string run(string cmd) {
        return ExecModeHarness::run_command(cmd, NOTHING, "QORE_JIT_TIMING=1").out;
    }

    #! runs a program like run() and checks that it succeeds and writes nothing to stderr; returns its output on stdout
    private string runProgram(string cmd, string label) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(cmd, NOTHING, "QORE_JIT_TIMING=1");
        assertEq(0, r.rc, label + ": exit status: " + r.out);
        assertEq("", r.stderr, label + ": stderr");
        return r.stdout;
    }

    #! Returns the command that runs the source-order helper
    /** This is QORE_QCC_SOURCE_ORDER_HELPER if set, else the helper in this checkout run by the interpreter running
        this test; run directly, its \c #! line would run it with the qore found on PATH, which can be another
        version or missing
    */
    private string getSourceOrderCommand() {
        if (*string helper = ENV.QORE_QCC_SOURCE_ORDER_HELPER) {
            return helper;
        }
        return sprintf("%s %s", qore_bin,
            realpath(dirname(get_script_path()) + "/../../../tools/qore-qo-source-order"));
    }

    private write(string path, string body) {
        File f();
        f.open2(path, O_WRONLY | O_CREAT | O_TRUNC);
        f.write(body);
    }

    #! The object an `--output-dir` compile emitted for \a source_stem.
    /** With several sources the name is the source's full path, mangled; with
        one it is the source's basename.  A fixture cannot predict either, so it
        recognises the tail of both. */
    private *string batchObject(string dir, string source_stem) {
        string mangled = replace(source_stem, "-", "_");
        Dir d();
        d.chdir(dir);
        foreach string entry in (d.listFiles()) {
            if (regex(entry, sprintf("(^|_)%s(_qc)?\\.qo$", mangled))
                    || entry == source_stem + ".qo") {
                return dir + DirSep + entry;
            }
        }
        return NOTHING;
    }

    private TmpDir initDirs() {
        TmpDir tmp("qore-aot-symbol-index-");
        tmp_dir = tmp.path;
        string module_dir = libqore_dir + "/modules/reflection";
        if (ENV.QORE_MODULE_DIR) {
            module_dir += ":" + ENV.QORE_MODULE_DIR;
        }
        env = sprintf("LD_LIBRARY_PATH=%s QORE_LIBDIR=%s QORE_MODULE_DIR=%s",
            libqore_dir, libqore_dir, module_dir);
        return tmp;
    }

    private string compileAndDump(string name, string body) {
        string src = tmp_dir + "/" + name + ".qc";
        string out = tmp_dir + "/" + name + ".qo";
        write(src, "%new-style\n" + body);

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string compile_out = run(sprintf("%s %s -c --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, out, src));
        assertTrue(is_file(out), "compiled " + name + ": " + compile_out);
        last_out = out;

        string dump = run(sprintf("%s %s --dump-info --dump-symbols %s", env, qcc_bin, out));
        assertTrue(dump.find("symbol index: version=") != -1,
            "dump includes symbol-index summary: " + dump);
        return dump;
    }

    private string findSymbolLine(string dump, string kind, string path) {
        foreach string raw_line in (dump.split("\n")) {
            string line = trim(raw_line);
            if (line.startsWith(kind) && line.find(path) != -1) {
                return line;
            }
        }
        assertTrue(False, sprintf("missing %s symbol %s in dump:\n%s", kind, path, dump));
        return "";
    }

    private string attr(string line, string name) {
        string key = name + "=";
        int pos = line.find(key);
        assertTrue(pos != -1, "missing " + name + " in symbol line: " + line);
        pos += key.size();
        int end = line.find(" ", pos);
        return end == -1 ? line.substr(pos) : line.substr(pos, end - pos);
    }

    testDefinitionsAndNativeSymbols() {
        TmpDir tmp = initDirs();
        string dump = compileAndDump("defs",
            "class A {\n"
            "    public { const C = 1; }\n"
            "    int f(string s) { return s.size(); }\n"
            "}\n");

        findSymbolLine(dump, "class", "A");
        string const_line = findSymbolLine(dump, "constant", "A::C");
        assertTrue(attr(const_line, "value").size() > 0,
            "class constant has a value hash: " + const_line);

        string method_line = findSymbolLine(dump, "method", "A::f(string)");
        assertTrue(attr(method_line, "sig").size() > 0,
            "method has a signature hash: " + method_line);
        assertTrue(attr(method_line, "native").size() > 0,
            "method has an associated native symbol: " + method_line);
        assertTrue(dump.find("AOT native symbols:") != -1,
            "native symbol table is printed: " + dump);
    }

    testHashBehavior() {
        TmpDir tmp = initDirs();
        string dump1 = compileAndDump("body1",
            "class A {\n"
            "    public { const C = 1; }\n"
            "    int f(string s) { return s.size(); }\n"
            "}\n");
        string dump2 = compileAndDump("body2",
            "class A {\n"
            "    public { const C = 2; }\n"
            "    int f(string s) { return s.size() + 1; }\n"
            "}\n");
        string dump3 = compileAndDump("sig",
            "class A {\n"
            "    public { const C = 1; }\n"
            "    int f(int s) { return s + 1; }\n"
            "}\n");

        string method1 = findSymbolLine(dump1, "method", "A::f(string)");
        string method2 = findSymbolLine(dump2, "method", "A::f(string)");
        assertEq(attr(method1, "sig"), attr(method2, "sig"),
            "body-only edits do not change the method signature hash");
        assertEq(attr(method1, "decl"), attr(method2, "decl"),
            "body-only edits do not change the method declaration hash");

        string method3 = findSymbolLine(dump3, "method", "A::f(int)");
        assertTrue(attr(method1, "sig") != attr(method3, "sig"),
            "signature edits change the method signature hash");
        assertTrue(attr(method1, "decl") != attr(method3, "decl"),
            "signature edits change the method declaration hash");

        string const1 = findSymbolLine(dump1, "constant", "A::C");
        string const2 = findSymbolLine(dump2, "constant", "A::C");
        assertTrue(attr(const1, "value") != attr(const2, "value"),
            "folded constant edits change the value hash");
    }

    testComplexConstantValueHashing() {
        TmpDir tmp = initDirs();
        string dump = compileAndDump("fields",
            "%requires DataProvider\n"
            "class T {\n"
            "    public {\n"
            "        const Fields = {\n"
            "            \"records_affected\": {\n"
            "                \"type\": IntType,\n"
            "                \"desc\": \"count\",\n"
            "            },\n"
            "        };\n"
            "    }\n"
            "}\n");

        string fields = findSymbolLine(dump, "constant", "T::Fields");
        assertTrue(attr(fields, "value").startsWith("not-foldable:"),
            "complex metadata constants are marked conservatively: " + fields);
    }

    testDumpIndexJson() {
        TmpDir tmp = initDirs();
        compileAndDump("json",
            "class JsonDumpTest {\n"
            "    public { const C = 7; }\n"
            "    int f() { return C; }\n"
            "}\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string json = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, last_out));
        assertTrue(json.find("\"format\": 1") != -1,
            "JSON dump includes format version: " + json);
        assertTrue(json.find("\"provides\"") != -1,
            "JSON dump includes provides records: " + json);
        assertTrue(json.find("\"requires\"") != -1,
            "JSON dump includes requires records: " + json);
        assertTrue(json.find("JsonDumpTest::C") != -1,
            "JSON dump includes constant path: " + json);
        assertTrue(json.find("\"native_body_hash\": \"xxh64:") != -1,
            "JSON dump includes native body hash: " + json);
    }

    testDumpInfoGlobalSlotFlags() {
        TmpDir tmp = initDirs();
        string dump = compileAndDump("global-slots",
            "our string AOTDumpInfoGlobalSlot = \"ok\";\n"
            "string sub readAOTDumpInfoGlobalSlot() { return AOTDumpInfoGlobalSlot; }\n");
        assertTrue(dump.find("globals=1") != -1,
            "dump summary includes the global slot: " + dump);
        assertTrue(dump.find("malformed=0") != -1,
            "dump parser handles GLOBAL_SLOT_FLAGS records: " + dump);
    }

    testSourceParseDefines() {
        TmpDir tmp = initDirs();
        compileAndDump("source-defines",
            "%define AOTSourceMacro\n"
            "%define AOTSourceMacroNumber 42\n"
            "%define AOTSourceMacroString \"macro value\"\n"
            "class SourceDefineIndexTest {\n"
            "    int f() { return 1; }\n"
            "}\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string json = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, last_out));
        assertTrue(json.find("\"source_parse_defines\"") != -1,
            "JSON dump includes source parse defines: " + json);
        assertTrue(json.find("AOTSourceMacro") != -1,
            "JSON dump includes bare source parse define: " + json);
        assertTrue(json.find("AOTSourceMacroNumber=42") != -1,
            "JSON dump includes numeric source parse define: " + json);
        assertTrue(json.find("AOTSourceMacroString=\\\"macro value\\\"") != -1,
            "JSON dump includes quoted string source parse define: " + json);
        assertTrue(json.find("\"key\": \"source_parse_define\"") != -1,
            "raw context includes source_parse_define entries: " + json);

        string qo_dir = tmp_dir + "/qo";
        mkdir(qo_dir);
        string provider_src = tmp_dir + "/provider.qc";
        string consumer_src = tmp_dir + "/consumer.qc";
        write(provider_src,
            "%new-style\n"
            "%define AOTBatchShared\n"
            "class AOTBatchDefineProvider { int f() { return 1; } }\n");
        write(consumer_src,
            "%new-style\n"
            "class AOTBatchDefineConsumer { int f() { return 2; } }\n");

        string compile_out = run(sprintf("%s %s -c --output-dir=%s %s %s",
            env, qcc_bin, qo_dir, provider_src, consumer_src));
        assertTrue(compile_out.find("script-context .qo") != -1,
            "batch compile emitted script objects: " + compile_out);

        string provider_qo;
        string consumer_qo;
        foreach string raw_line in (compile_out.split("\n")) {
            int pos = raw_line.find(qo_dir);
            if (pos == -1) {
                continue;
            }
            string path = raw_line.substr(pos);
            if (raw_line.find("provider_qc.qo") != -1) {
                provider_qo = path;
            } else if (raw_line.find("consumer_qc.qo") != -1) {
                consumer_qo = path;
            }
        }
        assertTrue(is_file(provider_qo), "batch compile emitted provider .qo: " + compile_out);
        assertTrue(is_file(consumer_qo), "batch compile emitted consumer .qo: " + compile_out);

        string provider_json = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, provider_qo));
        string consumer_json = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(provider_json.find("AOTBatchShared") != -1,
            "provider object exports its source parse define: " + provider_json);
        assertTrue(consumer_json.find("AOTBatchShared") == -1,
            "consumer object does not claim sibling source parse define: " + consumer_json);
    }

    #! A parse of several sources must not defer to sources it is compiling itself.
    /** The source-symbol manifest names which source of the build group provides
        each symbol, and a parse that resolves against `-L` shells defers every
        symbol the manifest attributes to a source other than the consumer's own.
        That rule was written for a parse of ONE source, where "not the consumer"
        and "not in this parse" are the same thing.  A parse over PART of a group
        compiles several sources at once, and there they are not: a provider in
        the same parse was deferred to a placeholder, so a member's
        `cast<hash<X>>` produced a value with the element type erased while the
        member that declares X got the real type — and a call between the two
        found no matching variant:

            RUNTIME-OVERLOAD-ERROR: no variant matching
              'Provider::describe(hash<string, hash<auto>>)' can be found

        The fixture is that shape: `field` declares the hashdecl and the method,
        `user` builds the value through a cast, and `field` folds a constant that
        passes one to the other.  Both are compiled in one subset parse, with a
        third group member preloaded so the manifest is armed at all.
    */
    testSubsetParseResolvesItsOwnProviders() {
        TmpDir tmp = initDirs();
        string group_dir = tmp_dir + "/qo-subset-group";
        string preload_dir = tmp_dir + "/qo-subset-preload";
        string subset_dir = tmp_dir + "/qo-subset-out";
        string single_dir = tmp_dir + "/qo-subset-single";
        mkdir(group_dir);
        mkdir(preload_dir);
        mkdir(subset_dir);
        mkdir(single_dir);

        string field_src = tmp_dir + "/subset-field.qc";
        string user_src = tmp_dir + "/subset-user.qc";
        string other_src = tmp_dir + "/subset-other.qc";
        string outside_src = tmp_dir + "/subset-outside.qc";
        string manifest = tmp_dir + "/subset-symbols.manifest";

        # The hashdecl, the signature written against it, and the fold that
        # brings the two together all live in one source -- as they do in the
        # tree this was found on.
        write(field_src,
            "%new-style\n"
            "hashdecl AOTSubsetField {\n"
            "    string name;\n"
            "}\n"
            "class AOTSubsetProvider {\n"
            "    static string describe(hash<string, hash<AOTSubsetField>> fields) {\n"
            "        return (keys fields)[0];\n"
            "    }\n"
            "    public {\n"
            "        const BaseFields = {\n"
            "            \"a\": <AOTSubsetField>{\"name\": \"a\"},\n"
            "        };\n"
            "        const Described = AOTSubsetProvider::describe(AOTSubsetUser::Fields);\n"
            "    }\n"
            "}\n");
        # The value is built in a DIFFERENT source of the same parse, through a
        # cast that needs the real hashdecl to keep its element type.
        write(user_src,
            "%new-style\n"
            "class AOTSubsetUser {\n"
            "    public {\n"
            "        const Fields = AOTSubsetProvider::BaseFields + {\n"
            "            \"b\": <AOTSubsetField>{\"name\": \"b\"},\n"
            "        };\n"
            "    }\n"
            "}\n");
        # A third member, so the subset has something to preload and the parse is
        # a sibling parse at all: with an empty `-L` the manifest is not armed
        # and nothing is ever deferred.
        write(other_src,
            "%new-style\n"
            "class AOTSubsetOther {\n"
            "    static string label() { return \"other\"; }\n"
            "}\n");
        # Names the hashdecl only as a type, which is what a source compiled
        # away from its provider can do.
        write(outside_src,
            "%new-style\n"
            "class AOTSubsetOutside {\n"
            "    static string use(hash<AOTSubsetField> f) { return f.name; }\n"
            "}\n");
        write(manifest,
            "format=1\n"
            "hashdecl\tAOTSubsetField\t" + field_src + "\n"
            "class\tAOTSubsetProvider\t" + field_src + "\n"
            "class\tAOTSubsetUser\t" + user_src + "\n"
            "class\tAOTSubsetOther\t" + other_src + "\n"
            "class\tAOTSubsetOutside\t" + outside_src + "\n");

        # The group's own parse: no shells, nothing deferred.  This is the
        # baseline the subset parse has to reproduce.
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string group_out = run(sprintf(
            "%s %s -c --output-dir=%s --source-symbol-manifest=%s --parse-option=PO_MODERN %s %s %s %s",
            env, qcc_bin, group_dir, manifest, field_src, user_src, other_src, outside_src));
        # `--output-dir` names each object after the full path of its source, so
        # the fixture asks for them by source rather than by basename.
        assertTrue(exists batchObject(group_dir, "subset-field"),
            "the group's own parse compiles the fixture: " + group_out);

        string other_qo = batchObject(group_dir, "subset-other") ?? "";
        assertTrue(other_qo != "", "the group's parse emitted the member to preload: " + group_out);
        copy_file(other_qo, preload_dir + DirSep + basename(other_qo));

        # The subset: two of the three sources, the third preloaded.
        string subset_out = run(sprintf(
            "%s %s -c --output-dir=%s -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN %s %s",
            env, qcc_bin, subset_dir, preload_dir, manifest, field_src, user_src));
        assertEq(-1, subset_out.find("RUNTIME-OVERLOAD-ERROR"),
            "a provider inside the parse is resolved, not deferred to a placeholder: " + subset_out);
        assertTrue(exists batchObject(subset_dir, "subset-field"),
            "the subset parse emits the source that folds the call: " + subset_out);
        assertTrue(exists batchObject(subset_dir, "subset-user"),
            "and the source that builds the value: " + subset_out);

        # The boundary: a provider that is NOT in the parse is still deferred,
        # which is what lets a single source compile against its group at all.
        # Widening the suppression to every manifest symbol would bind this one
        # to whatever the shells happen to carry instead of recording an import.
        string single_out = run(sprintf(
            "%s %s -c --output-dir=%s -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN %s",
            env, qcc_bin, single_dir, preload_dir, manifest, outside_src));
        *string single_qo = batchObject(single_dir, "subset-outside");
        assertTrue(exists single_qo,
            "a source whose provider is outside the parse still compiles: " + single_out);
        string single_index = run(sprintf("%s %s --dump-index-json %s",
            env, qcc_bin, single_qo));
        assertTrue(single_index.find("AOTSubsetField") != -1,
            "and still records the deferred hashdecl provider: " + single_index);
    }

    #! A `.qo` carries its metadata once, however its length falls
    /** The blob is reachable both through its metadata symbol and by scanning the file, and the two were
        admitted as different blobs whenever the symbol's size -- the storage the emitter reserved, rounded up
        for alignment -- exceeded the length recorded in the blob's own header.  Every row of the object's
        compile contract was then emitted twice, so an object's contract depended on the parity of its
        metadata length rather than on its declarations.
    */
    testSingleMetadataBlobPerObject() {
        TmpDir tmp = initDirs();
        int blobs = 0;
        # The length that used to decide this is not something a fixture can aim at, so vary the source until
        # both parities have certainly been produced.
        for (int i = 0; i < 6; ++i) {
            string dump = compileAndDump("blobcount" + i,
                sprintf("class MetaBlobCount%d {\n"
                    "    public { const Pad = \"%s\"; }\n"
                    "    int f() { return %d; }\n"
                    "}\n", i, strmul("x", i), i));
            int found = 0;
            foreach string line in (dump.split("\n")) {
                if (trim(line).startsWith("AOT metadata #")) {
                    ++found;
                }
            }
            assertEq(1, found, sprintf("object %d reports exactly one AOT metadata blob: %s", i, dump));
            blobs += found;
        }
        assertEq(6, blobs, "every fixture object was inspected");
    }

    #! The two compile modes must publish the same declarations for the same source
    /** A whole-group parse and a `qcc -c -L` parse against preloaded shells are both production paths for the
        same source, and the compile contract is compared whole to decide whether consumers are stale.  Any
        field of it that depends on which mode compiled the source therefore rebuilds the whole closure of an
        edit for a difference that changes no declaration.

        Each constant here exercises a distinct way that used to happen: `Forced` takes its declared type from
        its evaluated value, so it needs the shell to supply the value the provider computed; the inherited
        `Keys` is a list of short strings, whose value hash used to depend on whether the strings were stored
        inline or on the heap; and the inherited `CallOpt` holds a call reference, whose type name does not
        read back as itself.
    */
    testShellParseDeclarationsMatchGroupParse() {
        TmpDir tmp = initDirs();
        string group_dir = tmp_dir + "/qo-mode-group";
        string preload_dir = tmp_dir + "/qo-mode-preload";
        string shell_dir = tmp_dir + "/qo-mode-shell";
        mkdir(group_dir);
        mkdir(preload_dir);
        mkdir(shell_dir);

        string provider_src = tmp_dir + "/mode-provider.qc";
        string consumer_src = tmp_dir + "/mode-consumer.qc";
        string other_src = tmp_dir + "/mode-other.qc";
        string manifest = tmp_dir + "/mode-symbols.manifest";

        write(provider_src,
            "%new-style\n"
            "public namespace ModeNs {\n"
            "    public hashdecl ModeField {\n"
            "        string name;\n"
            "        bool req = False;\n"
            "    }\n"
            "    public class ModeProvider {\n"
            "        private { const CallOpt = {\"cb\": \\ModeProvider::helper()}; }\n"
            "        public {\n"
            "            const Base = {\"a\": <ModeField>{\"name\": \"a\"}};\n"
            "            const Keys = (\"name\", \"id\", \"version\");\n"
            "        }\n"
            "        static int helper() { return 1; }\n"
            "    }\n"
            "}\n");
        write(consumer_src,
            "%new-style\n"
            "public namespace ModeNs {\n"
            "    public class ModeUser inherits ModeProvider {\n"
            "        public {\n"
            "            const Derived = ModeProvider::Base + {\"b\": <ModeField>{\"name\": \"b\"}};\n"
            "            const Forced = ModeUser::Derived.b.name;\n"
            "        }\n"
            "    }\n"
            "}\n");
        # A third member, so the shell parse has something to preload: with an empty `-L` the manifest is
        # never armed and nothing is deferred.
        write(other_src,
            "%new-style\n"
            "class ModeOther {\n"
            "    static string label() { return \"other\"; }\n"
            "}\n");
        write(manifest,
            "format=1\n"
            "hashdecl\tModeNs::ModeField\t" + provider_src + "\n"
            "class\tModeNs::ModeProvider\t" + provider_src + "\n"
            "class\tModeNs::ModeUser\t" + consumer_src + "\n"
            "class\tModeOther\t" + other_src + "\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string group_out = run(sprintf(
            "%s %s -c --output-dir=%s --depfile-dir=%s --batch-build-sidecars "
            "--source-symbol-manifest=%s --parse-option=PO_MODERN %s %s %s",
            env, qcc_bin, group_dir, group_dir, manifest,
            provider_src, consumer_src, other_src));
        *string group_qo = batchObject(group_dir, "mode-consumer");
        assertTrue(exists group_qo, "the whole-group parse compiles the fixture: " + group_out);

        foreach string stem in (("mode-provider", "mode-other")) {
            string qo = batchObject(group_dir, stem) ?? "";
            assertTrue(qo != "", "the group's parse emitted " + stem + ": " + group_out);
            copy_file(qo, preload_dir + DirSep + basename(qo));
        }

        string shell_out = run(sprintf(
            "%s %s -c --output-dir=%s --depfile-dir=%s --batch-build-sidecars -L %s "
            "--source-symbol-manifest=%s --parse-option=PO_MODERN %s",
            env, qcc_bin, shell_dir, shell_dir, preload_dir, manifest, consumer_src));
        *string shell_qo = batchObject(shell_dir, "mode-consumer");
        assertTrue(exists shell_qo,
            "the same source compiles against preloaded shells: " + shell_out);

        string group_contract = ReadOnlyFile::readTextFile(group_qo + ".compile-contract.stamp");
        string shell_contract = ReadOnlyFile::readTextFile(shell_qo + ".compile-contract.stamp");
        assertTrue(group_contract.find("ModeNs::ModeUser::Forced") != -1,
            "the contract names the constant whose type comes from its value: " + group_contract);
        assertTrue(group_contract.find("ModeNs::ModeUser::Keys") != -1,
            "and the inherited literal constant: " + group_contract);
        assertEq(group_contract, shell_contract,
            "both compile modes publish the same compile contract");
    }

    testQoLinkAggregate() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo";
        mkdir(qo_dir);
        string lib_src = tmp_dir + "/lib.qc";
        string main_src = tmp_dir + "/main.qc";
        string agg = tmp_dir + "/agg.qo";

        write(lib_src,
            "%new-style\n"
            "class LinkQoLib {\n"
            "    static int add(int a, int b) { return a + b; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "class LinkQoMain {\n"
            "    int run() { return LinkQoLib::add(1, 2); }\n"
            "}\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string compile_out = run(sprintf("%s %s -c --output-dir=%s %s %s",
            env, qcc_bin, qo_dir, lib_src, main_src));
        assertTrue(compile_out.find("script-context .qo") != -1,
            "batch compile emitted script objects: " + compile_out);

        string link_out = run(sprintf("%s %s --link-qo -o %s --aggregate-symbol=LINK_QO_TEST %s/*.qo",
            env, qcc_bin, agg, qo_dir));
        assertTrue(is_file(agg), "qo-link aggregate was created: " + link_out);
        assertTrue(is_file(agg + ".qolink.json"), "qo-link map was created: " + link_out);

        string main_qo;
        foreach string raw_line in (compile_out.split("\n")) {
            int pos = raw_line.find(qo_dir);
            if (pos != -1 && raw_line.find("main_qc.qo") != -1) {
                main_qo = raw_line.substr(pos);
            }
        }
        assertTrue(is_file(main_qo), "batch compile emitted main.qo: " + compile_out);
        string main_dump = run(sprintf("%s %s --dump-info --dump-symbols %s", env, qcc_bin, main_qo));
        assertTrue(main_dump.find("call relocations: version=1") != -1,
            "main object dump includes call relocations: " + main_dump);
        assertTrue(main_dump.find("LinkQoLib::add(int,int)") != -1,
            "main object call relocations include static call target: " + main_dump);

        string main_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, main_qo));
        assertTrue(main_index.find("\"call_relocations\"") != -1,
            "index JSON includes call relocation records: " + main_index);
        assertTrue(main_index.find("\"requires\"") != -1,
            "index JSON includes requires records: " + main_index);
        assertTrue(main_index.find("\"flags\": 2") != -1,
            "call-derived import is marked optional: " + main_index);
        assertTrue(main_index.find("\"consumer_source_file\"") != -1,
            "call-derived import records its consumer source: " + main_index);
        assertTrue(main_index.find("\"target_kind\": \"static_method\"") != -1,
            "index JSON includes call relocation target kind: " + main_index);
        assertTrue(main_index.find("\"fallback_descriptor\"") != -1,
            "index JSON includes call relocation fallback descriptor: " + main_index);

        string dump = run(sprintf("%s %s --dump-info --dump-symbols %s", env, qcc_bin, agg));
        assertTrue(dump.find("init_LINK_QO_TEST_qo") != -1,
            "aggregate exports the requested init symbol: " + dump);
        assertTrue(dump.find("_script_register") != -1,
            "aggregate references input register symbols: " + dump);

        string link_map = File::readTextFile(agg + ".qolink.json");
        assertTrue(link_map.find("\"format\": 1") != -1,
            "link map includes format version: " + link_map);
        assertTrue(link_map.find("\"aggregate_symbol\": \"LINK_QO_TEST\"") != -1,
            "link map includes aggregate symbol: " + link_map);
        assertTrue(link_map.find("LinkQoLib::add(int,int)") != -1,
            "link map includes provided Qore method: " + link_map);
        assertTrue(link_map.find("\"resolved_call_relocations\"") != -1,
            "link map includes resolved call relocations: " + link_map);
        assertTrue(link_map.find("\"call_relocation_summary\"") != -1,
            "link map includes call relocation summary: " + link_map);
        assertTrue(link_map.find("\"resolution\": \"resolved\"") != -1,
            "link map includes call relocation resolution: " + link_map);
        assertTrue(link_map.find("\"reason\": \"resolved\"") != -1,
            "link map includes call relocation reason: " + link_map);
        assertTrue(link_map.find("\"fallback_descriptor\"") != -1,
            "link map includes fallback descriptor metadata: " + link_map);
        assertTrue(link_map.find("\"target_kind\": \"static_method\"") != -1,
            "link map resolves the static method call relocation: " + link_map);
        assertTrue(link_map.find("\"path_scope\": \"external_namespace\"") != -1,
            "link map classifies call relocation path scope: " + link_map);
        assertTrue(link_map.find("\"dependency_class\": \"qore_api\"") != -1,
            "link map records provider dependency class: " + link_map);
        assertTrue(link_map.find("\"provider_kind\": \"static_method\"") != -1,
            "link map records provider kind: " + link_map);
        assertTrue(link_map.find("\"provider_source\"") != -1,
            "link map records provider source: " + link_map);
        assertTrue(link_map.find("\"unresolved_imports\": []") != -1,
            "link map has no unresolved imports: " + link_map);
        assertTrue(link_map.find("\"ambiguous_imports\": []") != -1,
            "link map has no ambiguous imports: " + link_map);
        assertTrue(link_map.find("\"hash_mismatches\": []") != -1,
            "link map has no hash mismatches: " + link_map);

        # the link map must record the logical LLVM IR identifier of each
        # input's registration entry point, never the object-file spelling:
        # compileScriptRegisterAggregate() emits these as IR symbol names and
        # the target mangler decorates them again (Mach-O prepends `_`), so a
        # decorated name here yields an unresolvable `__qore..._script_register`
        # reference in the aggregate
        *list<string> register_symbols = (link_map =~ x/"register_symbol": "([^"]+)"/g);
        assertEq(2, register_symbols.size(),
            "link map records one register symbol per input: " + link_map);
        foreach string sym in (register_symbols) {
            assertTrue(sym =~ /^qore[A-Za-z0-9_]*_script_register$/,
                sprintf("link map register symbol %y is an undecorated logical identifier", sym));
        }
    }

    testStandaloneGlobalImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-global";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-provider.qo";
        string app = tmp_dir + "/global-import-app";

        write(consumer_src,
            "%new-style\n"
            "string sub aot_global_link_message() {\n"
            "    if (Qorus) {\n"
            "        return Qorus.getMessage();\n"
            "    }\n"
            "    return \"missing\";\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTLinkedGlobalProvider {\n"
            "    string getMessage() { return \"linked\"; }\n"
            "}\n"
            "our AOTLinkedGlobalProvider Qorus;\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    Qorus = new AOTLinkedGlobalProvider();\n"
            "    printf(\"%s\\n\", aot_global_link_message());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN"
            " --parse-option=PO_REQUIRE_OUR -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "standalone consumer compiled without Qorus provider: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"kind\": \"global\"") != -1,
            "consumer index records a deferred global import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"Qorus\"") != -1,
            "consumer index records Qorus as the required symbolic import: " + consumer_index);
        assertTrue(consumer_index.find("\"flags\": 0") != -1,
            "Qorus symbolic import is required, not optional: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_GLOBAL_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required Qorus provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1 && missing_out.find("Qorus") != -1,
            "qo-link diagnostic names the missing Qorus global: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN"
            " --parse-option=PO_REQUIRE_OUR -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "provider defines Qorus global: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN"
            " --parse-option=PO_REQUIRE_OUR -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded consumer/provider: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts consumer before provider: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("linked\n", out, "linked executable lazily resolves Qorus global: " + out);
    }

    testQoLinkBuiltinRuntimeImports() {
        TmpDir tmp = initDirs();
        string src = tmp_dir + "/builtin-imports.qc";
        string qo = tmp_dir + "/builtin-imports.qo";
        string agg = tmp_dir + "/builtin-imports-aggregate.qo";

        write(src,
            "%new-style\n"
            "auto sub aot_builtin_runtime_imports() {\n"
            "    return {\"env\": ENV, \"argv\": ARGV, \"qore_argv\": QORE_ARGV};\n"
            "}\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string compile_out = run(sprintf("%s %s -c --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo, src));
        assertTrue(is_file(qo), "source referencing runtime builtins compiles: " + compile_out);

        string index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, qo));
        foreach string name in ("ENV", "ARGV", "QORE_ARGV") {
            assertTrue(index.find(sprintf("\"qore_path\": \"Qore::%s\"", name)) != -1,
                sprintf("index records Qore::%s builtin import: %s", name, index));
        }
        assertTrue(index.find("\"provider_source_file\": \"<builtin>\"") != -1,
            "index identifies the runtime builtin provider: " + index);

        string link_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_BUILTIN_IMPORTS"
            " -o %s %s", env, qcc_bin, agg, qo));
        assertTrue(is_file(agg), "qo-link accepts runtime builtin imports: " + link_out);
        string link_map = File::readTextFile(agg + ".qolink.json");
        assertTrue(link_map.find("\"unresolved_imports\": []") != -1,
            "qo-link map has no unresolved builtin imports: " + link_map);
        assertTrue(link_map.find("\"providers\": [\"<builtin>\"]") != -1,
            "qo-link map records the external builtin provider: " + link_map);
    }

    testStandaloneDeferredGlobalLValuePathImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-global-lvalue";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer-lvalue.qc";
        string provider_src = tmp_dir + "/provider-lvalue.qc";
        string main_src = tmp_dir + "/main-lvalue.qr";
        string consumer_qo = qo_dir + "/consumer-lvalue.qo";
        string provider_qo = qo_dir + "/provider-lvalue.qo";
        string main_qo = qo_dir + "/main-lvalue.qo";
        string missing_agg = tmp_dir + "/missing-lvalue-provider.qo";
        string app = tmp_dir + "/global-lvalue-import-app";

        write(consumer_src,
            "%new-style\n"
            "string sub aot_deferred_lvalue_path_update() {\n"
            "    AOTDeferredGlobalLValue.status = (AOTDeferredGlobalLValue.status ?? \"global\") + \"-ok\";\n"
            "    AOTDeferredThreadLValue.status = (AOTDeferredThreadLValue.status ?? \"thread\") + \"-ok\";\n"
            "    return AOTDeferredGlobalLValue.status + \":\" + AOTDeferredThreadLValue.status;\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "our hash<auto> AOTDeferredGlobalLValue;\n"
            "thread_local hash<auto> AOTDeferredThreadLValue;\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTDeferredGlobalLValue = {};\n"
            "    AOTDeferredThreadLValue = {};\n"
            "    printf(\"%s\\n\", aot_deferred_lvalue_path_update());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN"
            " --parse-option=PO_REQUIRE_OUR -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "lvalue-path consumer compiles before provider: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTDeferredGlobalLValue\"") != -1,
            "consumer index records deferred global lvalue import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTDeferredThreadLValue\"") != -1,
            "consumer index records deferred thread-local lvalue import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_GLOBAL_LVALUE_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without lvalue root providers: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTDeferredGlobalLValue") != -1,
            "qo-link diagnostic names the missing lvalue root: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN"
            " --parse-option=PO_REQUIRE_OUR -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "lvalue root provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN"
            " --parse-option=PO_REQUIRE_OUR -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded lvalue roots: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred global lvalue roots: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("global-ok:thread-ok\n", out,
            "linked executable resolves deferred global and thread-local lvalue roots: " + out);
    }

    testStandaloneClassTypeImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-type";
        mkdir(qo_dir);
        string a_src = tmp_dir + "/a.qc";
        string b_src = tmp_dir + "/b.qc";
        string main_src = tmp_dir + "/main.qr";
        string a_qo = qo_dir + "/a.qo";
        string b_qo = qo_dir + "/b.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-class-provider.qo";
        string app = tmp_dir + "/class-type-import-app";

        write(a_src,
            "%new-style\n"
            "class AOTDeferredTypeA {\n"
            "    private { AOTDeferredTypeB b; }\n"
            "    constructor(AOTDeferredTypeB b) { self.b = b; }\n"
            "    string callName() { return b.name(); }\n"
            "}\n");
        write(b_src,
            "%new-style\n"
            "class AOTDeferredTypeB {\n"
            "    private { *AOTDeferredTypeA a; }\n"
            "    constructor() {}\n"
            "    string name() { return \"B\"; }\n"
            "    setA(AOTDeferredTypeA a) { self.a = a; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTDeferredTypeB b = new AOTDeferredTypeB();\n"
            "    AOTDeferredTypeA a = new AOTDeferredTypeA(b);\n"
            "    b.setA(a);\n"
            "    printf(\"%s\\n\", a.callName());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string a_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, a_qo, a_src));
        assertTrue(is_file(a_qo), "class A compiles standalone before class B exists: " + a_out);

        string a_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, a_qo));
        assertTrue(a_index.find("\"kind\": \"class\"") != -1,
            "class A index records a class import: " + a_index);
        assertTrue(a_index.find("\"qore_path\": \"AOTDeferredTypeB\"") != -1,
            "class A index records B as the required class import: " + a_index);
        assertTrue(a_index.find("\"flags\": 0") != -1,
            "B class type import is required, not optional: " + a_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_CLASS_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, a_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required B provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1 && missing_out.find("AOTDeferredTypeB") != -1,
            "qo-link diagnostic names the missing B class: " + missing_out);

        string b_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, b_qo, b_src));
        assertTrue(is_file(b_qo), "class B compiles against preloaded class A metadata: " + b_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against linked class metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, a_qo, b_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts cyclic class type imports: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("B\n", out, "linked executable resolves cross-class type call: " + out);
    }

    testSourceSymbolManifestDefersShadowedLoadedClasses() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-source-manifest";
        mkdir(qo_dir);
        string stub_src = tmp_dir + "/shadow-stub.qc";
        string provider_src = tmp_dir + "/shadow-provider.qc";
        string consumer_src = tmp_dir + "/shadow-consumer.qc";
        string main_src = tmp_dir + "/main.qr";
        string manifest = tmp_dir + "/source-symbols.manifest";
        string bad_consumer_qo = qo_dir + "/bad-consumer.qo";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string app = tmp_dir + "/source-manifest-shadow-app";

        write(stub_src,
            "%new-style\n"
            "class AOTManifestShadowLogger {\n"
            "    log(string fmt, ...) {}\n"
            "    static string staticLabel(string value) { return value; }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTManifestShadowLogger {\n"
            "    log(int level, string fmt, ...) {}\n"
            "    static string staticLabel(int value) { return sprintf(\"static-%d\", value); }\n"
            "    string value() { return \"provider\"; }\n"
            "}\n");
        write(consumer_src,
            "%new-style\n"
            "class AOTManifestShadowConsumer {\n"
            "    string run(AOTManifestShadowLogger logger) {\n"
            "        logger.log(1, \"message %s\", \"ok\");\n"
            "        return AOTManifestShadowLogger::staticLabel(7) + \":\" + logger.value();\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTManifestShadowConsumer c = new AOTManifestShadowConsumer();\n"
            "    AOTManifestShadowLogger logger = new AOTManifestShadowLogger();\n"
            "    printf(\"%s\\n\", c.run(logger));\n"
            "    return 0;\n"
            "}\n"
            "main();\n");
        write(manifest,
            "format=1\n"
            "class\tAOTManifestShadowLogger\t" + provider_src + "\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string bad_out = run(sprintf("%s %s -c -L %s --stub=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, stub_src, bad_consumer_qo, consumer_src));
        assertTrue(!is_file(bad_consumer_qo),
            "without source manifest the consumer binds the loaded stub and fails: " + bad_out);
        assertTrue(bad_out.find("AOTManifestShadowLogger::log") != -1
                || bad_out.find("PARSE-TYPE-ERROR") != -1,
            "failure diagnoses the shadowed loaded class overload: " + bad_out);

        string consumer_out = run(sprintf(
            "%s %s -c -L %s --stub=%s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, stub_src, manifest, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo),
            "source manifest defers the local class instead of binding the loaded stub: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTManifestShadowLogger\"") != -1,
            "consumer index records the deferred local class import: " + consumer_index);
        assertTrue(consumer_index.find("AOTManifestShadowLogger::staticLabel") != -1,
            "consumer index records the deferred static call import: " + consumer_index);

        string provider_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, provider_qo, provider_src));
        assertTrue(is_file(provider_qo),
            "provider source resolves its own class while the manifest is active: " + provider_out);

        string main_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against linked shadow metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts source-manifest deferred class: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("static-7:provider\n", out,
            "linked executable resolves the source-local shadowed class: " + out);
    }

    testSourceSymbolManifestRecordsExactCallableProviders() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-source-providers";
        mkdir(qo_dir);
        string base_src = tmp_dir + "/provider-base.qc";
        string derived_src = tmp_dir + "/provider-derived.qc";
        string function_src = tmp_dir + "/provider-function.qc";
        string decoy_src = tmp_dir + "/provider-decoys.qc";
        string consumer_src = tmp_dir + "/provider-consumer.qc";
        string main_src = tmp_dir + "/provider-main.qr";
        string manifest = tmp_dir + "/source-symbols.manifest";
        string base_qo = qo_dir + "/base.qo";
        string derived_qo = qo_dir + "/derived.qo";
        string function_qo = qo_dir + "/function.qo";
        string decoy_qo = qo_dir + "/decoys.qo";
        string consumer_qo = qo_dir + "/consumer.qo";
        string main_qo = qo_dir + "/main.qo";
        string app = tmp_dir + "/source-provider-app";

        write(base_src,
            "%modern\n"
            "class AOTExactProviderBase {\n"
            "    private string inheritedLabel() { return \"method\"; }\n"
            "}\n");
        write(derived_src,
            "%modern\n"
            "class AOTExactProviderDerived inherits AOTExactProviderBase {}\n");
        write(function_src,
            "%modern\n"
            "string sub aot_exact_provider_call() { return \"function\"; }\n");
        write(decoy_src,
            "%modern\n"
            "class AOTExactProviderDecoyOne {\n"
            "    static string aot_exact_provider_call() { return \"decoy-one\"; }\n"
            "}\n"
            "class AOTExactProviderDecoyTwo {\n"
            "    string aot_exact_provider_call() { return \"decoy-two\"; }\n"
            "}\n");
        write(consumer_src,
            "%modern\n"
            "class AOTExactProviderConsumer inherits AOTExactProviderDerived {\n"
            "    string run() {\n"
            "        return AOTExactProviderDerived::inheritedLabel() + \":\"\n"
            "            + aot_exact_provider_call();\n"
            "    }\n"
            "    string callRef() {\n"
            "        code c = \\AOTExactProviderDerived::inheritedLabel();\n"
            "        return c();\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%modern\n"
            "int sub main() {\n"
            "    AOTExactProviderConsumer c();\n"
            "    printf(\"%s:%s\\n\", c.run(), c.callRef());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");
        write(manifest,
            "format=1\n"
            "class\tAOTExactProviderBase\t" + base_src + "\n"
            "class\tAOTExactProviderDerived\t" + derived_src + "\n"
            "class\tAOTExactProviderConsumer\t" + consumer_src + "\n"
            "function\taot_exact_provider_call\t" + function_src + "\n");

        list<hash<string, string>> sources = (
            ("src": base_src, "qo": base_qo),
            ("src": derived_src, "qo": derived_qo),
            ("src": function_src, "qo": function_qo),
            ("src": decoy_src, "qo": decoy_qo),
            ("src": consumer_src, "qo": consumer_qo),
            ("src": main_src, "qo": main_qo));
        foreach hash<string, string> source in (sources) {
            string compile_out = run(sprintf(
                "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
                env, TestInterpreter::require_qcc_compiler(), qo_dir, manifest, source.qo, source.src));
            assertTrue(is_file(source.qo), "source-provider fixture compiles: " + compile_out);
        }

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, TestInterpreter::require_qcc_compiler(), consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTExactProviderBase::inheritedLabel\"") != -1,
            "consumer records the declaring base method instead of the derived receiver: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"aot_exact_provider_call\"") != -1,
            "consumer records the deferred function import: " + consumer_index);
        assertTrue(consumer_index.find("\"provider_source_file\": \"" + base_src + "\"") != -1,
            "consumer records the inherited method provider source: " + consumer_index);
        assertTrue(consumer_index.find("\"provider_source_file\": \"" + function_src + "\"") != -1,
            "consumer records the unique function provider source: " + consumer_index);

        string link_out = run(sprintf("%s %s -o %s %s %s %s %s %s %s",
            env, TestInterpreter::require_qcc_compiler(), app, base_qo, derived_qo, function_qo, decoy_qo, consumer_qo, main_qo));
        assertTrue(is_file(app),
            "closed-world link uses provider provenance to reject same-name decoys: " + link_out);
        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("method:function:method\n", out,
            "linked executable preserves deferred inherited-method, call-reference, and function semantics");
    }

    testSourceSymbolManifestTypedefs() {
        TmpDir tmp = initDirs();
        string source = tmp_dir + "/types.qc";
        string context_file = tmp_dir + "/.qcc-context";
        string manifest = tmp_dir + "/symbols.manifest";
        write(source, "%modern\npublic namespace Metrics {\n"
            "public typedef Measurements = hash<string, int>;\n"
            "typedef Nested::Count = int;\n"
            "typedef ::RootCount = int;\n"
            "# typedef Comment = string;\n"
            "const Text = \"typedef Quoted = int;\";\n"
            "%ifndef ENABLED_ALIAS\ntypedef Disabled = int;\n%endif\n"
            "}\n");
        write(context_file, "format=1\nkind=qcc-object-group\ngroup=typedefs\nparse_define=ENABLED_ALIAS\ninput=" + source
            + "\noutput=" + tmp_dir + "/types.qo\n");
        string command = sprintf("%s --source-symbol-manifest %s %s",
            getSourceOrderCommand(), manifest, context_file);
        run(command);
        string first = ReadOnlyFile::readTextFile(manifest);
        foreach string name in (("Metrics::Measurements", "Metrics::Nested::Count", "RootCount")) {
            assertTrue(first.find("typedef\t" + name + "\t" + source + "\n") >= 0,
                "the alias has its declared namespace: " + first);
        }
        foreach string name in (("Comment", "Quoted", "Disabled")) {
            assertEq(-1, first.find(name), "masked text is not a declaration: " + first);
        }
        # A version-1 cache has no typedef list, even if no source content has moved.
        string cache = ReadOnlyFile::readTextFile(manifest + ".cache");
        cache = regex_subst(cache, "\"version\"\\s*:\\s*[0-9]+", "\"version\":1");
        cache = regex_subst(cache, "\"typedefs\"\\s*:\\s*\\[[^]]*\\]", "\"typedefs\":[]");
        write(manifest + ".cache", cache);
        run(command);
        assertEq(first, ReadOnlyFile::readTextFile(manifest), "old caches are rescanned for aliases");
        run(command);
        assertEq(first, ReadOnlyFile::readTextFile(manifest), "a current cache preserves aliases");
    }

    testSourceSymbolManifestPreservesNamespacesAcrossListIndexToken() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-source-ns";
        mkdir(qo_dir);
        string provider_src = tmp_dir + "/source-ns-provider.qc";
        string consumer_src = tmp_dir + "/source-ns-consumer.qc";
        string main_src = tmp_dir + "/source-ns-main.qr";
        string provider_qo = qo_dir + "/source-ns-provider.qo";
        string consumer_qo = qo_dir + "/source-ns-consumer.qo";
        string main_qo = qo_dir + "/source-ns-main.qo";
        string context_file = tmp_dir + "/.qcc-context";
        string manifest = tmp_dir + "/source-symbols.manifest";
        string app = tmp_dir + "/source-ns-app";
        string source_order = getSourceOrderCommand();

        write(provider_src,
            "%new-style\n"
            "public namespace OMQ {\n"
            "public namespace UserApi {\n"
            "auto sub keepNamespaceAfterListIndexToken(list<auto> v, list<auto> dot_info_list) {\n"
            "    foreach auto e in (v) {\n"
            "        if (v.lsize() > 1 && $# < (dot_info_list.size() - 1)) {\n"
            "            return e;\n"
            "        }\n"
            "    }\n"
            "    return NOTHING;\n"
            "}\n"
            "int sub _priv_get_pgm_ctx() { return 42; }\n"
            "string sub normalizePath(string path) {\n"
            "    if (path && path !~ /^\\//) {\n"
            "        path = \"/\" + path;\n"
            "    }\n"
            "    return path;\n"
            "}\n"
            "public class UserApi {\n"
            "    static int classValue() { return 7; }\n"
            "}\n"
            "}\n"
            "}\n");
        write(consumer_src,
            "%new-style\n"
            "public namespace OMQ {\n"
            "public namespace Fsm {\n"
            "int sub getProgramContextValue() {\n"
            "    return _priv_get_pgm_ctx();\n"
            "}\n"
            "}\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    printf(\"%d\\n\", OMQ::Fsm::getProgramContextValue());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");
        write(context_file,
            "format=1\n"
            "kind=qcc-object-group\n"
            "group=SOURCE_NS\n"
            "input=" + provider_src + "\n"
            "input=" + consumer_src + "\n"
            "input=" + main_src + "\n"
            "output=" + provider_qo + "\n"
            "output=" + consumer_qo + "\n"
            "output=" + main_qo + "\n");

        string manifest_out = run(sprintf("%s --source-symbol-manifest %s %s",
            source_order, manifest, context_file));
        assertTrue(is_file(manifest), "source-symbol manifest was written: " + manifest_out);
        string manifest_text = File::readTextFile(manifest);
        assertTrue(manifest_text.find("function\tOMQ::UserApi::_priv_get_pgm_ctx\t") != -1,
            "source-symbol scanner keeps the UserApi namespace after a $# token:\n" + manifest_text);
        assertTrue(manifest_text.find("function\tOMQ::_priv_get_pgm_ctx\t") == -1,
            "source-symbol scanner must not flatten UserApi symbols into OMQ:\n" + manifest_text);
        assertTrue(manifest_text.find("class\tOMQ::UserApi::UserApi\t") != -1,
            "source-symbol scanner keeps the UserApi namespace after an escaped-slash regex:\n" + manifest_text);
        assertTrue(manifest_text.find("class\tOMQ::UserApi\t") == -1,
            "source-symbol scanner must not emit a namespace path as the UserApi class:\n" + manifest_text);

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo),
            "consumer with unqualified cross-namespace function call compiles: " + consumer_out);
        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"OMQ::UserApi::_priv_get_pgm_ctx\"") != -1,
            "consumer index records the valid provider path for the unqualified call: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"OMQ::_priv_get_pgm_ctx\"") == -1,
            "consumer index must not record the invalid current-namespace path: " + consumer_index);

        string provider_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "provider compiles: " + provider_out);
        string main_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable resolves unqualified source-symbol call: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("42\n", out, "linked executable resolves the unqualified cross-namespace function call");
    }

    testSourceOrderCacheIncrementalRefresh() {
        TmpDir tmp = initDirs();
        string provider_src = tmp_dir + "/cache-provider.qc";
        string consumer_src = tmp_dir + "/cache-consumer.qc";
        string provider_qo = tmp_dir + "/cache-provider.qo";
        string consumer_qo = tmp_dir + "/cache-consumer.qo";
        string context_file = tmp_dir + "/.qcc-context";
        string cache_file = context_file + ".source-order-v2.json";
        string source_order = getSourceOrderCommand();

        write(provider_src, "%modern\nclass CacheBase {}\n");
        write(consumer_src, "%modern\nclass CacheChild inherits CacheBase {}\n");
        write(context_file,
            "format=1\n"
            "kind=qcc-object-group\n"
            "group=CACHE_REFRESH\n"
            "input=" + provider_src + "\n"
            "input=" + consumer_src + "\n"
            "output=" + provider_qo + "\n"
            "output=" + consumer_qo + "\n");

        string initial = run(sprintf("%s --direct %s %s", source_order, context_file, consumer_qo));
        assertEq(provider_qo, trim(initial), "initial cache records the inherited-class provider");
        assertTrue(is_file(cache_file), "source-order cache is created");

        write(provider_src, "%modern\nclass CacheOther {}\n");
        string provider_changed = run(sprintf("%s --direct %s %s",
            source_order, context_file, consumer_qo));
        assertEq("", trim(provider_changed),
            "provider declaration changes remove stale cached dependency edges");

        write(consumer_src, "%modern\nclass CacheChild inherits CacheOther {}\n");
        string consumer_changed = run(sprintf("%s --direct %s %s",
            source_order, context_file, consumer_qo));
        assertEq(provider_qo, trim(consumer_changed),
            "consumer reference changes add the new dependency edge");
    }

    testSourceOrderRequiresStaticParameterDefaultProvider() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-default-order";
        mkdir(qo_dir);
        string base_src = tmp_dir + "/static-default-base.qc";
        string body_src = tmp_dir + "/static-body-consumer.qc";
        string shape_src = tmp_dir + "/static-call-shapes.qc";
        string provider_src = tmp_dir + "/static-default-provider.qc";
        string child_src = tmp_dir + "/static-default-child.qc";
        string base_qo = qo_dir + "/static-default-base.qo";
        string body_qo = qo_dir + "/static-body-consumer.qo";
        string shape_qo = qo_dir + "/static-call-shapes.qo";
        string provider_qo = qo_dir + "/static-default-provider.qo";
        string child_qo = qo_dir + "/static-default-child.qo";
        string context_file = tmp_dir + "/.qcc-context";
        string manifest = tmp_dir + "/source-symbols.manifest";
        string source_order = getSourceOrderCommand();

        write(base_src,
            "%modern\n"
            "class AOTStaticDefaultBase {\n"
            "    static string parse(string ctx = AOTStaticDefaultProvider::getContext()) { return ctx; }\n"
            "}\n");
        write(body_src,
            "%modern\n"
            "class AOTStaticBodyConsumer {\n"
            "    static string value() { return AOTStaticDefaultProvider::getContext(); }\n"
            "}\n");
        write(shape_src,
            "%modern\n"
            "class AOTStaticCallShapes {\n"
            "    constructor() : AOTStaticShapeBase(AOTStaticDefaultProvider::getContext()) {}\n"
            "    static check() { @assert(AOTStaticDefaultProvider::getContext() == \"provider\"); }\n"
            "}\n");
        write(provider_src,
            "%modern\n"
            "class AOTStaticDefaultProvider {\n"
            "    static string getContext() { return \"provider\"; }\n"
            "}\n");
        write(child_src,
            "%modern\n"
            "class AOTStaticDefaultChild inherits AOTStaticDefaultBase {}\n");
        write(context_file,
            "format=1\n"
            "kind=qcc-object-group\n"
            "group=STATIC_DEFAULT_ORDER\n"
            "input=" + base_src + "\n"
            "input=" + body_src + "\n"
            "input=" + shape_src + "\n"
            "input=" + provider_src + "\n"
            "input=" + child_src + "\n"
            "output=" + base_qo + "\n"
            "output=" + body_qo + "\n"
            "output=" + shape_qo + "\n"
            "output=" + provider_qo + "\n"
            "output=" + child_qo + "\n");

        string manifest_out = run(sprintf("%s --source-symbol-manifest %s %s",
            source_order, manifest, context_file));
        assertTrue(is_file(manifest), "source-symbol manifest was written: " + manifest_out);

        string base_direct = run(sprintf("%s --direct %s %s",
            source_order, context_file, base_qo));
        assertEq(provider_qo, trim(base_direct),
            "static call in a parameter default requires its provider first");
        string body_direct = run(sprintf("%s --direct %s %s",
            source_order, context_file, body_qo));
        assertEq("", trim(body_direct),
            "static call in a method body remains link-deferred");
        string shape_direct = run(sprintf("%s --direct %s %s",
            source_order, context_file, shape_qo));
        assertEq("", trim(shape_direct),
            "pseudo-calls and base initializers do not look like parameter defaults");
        string child_order = run(sprintf("%s %s %s", source_order, context_file, child_qo));
        assertTrue(child_order.find(provider_qo) != -1 && child_order.find(base_qo) != -1,
            "derived source inherits the provider-before-base ordering: " + child_order);

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string body_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, body_qo, body_src));
        assertTrue(is_file(body_qo),
            "ordinary static body call compiles before its provider: " + body_out);
        string provider_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static default provider compiles: " + provider_out);
        string base_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, base_qo, base_src));
        assertTrue(is_file(base_qo), "static default base compiles after its provider: " + base_out);
        string child_out = run(sprintf(
            "%s %s -c -L %s --source-symbol-manifest=%s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, manifest, child_qo, child_src));
        assertTrue(is_file(child_qo), "derived source restores the static default: " + child_out);
    }

    #! An execution directive must not introduce a class declaration into the source manifest.
    /** With a namespaced entry class, a phantom root-level declaration wins the exact-name lookup
        for an unqualified type in another source.  Its global then publishes a different declaration
        contract after a partial parse, invalidating consumers of an unchanged declaration (#5542).
    */
    testExecClassPreservesGlobalTypeContract() {
        TmpDir tmp = initDirs();
        string app_src = tmp_dir + "/entry-app.qc";
        string global_src = tmp_dir + "/entry-global.qc";
        string context_file = tmp_dir + "/context";
        string manifest = tmp_dir + "/symbols";
        write(global_src, "%modern\nour EntryApp entry;\n");

        foreach string exec_class in (("EntryApp", "EntryNs::EntryApp")) {
            string variant = exec_class.find("::") >= 0 ? "qualified" : "unqualified";
            string whole_dir = tmp_dir + "/whole-" + variant;
            string partial_dir = tmp_dir + "/partial-" + variant;
            mkdir(whole_dir);
            mkdir(partial_dir);
            write(context_file, "format=1\ninput=" + app_src + "\ninput=" + global_src
                + "\noutput=" + partial_dir + "/app.qo\noutput=" + partial_dir + "/global.qo\n");
            write(app_src, "%modern\n%exec-class " + exec_class + "\n"
                "namespace EntryNs {\n"
                "    public class EntryApp {\n"
                "        constructor() { entry = self; printf(\"%d\\n\", entry.value()); }\n"
                "        int value() { return 42; }\n"
                "    }\n"
                "}\n"
                "int sub main() { EntryNs::EntryApp app(); return 0; }\n");
            string scanned = run(sprintf("%s --source-symbol-manifest %s %s",
                getSourceOrderCommand(), manifest, context_file));
            assertTrue(is_file(manifest), "the source manifest is generated: " + scanned);
            string symbols = ReadOnlyFile::readTextFile(manifest);
            assertTrue(symbols.find("class\tEntryNs::EntryApp\t") >= 0,
                "the actual entry class is declared in its namespace: " + symbols);
            assertEq(-1, symbols.find("class\tEntryApp\t"),
                "an unqualified execution directive declares no root class: " + symbols);
            assertEq(-1, symbols.find("class\tEntryNs\t"),
                "a qualified execution directive declares no class named for its namespace: " + symbols);

            string qcc_bin = TestInterpreter::require_qcc_compiler();
            string compiled = run(sprintf("%s %s -c --batch-build-sidecars --output-dir=%s"
                " --depfile-dir=%s %s %s", env, qcc_bin, whole_dir, whole_dir, app_src, global_src));
            *string app_qo = batchObject(whole_dir, "entry-app");
            *string global_qo = batchObject(whole_dir, "entry-global");
            assertTrue(exists app_qo && exists global_qo, "the whole-group parse compiles: " + compiled);
            string whole = run(sprintf("%s %s --dump-info --dump-symbols %s", env, qcc_bin, global_qo));
            string expected = attr(findSymbolLine(whole, "global", "entry"), "decl");
            string partial_app = partial_dir + DirSep + basename(app_qo);
            string partial_global = partial_dir + DirSep + basename(global_qo);
            run(sprintf("cp %y %y", app_qo, partial_app));
            string partial = run(sprintf("%s %s -c -L %s --source-symbol-manifest=%s -o %s %s",
                env, qcc_bin, partial_dir, manifest, partial_global, global_src));
            assertTrue(is_file(partial_global), "the global compiles against the preloaded class: " + partial);
            string actual = run(sprintf("%s %s --dump-info --dump-symbols %s", env, qcc_bin, partial_global));
            assertEq(expected, attr(findSymbolLine(actual, "global", "entry"), "decl"),
                "a global has the same declared type in both compile modes: " + actual);

            string app = tmp_dir + "/entry-app-" + variant;
            string linked = run(sprintf("%s %s -o %s %s %s", env, qcc_bin, app, partial_app, partial_global));
            assertTrue(is_file(app), "the mixed whole-group and partial objects link: " + linked);
            assertEq("42", trim(runProgram(sprintf("%s %s", env, app), "the linked executable")),
                "the entry class assigns and reads the typed global at runtime");
        }
    }

    testStandaloneDeferredAbstractReturnTypes() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-abstract-return";
        mkdir(qo_dir);
        string parent_src = tmp_dir + "/abstract-parent.qc";
        string child_src = tmp_dir + "/abstract-child.qc";
        string main_src = tmp_dir + "/abstract-main.qr";
        string parent_qo = qo_dir + "/abstract-parent.qo";
        string child_qo = qo_dir + "/abstract-child.qo";
        string main_qo = qo_dir + "/abstract-main.qo";
        string app = tmp_dir + "/abstract-return-app";

        write(parent_src,
            "%new-style\n"
            "%require-types\n"
            "class AOTDeferredAbstractParent {\n"
            "    AOTDeferredAbstractReturn make() { return makeImpl(); }\n"
            "    private abstract AOTDeferredAbstractReturn makeImpl();\n"
            "}\n"
            "class AOTDeferredAbstractReturn {\n"
            "    string value() { return \"linked\"; }\n"
            "}\n");
        write(child_src,
            "%new-style\n"
            "%require-types\n"
            "class AOTDeferredAbstractChild inherits AOTDeferredAbstractParent {\n"
            "    private AOTDeferredAbstractReturn makeImpl() {\n"
            "        return new AOTDeferredAbstractReturn();\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTDeferredAbstractChild c();\n"
            "    printf(\"%s\\n\", c.make().value());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string parent_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, parent_qo, parent_src));
        assertTrue(is_file(parent_qo),
            "abstract parent compiles with a later sibling return type: " + parent_out);

        string child_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, child_qo, child_src));
        assertTrue(is_file(child_qo),
            "child override resolves the deferred abstract return type: " + child_out);
        assertEq(-1, child_out.find("ABSTRACT-CLASS-ERROR"),
            "child is concrete after matching the deferred return type: " + child_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against abstract return classes: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, parent_qo, child_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred abstract return classes: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("linked\n", out,
            "linked executable dispatches the concrete abstract-return override: " + out);
    }

    testDeferredParseValueIsNotNothing() {
        TmpDir tmp = initDirs();
        string whole_dir = tmp_dir + "/whole";
        mkdir(whole_dir);
        list<string> sources = map tmp_dir + "/" + $1 + ".qc", ("provider", "consumer", "trigger");
        # The object cannot be recorded in a pending constant's compile-time value cache.
        write(sources[0], "%modern\n"
            "public class Token { int value() { return 42; } }\n"
            "public class Provider { public { const Fields = {\"token\": new Token()}; } }\n"
            "public class Parent {\n"
            "    public { hash<auto> data; }\n"
            "    constructor(hash<auto> fields) { data = fields; }\n"
            "}\n"
            "nothing sub knownNothing() { return NOTHING; }\n");
        write(sources[1], "%modern\n"
            "public class Consumer inherits Parent {\n"
            "    public {\n"
            "        const Fields = Provider::Fields + {\"extra\": 7};\n"
            "        const Empty = knownNothing();\n"
            "    }\n"
            "    constructor() : Parent(Fields) { }\n"
            "}\n");
        write(sources[2], "%modern\n"
            "public const Instance = new Consumer();\n"
            "int sub main() {\n"
            "    printf(\"%d/%d/%d\\n\", Instance.data.token.value(), Instance.data.extra, "
                "exists Consumer::Empty);\n"
            "    return 0;\n"
            "}\n");
        string context_file = tmp_dir + "/context";
        string manifest = tmp_dir + "/symbols";
        write(context_file, "format=1\n" + (map "input=" + $1 + "\n", sources).join("")
            + (map "output=" + whole_dir + "/" + $1 + ".qo\n", ("provider", "consumer", "trigger")).join(""));
        string scanned = run(sprintf("%s --source-symbol-manifest %y %y",
            getSourceOrderCommand(), manifest, context_file));
        assertTrue(is_file(manifest), "the source manifest is generated: " + scanned);
        string source_args = (map sprintf("%y", $1), sources).join(" ");
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string compiled = run(sprintf("%s %y -c --batch-build-sidecars --output-dir=%y"
            " --depfile-dir=%y %s", env, qcc_bin, whole_dir, whole_dir, source_args));
        list<string> objects;
        foreach string name in (("provider", "consumer", "trigger")) {
            *string object = batchObject(whole_dir, name);
            assertTrue(exists object, "the whole parse compiles " + name + ": " + compiled);
            push objects, object;
        }
        # The consumer now defers Fields because the preloaded provider has no cached object value.
        # The trigger must also defer construction, instead of calling Parent with a fabricated NOTHING.
        for (int i = 1; i < sources.size(); ++i) {
            string stage = tmp_dir + "/partial-" + i;
            string preload = stage + "/preload";
            string output = stage + "/out";
            mkdir(stage);
            mkdir(preload);
            mkdir(output);
            for (int j = 0; j < objects.size(); ++j) {
                if (i != j) {
                    copy_file(objects[j], preload + DirSep + basename(objects[j]));
                }
            }
            compiled = run(sprintf("%s %y -c -L %y --source-symbol-manifest=%y --batch-build-sidecars"
                " --output-dir=%y --depfile-dir=%y %y", env, qcc_bin, preload, manifest,
                output, output, sources[i]));
            objects[i] = output + DirSep + basename(objects[i]);
            assertTrue(is_file(objects[i]), "partial parse " + i + " preserves pending values: " + compiled);
        }
        string app = tmp_dir + "/app";
        string object_args = (map sprintf("%y", $1), objects).join(" ");
        string linked = run(sprintf("%s %y -o %y %s", env, qcc_bin, app, object_args));
        assertTrue(is_file(app), "the partial objects link: " + linked);
        assertEq("42/7/0", trim(runProgram(sprintf("%s %y", env, app), "the linked executable")),
            "runtime initialization preserves the metadata and the genuine NOTHING value");
    }

    testManifestDeferredAbstractReturnTypes() {
        foreach string ns in (("", "DeferredReturnNs")) {
            foreach string nullable in (("", "*")) {
                TmpDir tmp = initDirs();
                string qo_dir = tmp_dir + "/qo";
                mkdir(qo_dir);
                string provider = tmp_dir + "/provider.qc";
                string consumer = tmp_dir + "/consumer.qc";
                string provider_qo = qo_dir + "/provider.qo";
                string consumer_qo = tmp_dir + "/consumer.qo";
                string manifest = tmp_dir + "/symbols";
                string context_file = tmp_dir + "/context";
                string ns_open = ns ? "namespace " + ns + " {\n" : "";
                string ns_close = ns ? "}\n" : "";
                string prefix = ns ? ns + "::" : "";
                string result_type = nullable + prefix + "Result";
                write(provider, "%modern\n" + ns_open
                    + "class Parent {\n"
                    + "    " + result_type + " make() { return makeImpl(); }\n"
                    + "    private abstract " + result_type + " makeImpl();\n"
                    + "}\nclass Result { string value() { return \"linked\"; } }\n" + ns_close
                    + "namespace Foreign { class Result { } }\n");
                string child = ns_open + "class Child inherits Parent {\n"
                    + "    private " + result_type + " makeImpl() { return new " + prefix + "Result(); }\n"
                    + "}\nChild sub makeChild() { return new Child(); }\n" + ns_close;
                write(consumer, "%modern\n" + child
                    + "int sub main() { printf(\"%s\\n\", " + prefix
                    + "makeChild().make().value()); return 0; }\n");
                write(context_file, "format=1\ninput=" + provider + "\ninput=" + consumer
                    + "\noutput=" + provider_qo + "\noutput=" + consumer_qo + "\n");
                string scanned = run(sprintf("%s --source-symbol-manifest %s %s",
                    getSourceOrderCommand(), manifest, context_file));
                assertTrue(is_file(manifest), "the source manifest is generated: " + scanned);
                string qcc_bin = TestInterpreter::require_qcc_compiler();
                string compiled = run(sprintf("%s %s -c -o %s %s", env, qcc_bin, provider_qo, provider));
                assertTrue(is_file(provider_qo), "the abstract provider compiles: " + compiled);
                compiled = run(sprintf("%s %s -c -L %s --source-symbol-manifest=%s -o %s %s",
                    env, qcc_bin, qo_dir, manifest, consumer_qo, consumer));
                assertTrue(is_file(consumer_qo), "the overriding source instantiates its concrete class: " + compiled);
                string app = tmp_dir + "/abstract-app";
                string linked = run(sprintf("%s %s -o %s %s %s", env, qcc_bin, app, provider_qo, consumer_qo));
                assertTrue(is_file(app), "the deferred-return objects link: " + linked);
                assertEq("linked", trim(runProgram(sprintf("%s %s", env, app), "the linked executable")),
                    "the concrete override executes with the correct return type");

                # Root normalization must preserve both nullability and the complete class name.
                string rejected_qo = tmp_dir + "/rejected.qo";
                string bad_return = nullable ? "Foreign::Result" : "*" + prefix + "Result";
                string bad_value = nullable ? "new Foreign::Result()" : "NOTHING";
                write(consumer, "%modern\n" + ns_open
                    + "class Rejected inherits Parent {\n"
                    + "    private " + bad_return + " makeImpl() { return " + bad_value + "; }\n"
                    + "}\nRejected sub makeRejected() { return new Rejected(); }\n" + ns_close);
                run(sprintf("%s --source-symbol-manifest %s %s", getSourceOrderCommand(), manifest, context_file));
                string rejected = run(sprintf("%s %s -c -L %s --source-symbol-manifest=%s -o %s %s",
                    env, qcc_bin, qo_dir, manifest, rejected_qo, consumer));
                assertTrue(rejected.find("ABSTRACT-CLASS-ERROR") >= 0,
                    "a different class or a nullable result cannot implement the required return: " + rejected);
                assertFalse(is_file(rejected_qo), "an incompatible override emits no object");
            }
        }
    }

    testSiblingNamespacedObjectTypeImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-ns-object-type";
        mkdir(qo_dir);
        string holder_src = tmp_dir + "/holder.qc";
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string holder_qo = qo_dir + "/holder.qo";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string agg = tmp_dir + "/ns-object-type.qo";

        write(holder_src,
            "%new-style\n"
            "public namespace OMQ {\n"
            "    public class AOTNamespacedHolder {\n"
            "        private { object<OMQ::AOTNamespacedService> svc; }\n"
            "        constructor(object<OMQ::AOTNamespacedService> svc) { self.svc = svc; }\n"
            "    }\n"
            "}\n");
        write(consumer_src,
            "%new-style\n"
            "class AOTNamespacedConsumer {\n"
            "    int f() { return 1; }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "public namespace OMQ {\n"
            "    public class AOTNamespacedService {\n"
            "        string name() { return \"service\"; }\n"
            "    }\n"
            "}\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string holder_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, holder_qo, holder_src));
        assertTrue(is_file(holder_qo), "holder compiles before namespaced service exists: " + holder_out);

        string holder_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, holder_qo));
        assertTrue(holder_index.find("\"qore_path\": \"OMQ::AOTNamespacedService\"") != -1,
            "holder index records the namespaced class import: " + holder_index);

        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo),
            "sibling preload accepts unresolved namespaced object member type: " + consumer_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "namespaced service provider compiles: " + provider_out);

        string link_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_NS_OBJECT_TYPE"
            " -o %s %s %s %s", env, qcc_bin, agg, holder_qo, consumer_qo, provider_qo));
        assertTrue(is_file(agg), "qo-link resolves the namespaced service provider: " + link_out);
        string link_map = File::readTextFile(agg + ".qolink.json");
        assertTrue(link_map.find("\"unresolved_imports\": []") != -1,
            "namespaced object type import is resolved in link map: " + link_map);
    }

    testStandaloneDeferredClassOverloadTypes() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-deferred-overloads";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_a_src = tmp_dir + "/provider-a.qc";
        string provider_b_src = tmp_dir + "/provider-b.qc";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_a_qo = qo_dir + "/provider-a.qo";
        string provider_b_qo = qo_dir + "/provider-b.qo";
        string agg = tmp_dir + "/deferred-overloads.qo";

        write(consumer_src,
            "%new-style\n"
            "%require-types\n"
            "class AOTDeferredOverloadConsumer {\n"
            "    constructor(AOTDeferredOverloadA a) {}\n"
            "    constructor(AOTDeferredOverloadB b) {}\n"
            "}\n");
        write(provider_a_src,
            "%new-style\n"
            "class AOTDeferredOverloadA {}\n");
        write(provider_b_src,
            "%new-style\n"
            "class AOTDeferredOverloadB {}\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo),
            "consumer compiles with distinct unresolved class overload types: " + consumer_out);
        assertEq(-1, consumer_out.find("DUPLICATE-SIGNATURE"),
            "unresolved class overloads are not collapsed to generic object: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTDeferredOverloadA\"") != -1,
            "consumer index records first class import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTDeferredOverloadB\"") != -1,
            "consumer index records second class import: " + consumer_index);

        string provider_a_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_a_qo, provider_a_src));
        assertTrue(is_file(provider_a_qo), "provider A compiles: " + provider_a_out);
        string provider_b_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_b_qo, provider_b_src));
        assertTrue(is_file(provider_b_qo), "provider B compiles: " + provider_b_out);

        string link_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_DEFERRED_OVERLOADS"
            " -o %s %s %s %s", env, qcc_bin, agg, consumer_qo, provider_a_qo, provider_b_qo));
        assertTrue(is_file(agg), "qo-link resolves both deferred overload type imports: " + link_out);
    }

    testStandaloneStaticComplexDefaultTypeImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-complex-default";
        mkdir(qo_dir);
        string process_src = tmp_dir + "/process.qc";
        string client_src = tmp_dir + "/client.qc";
        string main_src = tmp_dir + "/main.qr";
        string process_qo = qo_dir + "/process.qo";
        string client_qo = qo_dir + "/client.qo";
        string main_qo = qo_dir + "/main.qo";
        string app = tmp_dir + "/static-complex-default-app";

        write(process_src,
            "%new-style\n"
            "%require-types\n"
            "class AOTStaticComplexDefaultProcess {\n"
            "    private { hash<string, AOTStaticComplexDefaultClient> client_map(); }\n"
            "    int size() { return client_map.size(); }\n"
            "}\n");
        write(client_src,
            "%new-style\n"
            "class AOTStaticComplexDefaultClient {}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTStaticComplexDefaultProcess p();\n"
            "    printf(\"%d\\n\", p.size());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string process_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, process_qo, process_src));
        assertTrue(is_file(process_qo),
            "process compiles before nested object type provider exists: " + process_out);

        string process_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, process_qo));
        assertTrue(process_index.find("\"qore_path\": \"AOTStaticComplexDefaultClient\"") != -1,
            "process index records nested object class import: " + process_index);

        string client_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, client_qo, client_src));
        assertTrue(is_file(client_qo),
            "client compiles while preloading process with deferred complex default: " + client_out);
        assertEq(-1, client_out.find("complex default kind=1"),
            "preload resolves deferred hash<string, object<Client>> default type: " + client_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo),
            "main compiles against process and nested object provider metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, process_qo, client_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts static complex default: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("0\n", out, "static complex default initializes an empty typed hash: " + out);
    }

    testSiblingObjectDefaultPreloadImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-sibling-object-default";
        mkdir(qo_dir);
        string target_src = tmp_dir + "/z-target.qc";
        string holder_src = tmp_dir + "/a-holder.qc";
        string trigger_src = tmp_dir + "/m-trigger.qc";
        string main_src = tmp_dir + "/main.qr";
        string target_qo = qo_dir + "/z-target.qo";
        string holder_qo = qo_dir + "/a-holder.qo";
        string trigger_qo = qo_dir + "/m-trigger.qo";
        string main_qo = qo_dir + "/main.qo";
        string app = tmp_dir + "/sibling-object-default-app";

        write(target_src,
            "%new-style\n"
            "class AOTSiblingObjectDefaultTarget {\n"
            "    string value() { return \"target\"; }\n"
            "}\n");
        write(holder_src,
            "%new-style\n"
            "class AOTSiblingObjectDefaultHolder {\n"
            "    private { AOTSiblingObjectDefaultTarget target(); }\n"
            "    object getTarget() { return target; }\n"
            "}\n");
        write(trigger_src,
            "%new-style\n"
            "class AOTSiblingObjectDefaultTrigger {\n"
            "    int run() { return 1; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTSiblingObjectDefaultHolder h = new AOTSiblingObjectDefaultHolder();\n"
            "    h.getTarget();\n"
            "    printf(\"ok\\n\");\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string target_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, target_qo, target_src));
        assertTrue(is_file(target_qo), "object-default target compiles: " + target_out);

        string holder_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, holder_qo, holder_src));
        assertTrue(is_file(holder_qo), "object-default holder compiles against target metadata: " + holder_out);

        string trigger_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, trigger_qo, trigger_src));
        assertTrue(is_file(trigger_qo),
            "sibling preload resolves holder object default through target metadata: " + trigger_out);
        assertEq(-1, trigger_out.find("new-object default class"),
            "preload did not report an unresolved object-default class: " + trigger_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against sibling object-default metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s %s",
            env, qcc_bin, app, holder_qo, target_qo, trigger_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts sibling object defaults: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("ok\n", out, "linked executable constructs holder object default: " + out);
    }

    testResolvedConstructorDefaultClassImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-resolved-constructor-default";
        mkdir(qo_dir);
        string target_src = tmp_dir + "/resolved-default-target.qc";
        string holder_src = tmp_dir + "/resolved-default-holder.qc";
        string trigger_src = tmp_dir + "/resolved-default-trigger.qc";
        string target_qo = "";
        string holder_qo = "";
        string trigger_qo = qo_dir + "/resolved-default-trigger.qo";

        write(target_src,
            "%modern\n"
            "class AOTResolvedDefaultTarget {\n"
            "    string value() { return \"target\"; }\n"
            "}\n");
        write(holder_src,
            "%modern\n"
            "class AOTResolvedDefaultHolder {\n"
            "    private { object target; }\n"
            "    constructor(object target = new AOTResolvedDefaultTarget()) {\n"
            "        self.target = target;\n"
            "    }\n"
            "    object getTarget() { return target; }\n"
            "}\n");
        write(trigger_src,
            "%modern\n"
            "class AOTResolvedDefaultTrigger {\n"
            "    int run() { return 1; }\n"
            "}\n");
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string compile_out = run(sprintf(
            "%s %s -c --output-dir=%s --parse-option=PO_MODERN %s %s",
            env, qcc_bin, qo_dir, target_src, holder_src));
        foreach string raw_line in (compile_out.split("\n")) {
            int pos = raw_line.find(qo_dir);
            if (pos == -1) {
                continue;
            }
            string path = raw_line.substr(pos);
            if (raw_line.find("resolved_default_target_qc.qo") != -1) {
                target_qo = path;
            } else if (raw_line.find("resolved_default_holder_qc.qo") != -1) {
                holder_qo = path;
            }
        }
        assertTrue(is_file(target_qo), "batch compile emits resolved-default target: " + compile_out);
        assertTrue(is_file(holder_qo), "batch compile emits resolved-default holder: " + compile_out);

        string holder_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, holder_qo));
        assertTrue(holder_index.find("\"qore_path\": \"AOTResolvedDefaultTarget\"") != -1,
            "constructor default records its resolved sibling class import: " + holder_index);

        string trigger_out = run(sprintf(
            "%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, trigger_qo, trigger_src));
        assertTrue(is_file(trigger_qo),
            "a later incremental compile preloads the batch artifacts: " + trigger_out);
        assertEq(-1, trigger_out.find("new-object default class"),
            "preloading resolves the constructor default class from its recorded provider: " + trigger_out);
    }

    testStandaloneHashdeclTypeImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-hashdecl-type";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-hashdecl-provider.qo";
        string app = tmp_dir + "/hashdecl-type-import-app";

        write(consumer_src,
            "%new-style\n"
            "hash<AOTDeferredInfo> sub aot_hashdecl_passthrough(hash<AOTDeferredInfo> h) {\n"
            "    return h;\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "hashdecl AOTDeferredInfo {\n"
            "    string name;\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    hash<AOTDeferredInfo> h = <AOTDeferredInfo>{\"name\": \"hashdecl\"};\n"
            "    printf(\"%s\\n\", aot_hashdecl_passthrough(h).name);\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "hashdecl consumer compiles standalone before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"kind\": \"hashdecl\"") != -1,
            "consumer index records a hashdecl import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTDeferredInfo\"") != -1,
            "consumer index records AOTDeferredInfo as the required hashdecl import: " + consumer_index);
        assertTrue(consumer_index.find("\"flags\": 0") != -1,
            "hashdecl type import is required, not optional: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_HASHDECL_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required hashdecl provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1 && missing_out.find("AOTDeferredInfo") != -1,
            "qo-link diagnostic names the missing hashdecl: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "hashdecl provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded hashdecl metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone hashdecl type imports: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("hashdecl\n", out, "linked executable resolves hashdecl type import: " + out);
    }

    testStandaloneHashdeclImpliedConstructorImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-hashdecl-constructor";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-hashdecl-constructor-provider.qo";
        string app = tmp_dir + "/hashdecl-constructor-import-app";

        write(consumer_src,
            "%new-style\n"
            "hash<AOTDeferredConstructInfo> sub aot_make_hashdecl_constructor() {\n"
            "    hash<AOTDeferredConstructInfo> h();\n"
            "    h.name = \"constructed\";\n"
            "    return h;\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "hashdecl AOTDeferredConstructInfo {\n"
            "    string name;\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    printf(\"%s\\n\", aot_make_hashdecl_constructor().name);\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo),
            "hashdecl implied-constructor consumer compiles before provider exists: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTDeferredConstructInfo\"") != -1,
            "consumer index records the deferred hashdecl import: " + consumer_index);
        assertTrue(consumer_index.find("\"kind\": \"hashdecl\"") != -1,
            "consumer index marks the deferred hashdecl import as hashdecl: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_HASHDECL_CTOR_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required hashdecl constructor provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTDeferredConstructInfo") != -1,
            "qo-link diagnostic names the missing hashdecl constructor provider: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "hashdecl constructor provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded hashdecl constructor metadata: "
            + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred hashdecl implied constructor: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("constructed\n", out, "linked executable resolves deferred hashdecl constructor: " + out);
    }

    testStandaloneStaticMethodImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-method";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-static-provider.qo";
        string app = tmp_dir + "/static-method-import-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTStaticConsumer {\n"
            "    auto run() { return AOTStaticProvider::message(\"call\"); }\n"
            "    nothing runNoop() { return AOTStaticProvider::noop(); }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTStaticProvider {\n"
            "    static string message(string value) { return \"static-\" + value; }\n"
            "    static noop() {}\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTStaticConsumer c = new AOTStaticConsumer();\n"
            "    c.runNoop();\n"
            "    printf(\"%s\\n\", c.run());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "static-method consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticProvider::message\"") != -1,
            "consumer index records the deferred static method import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_STATIC_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required static method provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTStaticProvider::message") != -1,
            "qo-link diagnostic names the missing static method: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static method provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded static method metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone static method import: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("static-call\n", out, "linked executable resolves deferred static method call: " + out);
    }

    testStandaloneStaticMethodCallReferenceImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-method-callref";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-static-callref-provider.qo";
        string app = tmp_dir + "/static-callref-import-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTStaticCallRefConsumer {\n"
            "    string run() {\n"
            "        code c = \\AOTStaticCallRefProvider::message();\n"
            "        return c(\"ref\");\n"
            "    }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTStaticCallRefProvider {\n"
            "    static string message(string value) { return \"callref-\" + value; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTStaticCallRefConsumer c = new AOTStaticCallRefConsumer();\n"
            "    printf(\"%s\\n\", c.run());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo),
            "static-method callref consumer compiles before provider exists: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticCallRefProvider::message\"") != -1,
            "consumer index records the deferred static method callref import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_STATIC_CALLREF_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required static callref provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTStaticCallRefProvider::message") != -1,
            "qo-link diagnostic names the missing static callref method: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static callref provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded static callref metadata: "
            + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone static method callref: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("callref-ref\n", out, "linked executable resolves deferred static method callref: " + out);
    }

    testStandaloneStaticMemberImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-member";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-static-member-provider.qo";
        string app = tmp_dir + "/static-member-import-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTStaticMemberConsumer {\n"
            "    string run() {\n"
            "        AOTStaticMemberProvider::StaticText = AOTStaticMemberProvider::StaticText + \"-set\";\n"
            "        AOTMemberNS::NSVar = AOTMemberNS::NSVar + \"-set\";\n"
            "        return AOTStaticMemberProvider::StaticConst + \":\""
            " + AOTStaticMemberProvider::StaticText + \":\""
            " + AOTMemberNS::NSConst + \":\" + AOTMemberNS::NSVar;\n"
            "    }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "public namespace AOTMemberNS {\n"
            "    public const NSConst = \"ns-const\";\n"
            "    public our string NSVar;\n"
            "}\n"
            "class AOTStaticMemberProvider {\n"
            "    public {\n"
            "        const StaticConst = \"class-const\";\n"
            "        static string StaticText = \"class-var\";\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTMemberNS::NSVar = \"ns-var\";\n"
            "    AOTStaticMemberConsumer c = new AOTStaticMemberConsumer();\n"
            "    printf(\"%s\\n\", c.run());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "static-member consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticMemberProvider::StaticConst\"") != -1,
            "consumer index records the deferred class constant import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticMemberProvider::StaticText\"") != -1,
            "consumer index records the deferred static var import: " + consumer_index);
        assertTrue(consumer_index.find("\"kind\": \"static_var\"") != -1,
            "consumer index marks deferred static vars as static_var imports: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTMemberNS::NSConst\"") != -1,
            "consumer index records the deferred namespace constant import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTMemberNS::NSVar\"") != -1,
            "consumer index records the deferred namespace global import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_STATIC_MEMBER_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required static-member providers: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTStaticMemberProvider::StaticText") != -1,
            "qo-link diagnostic names a missing static member: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static-member provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded static-member metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone static-member imports: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("class-const:class-var-set:ns-const:ns-var-set\n", out,
            "linked executable resolves deferred static members and scoped globals: " + out);
    }

    testInheritedStaticMemberAliases() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-inherited-static-member";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string base_src = tmp_dir + "/base.qc";
        string child_src = tmp_dir + "/child.qc";
        string builtin_consumer_src = tmp_dir + "/builtin-consumer.qc";
        string builtin_child_src = tmp_dir + "/builtin-child.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string base_qo = qo_dir + "/base.qo";
        string child_qo = qo_dir + "/child.qo";
        string builtin_consumer_qo = qo_dir + "/builtin-consumer.qo";
        string builtin_child_qo = qo_dir + "/builtin-child.qo";
        string main_qo = qo_dir + "/main.qo";
        string agg = tmp_dir + "/inherited-static-member-agg.qo";
        string builtin_agg = tmp_dir + "/inherited-builtin-static-method-agg.qo";
        string app = tmp_dir + "/inherited-static-member-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTInheritedAliasConsumer {\n"
            "    static string run() {\n"
            "        AOTInheritedAliasChild::BaseVar = AOTInheritedAliasChild::BaseVar + \"-set\";\n"
            "        return AOTInheritedAliasChild::BaseConst + \":\""
            " + AOTInheritedAliasChild::BaseVar + \":\""
            " + AOTInheritedAliasChild::label(\"call\");\n"
            "    }\n"
            "}\n");
        write(base_src,
            "%new-style\n"
            "class AOTInheritedAliasBase {\n"
            "    public {\n"
            "        const BaseConst = \"base-const\";\n"
            "        static string BaseVar;\n"
            "    }\n"
            "    static string label(string value) { return \"base-\" + value; }\n"
            "}\n");
        write(child_src,
            "%new-style\n"
            "class AOTInheritedAliasChild inherits AOTInheritedAliasBase {\n"
            "}\n");
        write(builtin_consumer_src,
            "%new-style\n"
            "class AOTBuiltinInheritedAliasConsumer {\n"
            "    static auto run(binary b) {\n"
            "        return AOTBuiltinInheritedAliasChild::deserialize(b);\n"
            "    }\n"
            "}\n");
        write(builtin_child_src,
            "%new-style\n"
            "class AOTBuiltinInheritedAliasChild inherits Serializable {\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTInheritedAliasChild::BaseVar = \"base-var\";\n"
            "    printf(\"%s\\n\", AOTInheritedAliasConsumer::run());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "inherited-alias consumer compiles before provider exists: "
            + consumer_out);

        string base_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, base_qo, base_src));
        assertTrue(is_file(base_qo), "inherited-alias base provider compiles: " + base_out);

        string child_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, child_qo, child_src));
        assertTrue(is_file(child_qo), "inherited-alias child provider compiles: " + child_out);

        string child_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, child_qo));
        assertTrue(child_index.find("\"qore_path\": \"AOTInheritedAliasChild::BaseConst\"") != -1,
            "child index provides inherited class constant alias: " + child_index);
        assertTrue(child_index.find("\"qore_path\": \"AOTInheritedAliasChild::BaseVar\"") != -1,
            "child index provides inherited static var alias: " + child_index);
        assertTrue(child_index.find("\"qore_path\": \"AOTInheritedAliasChild::label(string)\"") != -1,
            "child index provides inherited static method alias: " + child_index);
        assertTrue(child_index.find("\"abi_kind\": \"inherited_alias\"") != -1,
            "child index marks inherited alias records: " + child_index);

        string builtin_consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, builtin_consumer_qo, builtin_consumer_src));
        assertTrue(is_file(builtin_consumer_qo), "builtin inherited-alias consumer compiles before provider exists: "
            + builtin_consumer_out);

        string builtin_child_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, builtin_child_qo, builtin_child_src));
        assertTrue(is_file(builtin_child_qo), "builtin inherited-alias child provider compiles: "
            + builtin_child_out);

        string builtin_child_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, builtin_child_qo));
        assertTrue(builtin_child_index.find("\"qore_path\": \"AOTBuiltinInheritedAliasChild::deserialize(") != -1,
            "child index provides inherited builtin static method aliases: " + builtin_child_index);
        assertTrue(builtin_child_index.find("\"abi_kind\": \"inherited_alias\"") != -1,
            "child index marks inherited builtin aliases: " + builtin_child_index);

        string builtin_linkcheck_out = run(sprintf("%s %s --link-qo"
            " --aggregate-symbol=AOT_INHERITED_BUILTIN_ALIAS -o %s %s %s",
            env, qcc_bin, builtin_agg, builtin_consumer_qo, builtin_child_qo));
        assertTrue(is_file(builtin_agg), "qo-link accepts inherited builtin static method aliases: "
            + builtin_linkcheck_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against inherited aliases: " + main_out);

        string linkcheck_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_INHERITED_ALIAS"
            " -o %s %s %s %s %s", env, qcc_bin, agg, consumer_qo, child_qo, base_qo, main_qo));
        assertTrue(is_file(agg), "qo-link accepts inherited static member aliases: " + linkcheck_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s %s",
            env, qcc_bin, app, consumer_qo, child_qo, base_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts inherited aliases: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("base-const:base-var-set:base-call\n", out,
            "linked executable resolves inherited aliases: " + out);
    }

    testStandaloneDeferredSwitchConstantImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-switch-constants";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-switch-constant-provider.qo";
        string app = tmp_dir + "/switch-constant-import-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTSwitchConstantClient {\n"
            "    string check(string v) {\n"
            "        switch (v) {\n"
            "            case AOTSwitchBareRep:\n"
            "                return \"bare\";\n"
            "            case AOTSwitchConstantProcess::ClassRep:\n"
            "                return \"class\";\n"
            "        }\n"
            "        return AOTSwitchConstantProcess::StaticText;\n"
            "    }\n"
            "    list<string> frames() {\n"
            "        return (AOTSwitchBareRep, AOTSwitchConstantProcess::ClassRep);\n"
            "    }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "const AOTSwitchBareRep = \"REP\";\n"
            "class AOTSwitchConstantProcess {\n"
            "    public {\n"
            "        const ClassRep = \"CREP\";\n"
            "        static string StaticText = \"fallback\";\n"
            "    }\n"
            "    private { AOTSwitchConstantClient client; }\n"
            "    string marker() { return AOTSwitchBareRep; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTSwitchConstantClient c = new AOTSwitchConstantClient();\n"
            "    printf(\"%s:%s:%s\\n\", c.check(\"REP\"), c.check(\"CREP\"), c.frames().join(\",\"));\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "switch-constant consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTSwitchBareRep\"") != -1,
            "consumer index records the deferred bare constant import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTSwitchConstantProcess::ClassRep\"") != -1,
            "consumer index records the deferred class constant import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_SWITCH_CONST_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required switch constant providers: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTSwitchConstantProcess::ClassRep") != -1,
            "qo-link diagnostic names a missing switch constant: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "switch-constant provider compiles with consumer preload: "
            + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against switch-constant metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred switch constants: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("bare:class:REP,CREP\n", out,
            "linked executable resolves deferred switch and frame constants: " + out);
    }

    testStaticMemberConstantInitializerImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-const-init";
        mkdir(qo_dir);
        string base_src = tmp_dir + "/base.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string base_qo = qo_dir + "/base.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-static-const-init-provider.qo";
        string app = tmp_dir + "/static-const-init-app";

        write(base_src,
            "%new-style\n"
            "class AOTConstInitBase {\n"
            "    public {\n"
            "        const ProfileMap = {\n"
            "            \"provider\": AOTConstInitProvider::ProfileOptions,\n"
            "        };\n"
            "    }\n"
            "    string getKind() { return ProfileMap.provider.kind; }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTConstInitProvider inherits AOTConstInitBase {\n"
            "    public {\n"
            "        const ProfileOptions = {\n"
            "            \"kind\": \"profile\",\n"
            "        };\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTConstInitProvider p = new AOTConstInitProvider();\n"
            "    printf(\"%s\\n\", p.getKind());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string base_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, base_qo, base_src));
        assertTrue(is_file(base_qo), "static constant initializer compiles before provider exists: "
            + base_out);

        string base_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, base_qo));
        assertTrue(base_index.find("\"qore_path\": \"AOTConstInitProvider::ProfileOptions\"") != -1,
            "constant initializer index records deferred static constant import: " + base_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_STATIC_CONST_INIT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, base_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without static constant initializer provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTConstInitProvider::ProfileOptions") != -1,
            "qo-link diagnostic names missing static constant initializer provider: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static constant initializer provider compiles against base: "
            + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against static constant initializer metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, base_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred static constant initializer: "
            + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("profile\n", out, "linked executable resolves deferred static constant initializer: " + out);
    }

    testPendingStaticConstantBaseConstructorArgs() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-pending-const-bca";
        mkdir(qo_dir);
        string base_src = tmp_dir + "/base.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string child_src = tmp_dir + "/child.qc";
        string main_src = tmp_dir + "/main.qr";
        string base_qo = qo_dir + "/base.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string child_qo = qo_dir + "/child.qo";
        string main_qo = qo_dir + "/main.qo";
        string app = tmp_dir + "/pending-const-bca-app";

        write(base_src,
            "%new-style\n"
            "class AOTPendingConstBcaBase {\n"
            "    private { string type; }\n"
            "    public {\n"
            "        const BaseMetadata = AOTPendingConstBcaProvider::SeedMetadata + {\n"
            "            \"base\": { \"name\": \"base\" },\n"
            "        };\n"
            "    }\n"
            "    private constructor(string type, hash<string, hash<auto>> metadata) {\n"
            "        self.type = type;\n"
            "    }\n"
            "    constructor() { self.type = \"base\"; }\n"
            "    string getType() { return type; }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTPendingConstBcaProvider {\n"
            "    public {\n"
            "        const SeedMetadata = {\n"
            "            \"seed\": { \"name\": \"seed\" },\n"
            "        };\n"
            "    }\n"
            "}\n");
        write(child_src,
            "%new-style\n"
            "class AOTPendingConstBcaChild inherits AOTPendingConstBcaBase {\n"
            "    public {\n"
            "        const ChildMetadata = AOTPendingConstBcaBase::BaseMetadata + {\n"
            "            \"child\": { \"name\": \"child\" },\n"
            "        };\n"
            "    }\n"
            "    constructor() : AOTPendingConstBcaBase(\"child\", ChildMetadata) {}\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTPendingConstBcaChild c = new AOTPendingConstBcaChild();\n"
            "    printf(\"%s\\n\", c.getType());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string base_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, base_qo, base_src));
        assertTrue(is_file(base_qo), "base compiles before pending constant provider exists: " + base_out);

        string base_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, base_qo));
        assertTrue(base_index.find("\"qore_path\": \"AOTPendingConstBcaProvider::SeedMetadata\"") != -1,
            "base index records pending static constant dependency: " + base_index);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "provider compiles after pending base: " + provider_out);

        string child_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, child_qo, child_src));
        assertTrue(is_file(child_qo),
            "child compiles with pending base constant in typed base constructor args: " + child_out);
        assertEq(-1, child_out.find("constructor(string, nothing)"),
            "pending static constant is not exposed as NOTHING during overload resolution: " + child_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against pending constant BCA metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s %s",
            env, qcc_bin, app, base_qo, provider_qo, child_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts pending constant BCA graph: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("child\n", out, "linked executable resolves pending static constants in BCA: " + out);
    }

    testStaticMemberVariableInitializerImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-var-init";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-static-var-init-provider.qo";
        string app = tmp_dir + "/static-var-init-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTStaticVarInitConsumer {\n"
            "    public {\n"
            "        static string FromConst = AOTStaticVarInitProvider::SeedConst;\n"
            "        static string FromVar = AOTStaticVarInitProvider::SeedVar;\n"
            "    }\n"
            "    string get() { return FromConst + \":\" + FromVar; }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTStaticVarInitProvider {\n"
            "    public {\n"
            "        const SeedConst = \"const-seed\";\n"
            "        static string SeedVar = \"var-seed\";\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTStaticVarInitConsumer c = new AOTStaticVarInitConsumer();\n"
            "    printf(\"%s\\n\", c.get());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "static-var initializer consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticVarInitProvider::SeedConst\"") != -1,
            "static-var initializer index records deferred class constant import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticVarInitProvider::SeedVar\"") != -1,
            "static-var initializer index records deferred static var import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_STATIC_VAR_INIT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without static-var initializer provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTStaticVarInitProvider::SeedVar") != -1,
            "qo-link diagnostic names missing static-var initializer provider: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static-var initializer provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against static-var initializer metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred static-var initializer: "
            + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("const-seed:var-seed\n", out,
            "linked executable resolves deferred static-var initializer: " + out);
    }

    testStaticMemberObjectInitializerImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-static-object-init";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-static-object-init-provider.qo";
        string app = tmp_dir + "/static-object-init-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTStaticObjectInitConsumer {\n"
            "    private { static AOTStaticObjectInitProvider provider(); }\n"
            "    string get() { return provider.value(); }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTStaticObjectInitProvider {\n"
            "    string value() { return \"object-init\"; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTStaticObjectInitConsumer c = new AOTStaticObjectInitConsumer();\n"
            "    printf(\"%s\\n\", c.get());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "static-object initializer consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTStaticObjectInitProvider\"") != -1,
            "static-object initializer index records deferred class import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_STATIC_OBJECT_INIT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without static-object initializer provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTStaticObjectInitProvider") != -1,
            "qo-link diagnostic names missing static-object initializer provider: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "static-object initializer provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against static-object initializer metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred static-object initializer: "
            + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("object-init\n", out,
            "linked executable resolves deferred static-object initializer: " + out);
    }

    testReflectionClassInitializerImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-reflection-class-init";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-reflection-class-provider.qo";
        string app = tmp_dir + "/reflection-class-init-app";

        write(consumer_src,
            "%new-style\n"
            "%requires reflection\n"
            "class AOTReflectionClassInitConsumer {\n"
            "    private {\n"
            "        static Class provider = Class::forName(\"AOTReflectionClassInitProvider\");\n"
            "        const ProviderMap = {\"provider\": Class::forName(\"AOTReflectionClassInitProvider\")};\n"
            "    }\n"
            "    string get() {\n"
            "        Class map_provider = ProviderMap{\"provider\"};\n"
            "        return provider.getPathName() + \":\" + map_provider.getPathName();\n"
            "    }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTReflectionClassInitProvider {\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "%requires reflection\n"
            "int sub main() {\n"
            "    AOTReflectionClassInitConsumer c = new AOTReflectionClassInitConsumer();\n"
            "    printf(\"%s\\n\", c.get());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "reflection class initializer consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTReflectionClassInitProvider\"") != -1,
            "reflection class initializer index records deferred class import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_REFLECTION_CLASS_INIT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without reflection class initializer provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTReflectionClassInitProvider") != -1,
            "qo-link diagnostic names missing reflection class initializer provider: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "reflection class initializer provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against reflection class initializer metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts deferred reflection class initializer: "
            + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("AOTReflectionClassInitProvider:AOTReflectionClassInitProvider\n", out,
            "linked executable resolves deferred reflection class initializer: " + out);
    }

    testStandaloneConstructorImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-constructor";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-constructor-provider.qo";
        string app = tmp_dir + "/constructor-import-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTConstructorConsumer {\n"
            "    auto make() { return new AOTConstructorProvider(\"constructed\"); }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTConstructorProvider {\n"
            "    private { string value; }\n"
            "    constructor(string value) { self.value = value; }\n"
            "    string getValue() { return value; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTConstructorConsumer c = new AOTConstructorConsumer();\n"
            "    object p = c.make();\n"
            "    printf(\"%s\\n\", p.getValue());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "constructor consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTConstructorProvider\"") != -1,
            "consumer index records the deferred constructor class import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_CTOR_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required constructor provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTConstructorProvider") != -1,
            "qo-link diagnostic names the missing constructor class: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "constructor provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded constructor metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone constructor import: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("constructed\n", out, "linked executable resolves deferred constructor call: " + out);
    }

    #! The first file names a class that only the second file declares (qore#7473).
    testPerFileClassSignature() {
        TmpDir tmp = initDirs();
        string src_a = "class First { public { *Later peer; list<Later> peers; "
            "*NS::Peer other; *hash<NS::Info> data; } *Later typed(*Later p) { return p; } }\n";
        string src_b = "namespace NS { class Peer {} hashdecl Info { int n; } }\n"
            + "class Later { public { *First peer; } }\n";
        write(tmp_dir + "/first.q", "%modern\n" + src_a);
        write(tmp_dir + "/later.q", "%modern\n" + src_b);
        string peer = src_a + src_b + "string sub accept(First f) { return \"accepted\"; }";
        write(tmp_dir + "/main.q", "%modern\n%no-child-restrictions\nsub main() { "
            + sprintf("Program p(PO_NEW_STYLE); p.parse(%y, \"runtime\"); ", peer)
            + "printf(\"%s\\n\", p.callFunction(\"accept\", new First())); }\n");
        string obj = tmp_dir + "/obj";
        mkdir(obj);
        foreach string stem in ("first", "later", "main") {
            string path = obj + "/" + stem + ".qo";
            string out = run(sprintf("%s %s -c -L %s -o %s %s/%s.q", env, TestInterpreter::require_qcc_compiler(), obj, path, tmp_dir, stem));
            assertTrue(is_file(path), stem + " compiles: " + out);
        }
        string app = tmp_dir + "/linked";
        string out = run(sprintf("%s %s -o %s %s/first.qo %s/later.qo %s/main.qo", env, TestInterpreter::require_qcc_compiler(), app,
            obj, obj, obj));
        assertTrue(is_file(app), "objects link: " + out);
        assertEq("accepted\n", runProgram(env + " " + app + " -b", "the linked executable"));
    }

    testDeferredClassReturn() {
        TmpDir tmp = initDirs();
        string obj = tmp_dir + "/obj";
        mkdir(obj);
        write(tmp_dir + "/first.qc", "%modern
public Later sub required(object o) { return o; }
public *Later sub optional(object o) { return o; }
public *Later sub absent(*object o) { return o; }
public class Maker { Later give(object o) { return o; } }
public object sub viaClosure(object o) {
    code f = Later sub (object a) { return a; };
    return f(o);
}
");
        write(tmp_dir + "/later.qc", "%modern
public class Later { int get() { return 41; } }
public class Child inherits Later { int get() { return 42; } }
public class Other { int get() { return 73; } }
");
        write(tmp_dir + "/main.qc", "%modern
int sub main() {
    Maker m();
    foreach object o in (new Later(), new Child(), new Other()) {
        try { printf(\"%d\\n\", required(o).get()); } catch (hash<ExceptionInfo> ex) { printf(\"%s\\n\", ex.err); }
        try { printf(\"%d\\n\", optional(o).get()); } catch (hash<ExceptionInfo> ex) { printf(\"%s\\n\", ex.err); }
        try { printf(\"%d\\n\", m.give(o).get()); } catch (hash<ExceptionInfo> ex) { printf(\"%s\\n\", ex.err); }
        try { printf(\"%d\\n\", viaClosure(o).get()); } catch (hash<ExceptionInfo> ex) { printf(\"%s\\n\", ex.err); }
    }
    printf(\"nothing %d\\n\", absent(NOTHING) === NOTHING);
    return 0;
}
main();
");
        string manifest = tmp_dir + "/manifest";
        write(manifest, "format=1\nclass\tLater\t" + tmp_dir + "/later.qc\n");
        string qcc = TestInterpreter::require_qcc_compiler();
        foreach string stem in ("first", "later", "main") {
            string path = obj + "/" + stem + ".qo";
            string out = run(sprintf("%s %s -c -L %s %s -o %s %s/%s.qc", env, qcc, obj,
                stem == "first" ? "--source-symbol-manifest=" + manifest : "", path, tmp_dir, stem));
            assertTrue(is_file(path), stem + " compiles: " + out);
        }
        string app = tmp_dir + "/linked";
        string out = run(sprintf("%s %s -o %s %s/first.qo %s/later.qo %s/main.qo", env, qcc, app, obj, obj, obj));
        assertTrue(is_file(app), "objects link: " + out);
        assertEq("41\n41\n41\n41\n42\n42\n42\n42\nRUNTIME-TYPE-ERROR\nRUNTIME-TYPE-ERROR\n"
            "RUNTIME-TYPE-ERROR\nRUNTIME-TYPE-ERROR\nnothing 1\n",
            runProgram(env + " " + app + " -b", "the linked executable"));
    }

    testDeferredCompoundTypes() {
        TmpDir tmp = initDirs();
        string obj = tmp_dir + "/obj";
        mkdir(obj);
        string first_src = "%modern
public union<Later, int> sub unionRet(object o) { return o; }
public *union<Later, int> sub optRet(object o) { return o; }
public list<union<Later, int>> sub nestedRet(list<object> o) { return o; }
public bool sub instConst() { return {} instanceof hash<LaterHD>; }
public list<Later> sub castList(list<object> o) { return cast<list<Later>>(o); }
public int sub acceptLater(Later o) { return o.get(); }
public int sub dispatchLater(*object o) { return acceptLater(o); }
public class Peer { int get() { return 93; } }
public object sub defaultCast(object o = cast<Later>(new Peer())) { return o; }
";
        write(tmp_dir + "/first.qc", first_src);
        string later_src = "%modern
public class Later { int get() { return 41; } }
public class Child inherits Later { int get() { return 42; } }
public class Other { int get() { return 73; } }
public hashdecl LaterHD { int val = 17; }
";
        write(tmp_dir + "/later.qc", later_src);
        string main_src = "%modern
int sub main() {
    printf(\"instance %y\\n\", instConst());
    try { printf(\"default %d\\n\", defaultCast().get()); }
    catch (hash<ExceptionInfo> ex) { printf(\"default %s\\n\", ex.err); }
    foreach object o in (new Later(), new Child(), new Other()) {
        try { printf(\"union %d\\n\", unionRet(o).get()); }
        catch (hash<ExceptionInfo> ex) { printf(\"union %s\\n\", ex.err); }
        try { printf(\"opt %d\\n\", optRet(o).get()); }
        catch (hash<ExceptionInfo> ex) { printf(\"opt %s\\n\", ex.err); }
        try { printf(\"nested %d\\n\", nestedRet((o,))[0].get()); }
        catch (hash<ExceptionInfo> ex) { printf(\"nested %s\\n\", ex.err); }
        try { printf(\"list %d\\n\", castList((o,))[0].get()); }
        catch (hash<ExceptionInfo> ex) { printf(\"list %s\\n\", ex.err); }
        try { printf(\"dispatch %d\\n\", dispatchLater(o)); }
        catch (hash<ExceptionInfo> ex) { printf(\"dispatch %s\\n\", ex.err); }
    }
    return 0;
}
main();
";
        write(tmp_dir + "/main.qc", main_src);
        string manifest = tmp_dir + "/manifest";
        write(manifest, "format=1\nclass\tLater\t" + tmp_dir + "/later.qc\n"
            "hashdecl\tLaterHD\t" + tmp_dir + "/later.qc\n");
        string qcc = TestInterpreter::require_qcc_compiler();
        foreach string stem in ("first", "later", "main") {
            string path = obj + "/" + stem + ".qo";
            string out = run(sprintf("%s %s -c -L %s %s -o %s %s/%s.qc", env, qcc, obj,
                stem == "first" ? "--source-symbol-manifest=" + manifest : "", path, tmp_dir, stem));
            assertTrue(is_file(path), stem + " compiles: " + out);
        }
        string app = tmp_dir + "/linked";
        string out = run(sprintf("%s %s -o %s %s/first.qo %s/later.qo %s/main.qo", env, qcc, app, obj, obj, obj));
        assertTrue(is_file(app), "objects link: " + out);
        write(tmp_dir + "/all.q", later_src + first_src + main_src);
        string expected = runProgram(env + " " + qore_bin + " -b --exec-mode=ast " + tmp_dir + "/all.q",
            "source with all declarations");
        assertEq(expected, runProgram(env + " " + app + " -b", "the linked executable"));

        # The AST rejects this return at parse time. A separately compiled unit that does not yet know
        # the hashdecl must not publish the empty hash as a substitute for the checked call.
        write(tmp_dir + "/empty.qc", "%modern\npublic hash<LaterHD> sub makeHD() { return {}; }\n");
        string qo = obj + "/empty.qo";
        out = run(sprintf("%s %s -c --source-symbol-manifest=%s -o %s %s/empty.qc", env, qcc, manifest, qo, tmp_dir));
        assertTrue(is_file(qo), "empty hash provider compiles: " + out);
        string index = run(sprintf("%s %s --dump-index-json %s", env, qcc, qo));
        bool found = False;
        foreach string line in (index.split("\n")) {
            if (line.find("\"qore_path\": \"makeHD()\"") >= 0 && line.find("\"abi_kind\": \"qore_fast_v1\"") >= 0) {
                found = True;
                assertTrue(line.find("\"aggregate_return_kind\": 0") >= 0, line);
            }
        }
        assertTrue(found, "makeHD fast entry appears in the index");
    }

    testStandaloneCastImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-cast";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-cast-provider.qo";
        string app = tmp_dir + "/cast-import-app";

        write(consumer_src,
            "%new-style\n"
            "auto sub aot_cast_provider(object o) {\n"
            "    return cast<AOTCastProvider>(o);\n"
            "}\n"
            "auto sub aot_optional_provider(*object o) {\n"
            "    return cast<*AOTCastProvider>(o);\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTCastProvider {\n"
            "    private { string value; }\n"
            "    constructor(string value) { self.value = value; }\n"
            "    string getValue() { return value; }\n"
            "}\n"
            "class AOTCastChild inherits AOTCastProvider {\n"
            "    constructor() : AOTCastProvider(\"child\") {}\n"
            "}\n"
            "class AOTCastOther {\n"
            "    string getValue() { return \"other\"; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    object p = new AOTCastProvider(\"casted\");\n"
            "    object c = aot_cast_provider(p);\n"
            "    printf(\"%s\\n\", c.getValue());\n"
            "    object child = new AOTCastChild();\n"
            "    printf(\"%s %s %s\\n\", aot_cast_provider(child).getValue(),\n"
            "        aot_optional_provider(p).getValue(), aot_optional_provider(child).getValue());\n"
            "    object other = new AOTCastOther();\n"
            "    try { printf(\"%s\\n\", aot_cast_provider(other).getValue()); }\n"
            "    catch (hash<ExceptionInfo> ex) { printf(\"%s\\n\", ex.err); }\n"
            "    try { printf(\"%s\\n\", aot_optional_provider(other).getValue()); }\n"
            "    catch (hash<ExceptionInfo> ex) { printf(\"%s\\n\", ex.err); }\n"
            "    printf(\"nothing %d\\n\", aot_optional_provider(NOTHING) === NOTHING);\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "cast consumer compiles before provider exists: " + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTCastProvider\"") != -1,
            "consumer index records the deferred cast class import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_CAST_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required cast provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTCastProvider") != -1,
            "qo-link diagnostic names the missing cast class: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "cast provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded cast provider metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone cast import: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("casted\nchild casted child\nRUNTIME-CAST-ERROR\nRUNTIME-CAST-ERROR\nnothing 1\n",
            out, "linked executable resolves deferred cast class: " + out);
    }

    testStandaloneImpliedConstructorImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-implied-constructor";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-implied-constructor-provider.qo";
        string app = tmp_dir + "/implied-constructor-import-app";

        write(consumer_src,
            "%new-style\n"
            "class AOTImpliedConstructorConsumer {\n"
            "    auto make() {\n"
            "        AOTImpliedConstructorProvider p(\"implied\");\n"
            "        return p;\n"
            "    }\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "class AOTImpliedConstructorProvider {\n"
            "    private { string value; }\n"
            "    constructor(string value) { self.value = value; }\n"
            "    string getValue() { return value; }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTImpliedConstructorConsumer c = new AOTImpliedConstructorConsumer();\n"
            "    object p = c.make();\n"
            "    printf(\"%s\\n\", p.getValue());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "implied constructor consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTImpliedConstructorProvider\"") != -1,
            "consumer index records the deferred implied-constructor class import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_IMPLIED_CTOR_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required implied-constructor provider: "
            + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTImpliedConstructorProvider") != -1,
            "qo-link diagnostic names the missing implied-constructor class: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "implied-constructor provider compiles: " + provider_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded implied-constructor metadata: "
            + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone implied-constructor import: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("implied\n", out, "linked executable resolves deferred implied-constructor class: " + out);
    }

    testStandaloneNamespacedSuffixImports() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-namespaced-suffix";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-namespaced-provider.qo";
        string full_agg = tmp_dir + "/full-namespaced-provider.qo";
        string app = tmp_dir + "/namespaced-suffix-import-app";

        write(consumer_src,
            "%new-style\n"
            "string sub aot_namespaced_suffix_consumer() {\n"
            "    return AOTLinkToken + \":\" + AOTNamespacedProvider::label() + \":\" + aotNamespacedFunction();\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "public namespace OMQ {\n"
            "const AOTLinkToken = \"ns\";\n"
            "namespace UserApi { namespace RbacModule { const AOTLinkToken = \"nested\"; } }\n"
            "class AOTNamespacedProvider {\n"
            "    static string label() { return AOTLinkToken; }\n"
            "}\n"
            "string sub aotNamespacedFunction() { return AOTNamespacedProvider::label(); }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    printf(\"%s\\n\", aot_namespaced_suffix_consumer());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "namespaced suffix consumer compiles before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"qore_path\": \"AOTLinkToken\"") != -1,
            "consumer index records the bare constant import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"AOTNamespacedProvider::label\"") != -1,
            "consumer index records the unqualified static method import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"aotNamespacedFunction\"") != -1,
            "consumer index records the unqualified function import: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_NAMESPACED_SUFFIX_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required namespaced providers: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1
                && missing_out.find("AOTLinkToken") != -1
                && missing_out.find("AOTNamespacedProvider::label") != -1
                && missing_out.find("aotNamespacedFunction") != -1,
            "qo-link diagnostic names missing namespaced suffix imports: " + missing_out);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "namespaced suffix provider compiles: " + provider_out);

        string full_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_NAMESPACED_SUFFIX_FULL"
            " -o %s %s %s", env, qcc_bin, full_agg, consumer_qo, provider_qo));
        assertTrue(is_file(full_agg), "qo-link resolves unique namespaced suffix providers: " + full_out);
        string full_map = File::readTextFile(full_agg + ".qolink.json");
        assertTrue(full_map.find("\"unresolved_imports\": []") != -1,
            "namespaced suffix qo-link has no unresolved imports: " + full_map);
        assertTrue(full_map.find("\"ambiguous_imports\": []") != -1,
            "namespaced suffix qo-link has no ambiguous imports: " + full_map);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against namespaced suffix metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts namespaced suffix imports: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("ns:ns:ns\n", out, "linked executable resolves namespaced suffix imports: " + out);
    }

    testStandaloneFunctionImport() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-function";
        mkdir(qo_dir);
        string consumer_src = tmp_dir + "/consumer.qc";
        string provider_src = tmp_dir + "/provider.qc";
        string main_src = tmp_dir + "/main.qr";
        string consumer_qo = qo_dir + "/consumer.qo";
        string provider_qo = qo_dir + "/provider.qo";
        string main_qo = qo_dir + "/main.qo";
        string missing_agg = tmp_dir + "/missing-function-provider.qo";
        string partial_agg = tmp_dir + "/partial-function-provider.qo";
        string full_agg = tmp_dir + "/full-function-provider.qo";
        string app = tmp_dir + "/function-import-app";

        write(consumer_src,
            "%new-style\n"
            "auto sub aot_deferred_call_message() {\n"
            "    return aot_function_provider();\n"
            "}\n");
        write(provider_src,
            "%new-style\n"
            "string sub aot_function_provider() {\n"
            "    return \"function\";\n"
            "}\n"
            "string sub aot_function_provider(string suffix) {\n"
            "    return \"function-\" + suffix;\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    printf(\"%s\\n\", aot_deferred_call_message());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "function consumer compiles standalone before provider exists: "
            + consumer_out);

        string consumer_index = run(sprintf("%s %s --dump-index-json %s", env, qcc_bin, consumer_qo));
        assertTrue(consumer_index.find("\"kind\": \"function\"") != -1,
            "consumer index records a function import: " + consumer_index);
        assertTrue(consumer_index.find("\"qore_path\": \"aot_function_provider\"") != -1,
            "consumer index records the bare function import: " + consumer_index);
        assertTrue(consumer_index.find("\"flags\": 0") != -1,
            "function import is required, not optional: " + consumer_index);

        string missing_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_FUNCTION_IMPORT_MISSING"
            " -o %s %s", env, qcc_bin, missing_agg, consumer_qo));
        assertTrue(!is_file(missing_agg), "qo-link fails without required function provider: " + missing_out);
        assertTrue(missing_out.find("unresolved import") != -1 && missing_out.find("aot_function_provider") != -1,
            "qo-link diagnostic names the missing function: " + missing_out);

        string partial_out = run(sprintf("%s %s --link-qo --allow-unresolved-imports"
            " --aggregate-symbol=AOT_FUNCTION_IMPORT_PARTIAL -o %s %s",
            env, qcc_bin, partial_agg, consumer_qo));
        assertTrue(is_file(partial_agg), "partial qo-link can carry unresolved required imports: "
            + partial_out);
        string partial_map = File::readTextFile(partial_agg + ".qolink.json");
        assertTrue(partial_map.find("\"allow_unresolved_imports\": true") != -1,
            "partial qo-link map records the unresolved-import policy: " + partial_map);
        assertTrue(partial_map.find("\"unresolved_imports\"") != -1
                && partial_map.find("aot_function_provider") != -1,
            "partial qo-link map records the carried function import: " + partial_map);

        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "function provider compiles: " + provider_out);

        string full_out = run(sprintf("%s %s --link-qo --aggregate-symbol=AOT_FUNCTION_IMPORT_FULL"
            " -o %s %s %s", env, qcc_bin, full_agg, consumer_qo, provider_qo));
        assertTrue(is_file(full_agg), "qo-link accepts overloads from the same provider source: " + full_out);
        string full_map = File::readTextFile(full_agg + ".qolink.json");
        assertTrue(full_map.find("\"ambiguous_imports\": []") != -1,
            "same-source overloads do not create ambiguous imports: " + full_map);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against preloaded function metadata: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, consumer_qo, provider_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts standalone function import: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("function\n", out, "linked executable resolves function import: " + out);
    }

    testSerializedConstructorFunctionCallPreload() {
        TmpDir tmp = initDirs();
        string qo_dir = tmp_dir + "/qo-bca-function";
        string isolated_dir = tmp_dir + "/qo-bca-isolated";
        mkdir(qo_dir);
        mkdir(isolated_dir);
        string provider_src = tmp_dir + "/provider.qc";
        string consumer_src = tmp_dir + "/consumer.qc";
        string probe_src = tmp_dir + "/probe.qc";
        string main_src = tmp_dir + "/main.qr";
        string provider_qo = qo_dir + "/provider.qo";
        string consumer_qo = qo_dir + "/consumer.qo";
        string isolated_consumer_qo = isolated_dir + "/consumer.qo";
        string probe_qo = tmp_dir + "/probe.qo";
        string main_qo = qo_dir + "/main.qo";
        string app = tmp_dir + "/bca-function-app";

        write(provider_src,
            "%new-style\n"
            "string sub aot_bca_function_provider() {\n"
            "    return \"bca-function\";\n"
            "}\n");
        write(consumer_src,
            "%new-style\n"
            "class AOTBcaFunctionBase {\n"
            "    public { string value; }\n"
            "    constructor(string value) { self.value = value; }\n"
            "}\n"
            "class AOTBcaFunctionConsumer inherits AOTBcaFunctionBase {\n"
            "    constructor() : AOTBcaFunctionBase(aot_bca_function_provider()) {}\n"
            "    string get() { return value; }\n"
            "}\n");
        write(probe_src,
            "%new-style\n"
            "class AOTBcaFunctionProbe {\n"
            "    string run() {\n"
            "        AOTBcaFunctionConsumer c = new AOTBcaFunctionConsumer();\n"
            "        return c.get();\n"
            "    }\n"
            "}\n");
        write(main_src,
            "%new-style\n"
            "int sub main() {\n"
            "    AOTBcaFunctionConsumer c = new AOTBcaFunctionConsumer();\n"
            "    printf(\"%s\\n\", c.get());\n"
            "    return 0;\n"
            "}\n"
            "main();\n");

        string qcc_bin = TestInterpreter::require_qcc_compiler();
        string provider_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, provider_qo, provider_src));
        assertTrue(is_file(provider_qo), "function provider compiles for constructor metadata: " + provider_out);

        string consumer_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, consumer_qo, consumer_src));
        assertTrue(is_file(consumer_qo), "consumer compiles with resolved constructor function call: "
            + consumer_out);

        string copy_out = run(sprintf("cp %s %s", consumer_qo, isolated_consumer_qo));
        assertTrue(is_file(isolated_consumer_qo), "isolated consumer copy created: " + copy_out);

        string probe_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, isolated_dir, probe_qo, probe_src));
        assertTrue(is_file(probe_qo),
            "preloading consumer defers missing serialized constructor function call: " + probe_out);

        string main_out = run(sprintf("%s %s -c -L %s --parse-option=PO_MODERN -o %s %s",
            env, qcc_bin, qo_dir, main_qo, main_src));
        assertTrue(is_file(main_qo), "main compiles against constructor metadata provider: " + main_out);

        string link_out = run(sprintf("%s %s -o %s %s %s %s",
            env, qcc_bin, app, provider_qo, consumer_qo, main_qo));
        assertTrue(is_file(app), "linked executable accepts constructor function call metadata: " + link_out);

        string out = runProgram(sprintf("%s %s", env, app), "the linked executable");
        assertEq("bca-function\n", out, "linked executable resolves constructor function call: " + out);
    }

    testPrelinkedCallDisableSwitch() {
        TmpDir tmp = initDirs();
        string src = tmp_dir + "/prelink.qr";
        string exe = tmp_dir + "/prelink";

        write(src,
            "%new-style\n"
            "class PrelinkDisableSmoke {\n"
            "    static int add(int a, int b) { return a + b; }\n"
            "}\n"
            "printf(\"%d\\n\", PrelinkDisableSmoke::add(2, 5));\n");

        string compile_out = run(sprintf("%s %s -o %s %s", env, TestInterpreter::require_qcc_compiler(), exe, src));
        assertTrue(is_file(exe), "compiled prelink smoke executable: " + compile_out);

        string out = run(sprintf("%s QORE_AOT_DISABLE_PRELINKED_CALLS=1 QORE_AOT_TRACE_LINK_RELOCS=1 %s",
            env, exe));
        assertTrue(out.find("7") != -1,
            "prelinked-call disable fallback preserves result: " + out);
        assertTrue(out.find("[qore-aot-prelink]") != -1,
            "prelinked-call trace reports fallback path: " + out);
    }
}
