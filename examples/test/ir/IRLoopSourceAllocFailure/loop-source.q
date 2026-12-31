#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The fixture of IRLoopSourceAllocFailure.qtest: a counted loop over a list<int> parameter whose list a weak reference
# designated before; native code reads it through a copy (qore_rt_list_loop_source()), and the copy's storage is made
# to fail

%modern
%allow-weak-references

const Size = 5000;

int sub sum(list<int> l) {
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        t += l[i];
    }
    return t;
}

list<int> a = ();
for (int i = 0; i < Size; ++i) {
    push a, i;
}
# a weak reference designates the list of a and ends: the argument then shares the list, which the loop reads from a
# copy in native code
{
    auto w := a;
}
printf("before %d\n", sum(a));
%ifdef QoreDebug
# the lists copied by one call: the loop's copy in native code, none in ast and ir
int c0 = dbg_get_container_copy_count();
sum(a);
printf("copies %d\n", dbg_get_container_copy_count() - c0);
# the next allocation of a list's storage of at least the size of the copy's entries fails
dbg_fail_allocation(1, Size * 8);
try {
    printf("value %d\n", sum(a));
} catch (hash<ExceptionInfo> ex) {
    printf("raised %s\n", ex.err);
}
dbg_fail_allocation(0);
%endif
printf("after %d %d\n", sum(a), a.size());
