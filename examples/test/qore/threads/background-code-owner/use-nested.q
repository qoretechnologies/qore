#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by background-code-owner.qtest: a thread started by an initializer of BgNested for a Program that is gone goes on

%modern
%requires BgNested

# the time limit for each step, which ends at once in a normal run
const Limit = 60000;

# the constant is used, so that it is initialized; the import that an initializer made has started the thread, and its
# Program is gone
printf("nested: %y started: %y\n", getenv("QORE_TEST_BACKGROUND_NESTED"), BgNested::Tid > 0);
printf("thread: %d\n", BgNested::Started.get(Limit));
# the memory of the Program that is gone is used again
for (int i = 0; i < 20; ++i) {
    Program p(PO_NEW_STYLE);
    p.parse(sprintf("int sub f(int a) { int b = a; string c = \"x%d\"; return b + c.size(); }", i), "other");
    p.callFunction("f", i);
}
BgNested::Hold.push(1);
printf("%s\n", BgNested::Results.get(Limit));
printf("other threads: %d\n", BgNested::Started.size());
printf("DONE\n");
