#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-directive.qtest, run with this directory in the module path, so that
# PcrShadow.qm is a library module: this unrestricted code parses the source of code restricted only by its parse
# options into a Program, whose code adds ../program-creator-restrictions-tenant, which is not a directory of library
# code, to its own module path (ARGV[0] is this directory), and a module that is there (ARGV[2]: PcrShadow, named after
# the library module, or PcrDirectiveOwn, a name of its own) is requested by its name as ARGV[1] says:
# - "requires", "try-module": by a %requires or %try-module directive of the restricted code;
# - "load-module": by this code, which loads the module into the Program;
# - "shared": by a %requires directive of the restricted code, in two restricted Programs, one after the other
# prints the result for the restricted code, and which module this code gets when it loads the module by its name
# afterwards (not for "shared")

%modern
%no-child-restrictions

string tenant_dir = ARGV[0] + DirSep + ".." + DirSep + "program-creator-restrictions-tenant";
string how = ARGV[1];
string name = ARGV[2];

#! the source of the restricted code
string sub source() {
    string src = sprintf("%%modern\n%%prepend-module-path %y\n", tenant_dir);
    string get = sprintf("string sub get() { return call_function('%s::who'); }\n", name);
    switch (how) {
        case "requires":
        case "shared":
            return src + sprintf("%%requires %s\n", name) + get;
        case "try-module":
            return src + sprintf("%%try-module %s\n%%define PcrDirectiveFailed\n%%endtry\n"
                "string sub get() {\n%%ifdef PcrDirectiveFailed\n    return 'not loaded';\n%%else\n"
                "    return call_function('%s::who');\n%%endif\n}\n", name, name);
        case "load-module":
            return src + get;
    }
    throw "UNKNOWN-LOAD", how;
}

#! parses the source of the restricted code in a new restricted Program and returns what its code gets
string sub restricted() {
    Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    try {
        r.parse(source(), "restricted");
        if (how == "load-module") {
            r.loadModule(name);
        }
        return r.callFunction("get");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

printf("restricted: %s\n", restricted());
if (how == "shared") {
    printf("second: %s\n", restricted());
} else {
    try {
        load_module(name);
        printf("host: %s\n", call_function(name + "::who"));
    } catch (hash<ExceptionInfo> ex) {
        printf("host: %s\n", ex.err);
    }
}
