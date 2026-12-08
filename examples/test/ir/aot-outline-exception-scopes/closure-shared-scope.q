# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# a closure-bound local (one that a reference is taken to) whose scope several outlined regions share: the helpers
# push and pop its closure variable where its scope begins and ends, and the coordinator does not push it at its
# entry, where it was below the closure variables of the locals declared before it, so that the helper's pop at the
# end of its scope popped another local's (qore#8607); see AOTOutlineExceptionScopes.qtest

%modern
sub refs() {
    int outer = 1;
    list<auto> ol = ();
    for (int i = 0; i < 3; ++i) {
        reference<int> r = \outer;
        r += 10;
        list<auto> l = (i,);
        reference<list<auto>> rl = \l;
        push rl, 5;
        reference rr = \ol;
        push rr, l;
        printf("refs %d %y %y\n", outer, l, ol);
    }
    printf("after %d %y\n", outer, ol);
}
refs();
