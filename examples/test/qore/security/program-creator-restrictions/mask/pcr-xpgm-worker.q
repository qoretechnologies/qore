#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a worker of program-creator-restrictions-aot.qtest: code restricted from external processes calls code of a
# trusted Program through the calls that cross Programs (a call reference of a function, a function imported into
# the restricted Program, a closure and a static method of a class of the trusted Program, Program::callFunction()),
# and the trusted code creates a Program and compiles code that runs an external process in it; prints the result of
# each, which is the error of the parse when the restricted frame is seen

%modern
%no-child-restrictions

# the code of the trusted Program: it creates a Program and compiles the code in it
const TrustedSource = "%modern
public string sub make() {
    try {
        Program p(PO_NEW_STYLE);
        p.parse('string sub f() { if (False) { backquote(\"true\"); } return \"parsed\"; }', 'xpgm');
        return p.callFunction('f');
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
public class Maker {
    static string make() {
        return ::make();
    }
}
code sub get_closure() {
    return string sub () { return make(); };
}
";

#! the function of this Program that is imported into the restricted Program: it runs in this Program
string sub host_make() {
    try {
        Program p(PO_NEW_STYLE);
        p.parse("string sub f() { if (False) { backquote('true'); } return 'parsed'; }", "xpgm");
        return p.callFunction("f");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

Program trusted(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
trusted.parse(TrustedSource, "trusted");
code ref = trusted.getCallReference("make");
code closure = trusted.callFunction("get_closure");

Program restricted(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
restricted.importFunction("host_make", "imported_make");
restricted.parse("%modern
string sub call(code c) { return c(); }
string sub imported() { return imported_make(); }
string sub program(Program p) { return p.callFunction('make'); }
string sub static_method(Program p) { return p.callStaticMethod('Maker', 'make'); }
", "restricted");

printf("call reference: %s\n", restricted.callFunction("call", ref));
printf("closure: %s\n", restricted.callFunction("call", closure));
printf("imported function: %s\n", restricted.callFunction("imported"));
printf("callFunction: %s\n", restricted.callFunction("program", trusted));
printf("callStaticMethod: %s\n", restricted.callFunction("static_method", trusted));
printf("trusted: %s\n", trusted.callFunction("make"));
printf("host: %s\n", host_make());
