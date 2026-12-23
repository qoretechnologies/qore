#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by hashdecl-initializer-sandbox.qtest: sandboxed code loads a module whose initialization converts values to a
# hashdecl; the policy of the sandbox allows only the directory of this script to be read.  The directory "lib" is a
# directory of library code (QORE_MODULE_DIR); "other" is not.

%modern

#! prints the results for the module with the given name
sub show(string name, hash<auto> h) {
    map printf("%s %s: %s\n", name, $1.key, $1.value), h.pairIterator();
}

string dir = get_script_dir();
foreach hash<auto> i in (({"name": "HisLibrary"}, {"name": "HisOther", "path": dir + "/other/HisOther.qm"})) {
    SandboxManager sm();
    sm.addFilesystemAllowedPath(dir, QSEC_READ);
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.parse(sprintf("%%modern\n%%requires %s\nhash<auto> sub check() { return %s::get_initialized() "
        "+ {'call': %s::convert()}; }\n", i.path ?? i.name, i.name, i.name), "tenant");
    show(i.name, p.callFunction("check"));
}
