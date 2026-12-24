#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9861: elements of local lists with a type parameter in the generic code of a compiled module, whose native code
# also runs in the ast mode; see generic-list-element.qtest
%modern
%requires GenericListElementMod

sub run(string n, code c) {
    for (int i = 0; i < 3; ++i) {
        try {
            printf("%s: %y\n", n, c());
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s: %s\n", n, ex.err, ex.desc);
        }
    }
}
run("function", auto sub () { return mod_func<int>(1766550000000000, 2); });
run("function, wrong", auto sub () { return mod_func<int>(1, "text"); });
run("method", auto sub () { ModClass<string> c(); return c.closure("a"); });
run("static method", auto sub () { return ModClass<float>::stat(1.5); });
