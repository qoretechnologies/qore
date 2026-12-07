#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# run by nested-namespace-path.qtest in a process of its own, which has not loaded the cppapiuser module: a Program
# created with PO_NO_SYSTEM_API loads it, and its namespace initialization adds its namespace to the Program's Qore
# namespace (qore#8785); prints the paths found, one per line, in the form "<label>: <path>"

%modern

%requires reflection

Program pgm(PO_NO_SYSTEM_API);
pgm.loadModule("cppapiuser");

Namespace qore_ns = Namespace::forName(pgm, "Qore");
printf("qore-parent-root: %y\n", qore_ns.getParentNamespace().isRoot());
printf("option: %s\n", Namespace::forName(pgm, "Qore::Option").getPathName());
Namespace mod_ns = Namespace::forName(pgm, "Qore::CppApiTest");
printf("module: %s\n", mod_ns.getPathName());
printf("module-parent: %s\n", mod_ns.getParentNamespace().getPathName());

# the module's function adds a namespace to Qore at run time: its hashdecl is found by its name alone, in the index of
# the Program's root namespace
pgm.parse("bool sub add() { return cpp_api_add_nested_namespaces(\"Qore\", (\"NsPathNoSys\",), NOTHING, NOTHING, "
    + "\"NsPathNoSysHash\"); }", "no-system-api");
printf("added: %y\n", pgm.callFunction("add"));
printf("hashdecl: %s\n", TypedHash::forName(pgm, "NsPathNoSysHash").getPathName());
