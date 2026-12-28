#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

# a script of program-subclass-base-lifetime-modes.qtest: a thread makes a Program, deletes it and ends with an
# object of one of its classes in its data; the exception of the object's destructor is reported on stderr

const Source = "%modern
class Topic { public { string text = \"t\"; } }
class Catalog {
    public { int n = 1; }
    int weigh(Topic t) { return 1; }
    code finder() { return *Catalog sub () { return NOTHING; }; }
    destructor() { n = 0; }
}
class Entry inherits Catalog { int measure(Topic t) { return 2; } }
auto sub make() { return new Entry(); }
";

auto sub make_object() {
    Program p(PO_NEW_STYLE);
    p.parse(Source, "service");
    return p.callFunction("make");
}

sub end_with_object(Queue q) {
    save_thread_data("held", make_object());
    q.push("the Program is deleted");
}

Queue q();
int tid = background end_with_object(q);
thread_join(tid);
printf("%s\n", q.get());
printf("the thread has ended\n");
