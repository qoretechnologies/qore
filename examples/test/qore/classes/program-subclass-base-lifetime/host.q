#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

# the script of program-subclass-base-lifetime-modes.qtest: a program makes a Program from source, deletes it and then
# deletes an object of one of its classes; it has classes of the same form itself

const Source = "%modern
class Topic { public { string text = \"t\"; } }
class Catalog {
    public { int n = 1; }
    int weigh(Topic t) { return 1; }
    MEMBER
    destructor() { n = 0; }
}
class Entry inherits Catalog { int measure(Topic t) { return 2; } }
auto sub make() { return new Entry(); }
";

class HostTopic {
    public {
        string text = "t";
    }
}

class HostCatalog {
    public {
        int n = 1;
    }

    int weigh(HostTopic t) {
        return 1;
    }

    code finder() {
        return *HostCatalog sub () { return NOTHING; };
    }

    *list<HostCatalog> others() {
        return NOTHING;
    }

    destructor() {
        printf("compiled classes: ended\n");
    }
}

class HostEntry inherits HostCatalog {
    int measure(HostTopic t) {
        return 2;
    }
}

auto sub make_object(string member) {
    Program p(PO_NEW_STYLE);
    p.parse(replace(Source, "MEMBER", member), "service");
    return p.callFunction("make");
}

string sub drop(string member) {
    auto o = make_object(member);
    try {
        delete o;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "none";
}

sub host_object() {
    HostEntry e();
    code c = e.finder();
    printf("compiled classes: %y %y\n", exists c(), e.weigh(new HostTopic()));
}

printf("no derived type: %s\n", drop(""));
printf("list: %s\n", drop("*list<Catalog> others() { return NOTHING; }"));
printf("closure: %s\n", drop("code finder() { return *Catalog sub () { return NOTHING; }; }"));
host_object();
