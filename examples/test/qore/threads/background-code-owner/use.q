#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by background-code-owner.qtest: the threads that the initializers of BgInit started go on after the
# initialization has ended, when a compiled module has released the code of its initializers

%modern
%requires BgInit

# the time limit for each step, which ends at once in a normal run
const Limit = 60000;

# the variable and the constant are used, so that they are initialized
printf("threads: %y\n", BgInit::Statics::tid > 0 && BgInit::ConstTid > 0 && BgInit::CallTid > 0);
list<int> started = map BgInit::Started.get(Limit), xrange(0, 3);
printf("started: %y\n", sort(started));
map BgInit::Hold.push(1), xrange(0, 3);
list<string> results = map BgInit::Results.get(Limit), xrange(0, 3);
map printf("%s\n", $1), sort(results);
printf("DONE\n");
