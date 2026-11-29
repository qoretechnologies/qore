#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-directive.qtest, run with this directory (and possibly a directory of
# compiled library modules) in the module path, so that the modules here are library modules: this unrestricted code
# parses the source of code restricted only by its parse options into a Program, whose code adds a module directory to
# its own module path (ARGV[0] is this directory), and a module (ARGV[2]) is requested by its name as ARGV[1] says:
# - "requires", "try-module": by a %requires or %try-module directive of the restricted code, which prepends
#   ../program-creator-restrictions-tenant (not a directory of library code) to its module path;
# - "requires-path", "try-path": by the path ARGV[4] in a %requires or %try-module directive of the restricted code
#   (a source module, a separated module's directory or a compiled module);
# - "append": as "requires", but the restricted code appends the directory;
# - "spelling": as "requires", with another spelling of the directory;
# - "subdir": as "requires", with the subdirectory old/ of this directory of library code, which has an older copy of
#   PcrShadow;
# - "load-module": by this code, which loads the module into the Program whose code prepended the directory;
# - "fail": as "load-module", with the resolutions of the restrictions of the calling code failing (ARGV[4] of them,
#   debug builds only)
# - "shared": by a %requires directive of the restricted code, in two restricted Programs, one after the other;
# - "cross-tenant": as "shared", the second one with ../program-creator-restrictions-tenantb, which has a module of
#   the same name;
# - "host-inherit": by a %requires directive of a restricted Program that trusted code creates and parses, which
#   prepended ../program-creator-restrictions-host to its own module path: the restricted Program inherits it, and a
#   library module loaded for it searches it too
# prints the result for the restricted code, and which module this code gets when it loads the module named ARGV[3]
# (by default the module requested) by its name afterwards

%modern
%no-child-restrictions

string tenant_dir = ARGV[0] + DirSep + ".." + DirSep + "program-creator-restrictions-tenant";
string how = ARGV[1];
string name = ARGV[2];
string host_name = ARGV[3] ?? name;

#! the source of the restricted code that adds \a dir to its own module path
string sub source(string dir) {
    string src = sprintf("%%modern\n%%%s-module-path %y\n", how == "append" ? "append" : "prepend", dir);
    string get = sprintf("string sub get() { return call_function('%s::who'); }\n", name);
    switch (how) {
        case "try-module":
        case "try-path":
            return src + sprintf("%%try-module %s\n%%define PcrDirectiveFailed\n%%endtry\n"
                "string sub get() {\n%%ifdef PcrDirectiveFailed\n    return 'not loaded';\n%%else\n"
                "    return call_function('%s::who');\n%%endif\n}\n", how == "try-path" ? ARGV[4] : name, name);
        case "requires-path":
            return src + sprintf("%%requires %s\n", ARGV[4]) + get;
        case "load-module":
        case "fail":
            return src + get;
    }
    return src + sprintf("%%requires %s\n", name) + get;
}

#! parses the source of the restricted code in a new restricted Program and returns what its code gets
string sub restricted(string dir = tenant_dir) {
    Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    try {
        r.parse(source(dir), "restricted");
        if (how == "load-module") {
            r.loadModule(name);
        } else if (how == "fail") {
            call_function("dbg_fail_next_program_creation_restrictions", ARGV[4].toInt());
            on_exit call_function("dbg_fail_next_program_creation_restrictions", 0);
            r.loadModule(name);
        }
        return r.callFunction("get");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! trusted code that prepends the host's directory creates a restricted Program and parses the code there
string sub host_inherit() {
    Program h(PO_NEW_STYLE);
    h.parse(sprintf("%%modern\n%%prepend-module-path %y\n"
        "string sub run() {\n"
        "    Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);\n"
        "    try {\n"
        "        r.parse(\"%%modern\\n%%requires %s\\nstring sub get() { return call_function('%s::who'); }\\n\", "
        "'restricted');\n"
        "        return r.callFunction('get');\n"
        "    } catch (hash<ExceptionInfo> ex) {\n"
        "        return ex.err;\n"
        "    }\n"
        "}\n", ARGV[0] + DirSep + ".." + DirSep + "program-creator-restrictions-host", name, name), "host");
    return h.callFunction("run");
}

switch (how) {
    case "fail":
        if (!exists_function("dbg_fail_next_program_creation_restrictions")) {
            printf("skip\n");
            exit(0);
        }
        printf("restricted: %s\n", restricted());
        break;
    case "shared":
        printf("restricted: %s\n", restricted());
        printf("second: %s\n", restricted());
        break;
    case "cross-tenant":
        printf("restricted: %s\n", restricted());
        printf("second: %s\n", restricted(ARGV[0] + DirSep + ".." + DirSep + "program-creator-restrictions-tenantb"));
        break;
    case "spelling":
        printf("restricted: %s\n", restricted(tenant_dir + DirSep + ".." + DirSep
            + "program-creator-restrictions-tenant" + DirSep));
        break;
    case "subdir":
        printf("restricted: %s\n", restricted(ARGV[0] + DirSep + "old"));
        break;
    case "host-inherit":
        printf("restricted: %s\n", host_inherit());
        break;
    default:
        printf("restricted: %s\n", restricted());
        break;
}
try {
    load_module(host_name);
    printf("host: %s\n", call_function(host_name + "::who"));
} catch (hash<ExceptionInfo> ex) {
    printf("host: %s\n", ex.err);
}
