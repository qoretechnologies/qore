#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

# a script of program-subclass-base-lifetime-modes.qtest: the process ends with an object of a deleted Program, whose
# classes are in a group with public classes of the Program that created it; with the argument "destructor", the base
# class has a type built on it and a destructor, whose exception is reported on stderr

const Host = "%modern
public class HostTopic { *HostEntry entry() { return NOTHING; } }
public class HostEntry inherits HostTopic { *HostTopic topic() { return NOTHING; } }
Program sub makeProgram(string src) { Program c(PO_NEW_STYLE); c.parse(src, \"service\"); return c; }
";

const Source = "%modern
class Topic { public { string text = \"t\"; } }
class Catalog {
    public { int n = 1; }
    int weigh(Topic t) { return 1; }
    MEMBERS
}
class Entry inherits Catalog { int measure(Topic t) { return 2; } }
auto sub make() { return new Entry(); }
";

const Members = "code finder() { return *Catalog sub () { return NOTHING; }; }
    destructor() { n = 0; }";

our Program host(PO_NEW_STYLE);
our auto held;

sub hold(string members) {
    Program p = host.callFunction("makeProgram", replace(Source, "MEMBERS", members));
    held = p.callFunction("make");
}

host.parse(Host, "host");
hold(shift ARGV == "destructor" ? Members : "");
printf("the process ends with an object of the class %s\n", get_class_name(held));
