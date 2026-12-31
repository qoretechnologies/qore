#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The second fixture of IRLoopSourceCopyLifetime.qtest: a loop over a list local whose size is read before the loop
# holds no reference to the list after the loop, so that a push after it changes the list in place: the push copies
# no list (dbg_get_container_copy_count(), debug builds)

%modern

const Size = 5000;
const Rounds = 12;

string sub run() {
    list<int> l = ();
    for (int i = 0; i < Size; ++i) {
        push l, i;
    }
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        t += l[i];
    }
    int copies = -1;
%ifdef QoreDebug
    int c0 = dbg_get_container_copy_count();
%endif
    push l, Size;
%ifdef QoreDebug
    copies = dbg_get_container_copy_count() - c0;
%endif
    return sprintf("sum %d size %d push copies %d\n", t, l.size(), copies);
}

string first = run();
for (int r = 1; r < Rounds; ++r) {
    string text = run();
    if (text != first) {
        printf("round %d: %s", r, text);
    }
}
print(first);
