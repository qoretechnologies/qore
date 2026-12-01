#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# run by frame-boundary-alloc-failure.qtest: makes the allocation of a block of the thread's local or closure variable
# stack fail (dbg_fail_allocation(1, -3), debug builds only) in recursions of each depth, so that the frame boundary of
# a call or a parameter fails to get its entry, and prints whether calls failed and the result of a recursion after
# them; usage: frame-boundary-child.q

%modern

int sub g() {
    return 1;
}

int sub g1(int a) {
    return g() + a;
}

int sub g2(int a, int b) {
    return g() + a + b;
}

#! calls g1() and g2()
int sub calls() {
    return g1(1) + g2(1, 2);
}

#! recurses to depth \a d, then calls g1() and g2(), directly or with \a indirect through calls()
/** Each level uses entries of the local variable stack (its frame boundary and its parameters, in the AST
    interpreter) and one of the closure variable stack (its frame boundary); the entries that a recursion reaches
    beyond the recursions of smaller depths are those of the calls of g1(), g2() and g(): their frame boundaries on
    both stacks and their parameters.  The frame boundary of calls() moves them by one entry, so that the entry that
    fails is a frame boundary in one of the two recursions of a depth, whatever the size of the levels
*/
int sub probe(int d, bool indirect) {
    if (d) {
        return probe(d - 1, indirect) + 1;
    }
    return indirect ? calls() : g1(1) + g2(1, 2);
}

const Depth = 300;

# the allocation of the next new block fails in a recursion of each depth: the exception ends the recursion, and is
# caught here, as the IR interpreter raises the exception of an allocation that fails in a call that its code makes as
# the failure of the call of that code (to its caller)
int fails = 0;
for (int d = 0; d < Depth; ++d) {
    foreach bool indirect in ((False, True)) {
        try {
            call_function("dbg_fail_allocation", 1, -3);
            probe(d, indirect);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "MEMORY-ALLOCATION-ERROR") {
                rethrow;
            }
            ++fails;
        }
        call_function("dbg_fail_allocation", 0, -3);
    }
}

printf("failed: %s\n", fails ? "yes" : "no");
printf("result: %d\n", probe(Depth, False));
printf("again: %d\n", probe(Depth, True));
