# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of aot-dependency-domains.qtest: a Program that disallows locale control loads an outer module that requires
# a module using it (qore#6351); arguments: the module to require (a name, or a path for a load outside the module
# path, which is not library code), its namespace and optionally "runtime" to load it with load_module() in the
# Program's code instead of %requires, "hook" to load it with load_module() after registering a callback with DdHook
# that loads the inner module, or "shadow" to load a copy of a module of the module path by its path and then that
# module by its name (the namespace) in another Program; a module is loaded once in a process, so each case runs in a
# process of its own

%modern
%no-child-restrictions

sub main() {
    string mod = ARGV[0];
    string ns = ARGV[1];
    # PO_NO_GUI: the modules with a conditional on it take its branch (DdCfN, DdCgO); DD_HOST_DEFINE does not reach a
    # module's Program (qore#5810), so DdHd does not take its branch
    Program p(PO_NEW_STYLE | PO_NO_LOCALE_CONTROL | PO_NO_GUI);
    p.define("DD_HOST_DEFINE", True);
    try {
        if (ARGV[2] == "hook") {
            # the Program's code registers a callback that DdHookMid runs while it is loaded as a dependency of the
            # module: the callback loads the inner module, which inherits the Program's restrictions in full
            # (qore#6351)
            p.parse("%requires DdHook
string sub f(string mod) {
    *hash<ExceptionInfo> hook_ex;
    DdHook::Hooks::reg(sub () { try { load_module(\"DdInner\"); } catch (hash<ExceptionInfo> ex) { hook_ex = ex; } });
    load_module(mod);
    if (hook_ex) {
        throw hook_ex.err, hook_ex.desc;
    }
    return call_function(\"DdInner::run\");
}", "load");
            printf("%s\n", p.callFunction("f", mod));
        } else if (ARGV[2] == "shadow") {
            # the module is a copy of a module in the module path, given by its path: restricted code cannot load it
            # under that module's name (qore#7908); the module of the module path is not replaced: it is not loaded
            # by the refused request, and a request by its name afterwards loads and runs it
            try {
                p.parse(sprintf("%%requires %s\nstring sub f() { return %s::run(); }", mod, ns), "load");
                printf("path: loaded\n");
            } catch (hash<ExceptionInfo> ex) {
                printf("path: %s: %s\n", ex.err, ex.desc);
            }
            printf("loaded after the refusal: %y\n", exists get_module_hash(){ns});
            Program by_name(PO_NEW_STYLE | PO_NO_LOCALE_CONTROL | PO_NO_GUI);
            by_name.parse(sprintf("%%requires %s\nstring sub f() { return %s::run(); }", ns, ns), "by name");
            printf("by name: %s\n", by_name.callFunction("f"));
            printf("file: %s\n", get_module_hash(){ns}.filename);
        } else if (ARGV[2] == "runtime") {
            p.parse("string sub f(string mod, string ns) { load_module(mod); return call_function(ns + \"::run\"); }",
                "load");
            printf("%s\n", p.callFunction("f", mod, ns));
        } else {
            p.parse(sprintf("%%requires %s\nstring sub f() { return %s::run(); }", mod, ns), "load");
            printf("%s\n", p.callFunction("f"));
        }
    } catch (hash<ExceptionInfo> ex) {
        # the error of a source module (a parse error for the locale control domain) and of an AOT module
        # (AOT-MODULE-RESTRICTED) differ; the inner module is refused for its use of locale control in both; any other
        # error is printed as it is
        if (ex.desc =~ /DdInner/ && (ex.err == "AOT-MODULE-RESTRICTED" || ex.desc =~ /LOCALE_CONTROL/)) {
            printf("refused: DdInner uses locale control\n");
        } else {
            printf("%s: %s\n", ex.err, ex.desc);
        }
    }
}

main();
