#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-modules.qtest, run with this directory in the module path, so that
# PcrShadow.qm and PcrLoader.qm are library modules: code restricted only by its parse options loads a module of its
# own with the same name as PcrShadow by its path (../program-creator-restrictions-tenant/PcrShadow.qm, outside the
# module path), before the library module is loaded, in a Program of this unrestricted code (ARGV[1] "program") or
# through library code that loads the path that it gives (ARGV[1] "library-code"); prints the result of that load and
# which module this code gets when it loads the module by its name (ARGV[0] is this directory)

%modern
%no-child-restrictions
%requires PcrLoader

Program host(PO_NEW_STYLE);
Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
r.parse("%modern
%requires PcrLoader
string sub load(Program p, string path) {
    try {
        p.loadModule(path);
        return 'loaded';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub load_library(string path) {
    return PcrLoader::load_path(path);
}
", "restricted");

string path = ARGV[0] + DirSep + ".." + DirSep + "program-creator-restrictions-tenant" + DirSep + "PcrShadow.qm";
printf("restricted load: %s\n", ARGV[1] == "library-code"
    ? r.callFunction("load_library", path)
    : r.callFunction("load", host, path));
load_module("PcrShadow");
printf("host: %s\n", call_function("PcrShadow::who"));
