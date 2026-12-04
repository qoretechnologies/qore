#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# run by frame-boundary-alloc-failure.qtest: makes the allocation of a block of the thread's local or closure variable
# stack fail (dbg_fail_allocation(1, -3), debug builds only) in recursions of each depth, so that the frame boundary of
# a call on either stack or another entry fails to get its entry, and prints which of them failed
# (dbg_stack_block_failures()) and the results of recursions after them; usage: frame-boundary-child.q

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
    interpreter; its parameters on the runtime stack in the IR interpreter, as probe() uses argv) and one of the
    closure variable stack (its frame boundary); the entries that a recursion reaches beyond the recursions of
    smaller depths are those of the calls of g1(), g2() and g(): their frame boundaries on both stacks and their
    parameters.  The frame boundary of calls() moves them by one entry, so that the entry that fails is a frame
    boundary in one of the two recursions of a depth, whatever the size of the levels
*/
int sub probe(int d, bool indirect) {
    # probe() uses argv so that the IR interpreter binds its parameters on its runtime stack instead of directly
    # (qore#8300): the entries that fail include them
    if (argv) {
        throw "ERROR", sprintf("unexpected arguments: %y", argv);
    }
    if (d) {
        return probe(d - 1, indirect) + 1;
    }
    return indirect ? calls() : g1(1) + g2(1, 2);
}

#! a recursion of frames of 20 locals, which leaves blocks of the local variable stack as spare blocks
int sub fill(int d) {
    int l0 = d + 0;
    int l1 = d + 1;
    int l2 = d + 2;
    int l3 = d + 3;
    int l4 = d + 4;
    int l5 = d + 5;
    int l6 = d + 6;
    int l7 = d + 7;
    int l8 = d + 8;
    int l9 = d + 9;
    int l10 = d + 10;
    int l11 = d + 11;
    int l12 = d + 12;
    int l13 = d + 13;
    int l14 = d + 14;
    int l15 = d + 15;
    int l16 = d + 16;
    int l17 = d + 17;
    int l18 = d + 18;
    int l19 = d + 19;
    int s = l0 + l1 + l2 + l3 + l4 + l5 + l6 + l7 + l8 + l9 + l10 + l11 + l12 + l13 + l14 + l15 + l16 + l17 + l18 + l19;
    return d ? s + fill(d - 1) : s;
}

const Depth = 300;

#! recursions of each depth up to Depth with the allocation of the next new stack block armed to fail
/** The exception ends the recursion, and is caught here, as the IR interpreter raises the exception of an allocation
    that fails in a call that its code makes as the failure of the call of that code (to its caller)

    @return the per-site counts of the failures (dbg_stack_block_failures())
*/
hash<auto> sub probe_all() {
    # the counts of the thread up to here are not of these recursions
    call_function("dbg_stack_block_failures");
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
    hash<auto> h = call_function("dbg_stack_block_failures");
    if (h.all != fails) {
        throw "ERROR", sprintf("%d calls failed, %d stack block allocations", fails, h.all);
    }
    return h;
}

#! prints which kinds of entries failed
sub report(string label, hash<auto> h) {
    printf("%s: local frame boundary: %s, closure frame boundary: %s, other entries: %s\n", label,
        h.local_frame_boundary ? "yes" : "no", h.closure_frame_boundary ? "yes" : "no",
        h.all > h.local_frame_boundary + h.closure_frame_boundary ? "yes" : "no");
}

# with empty stacks, the local variable stack reaches new blocks first: its frame boundaries and the parameters fail
report("empty stacks", probe_all());
printf("result: %d\n", probe(Depth, False));
printf("again: %d\n", probe(Depth, True));

# in a thread of its own, with spare blocks of the local variable stack that the recursions do not go beyond (in the
# AST interpreter, which binds the parameters and locals on it), the closure variable stack reaches new blocks first:
# its frame boundaries fail after the boundaries of the local variable stack were pushed
Counter c(1);
background sub () {
    on_exit c.dec();
    fill(45);
    report("spare local blocks", probe_all());
    printf("result: %d\n", probe(Depth, False));
}();
c.waitForZero();
