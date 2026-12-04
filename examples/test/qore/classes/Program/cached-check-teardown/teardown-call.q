#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# run by cached-check-teardown.qtest in a child process (qore#8451): host code calls a method of a class of another
# Program by name with an argument that runs code; the call site caches the check of its target; the Program's
# teardown then marks the Program and waits for a thread in it, and the call site is called again; prints one line per
# step and then the number of times that the argument was evaluated (debug builds only: the teardown hooks)

%modern
%no-child-restrictions

%ifdef QoreDebug
const StepTimeout = 60000;

const TargetCode = "
class Maker {
    list<string> make(int k) {
        return map sprintf(\"entry %d\", $1), xrange(k);
    }
}
object sub mk() {
    return new Maker();
}
# keeps the calling thread in the Program until it is released
int sub block(Queue qin, Queue qout) {
    qout.push(True);
    # bounded, so that the child ends also when a step of the host fails before it releases the thread
    qin.get(60s);
    return 1;
}
";

our int evaluated = 0;

#! host code: a plain function, which runs in a static call context (the inline cache test of native code)
list<string> sub dot_arg_call(object o) {
    return o.make(++evaluated);
}

Program p(PO_MODERN);
p.parse(TargetCode, "target");
object o = p.callFunction("mk");
code block = p.getCallReference("block");

# the call site caches the check of its target
for (int i = 0; i < 3; ++i) {
    printf("before ok %d\n", dot_arg_call(o).size());
}

# the teardown is held before it marks the Program, so that a thread can enter it and keep it waiting
call_function("dbg_hold_program_teardown", p);
Counter deleted(1);
background sub () {
    on_exit deleted.dec();
    delete p;
}();
printf("held %y\n", call_function("dbg_wait_program_teardown_held", StepTimeout));
Queue qin();
Queue qout();
Queue result();
background sub () {
    try {
        result.push(block(qin, qout));
    } catch (hash<ExceptionInfo> ex) {
        result.push(ex.err);
    }
}();
qout.get(StepTimeout);
printf("continued %y\n", call_function("dbg_continue_program_teardown", StepTimeout));
# the Program is marked for its teardown, which waits for the thread in it
printf("final wait %y\n", call_function("dbg_wait_program_teardown_final_waiting", StepTimeout));

# the call is refused before its argument is evaluated, as without a cached check (qore#5824)
try {
    dot_arg_call(o);
    printf("during teardown ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("during teardown %s\n", ex.err);
}

qin.push(True);
printf("thread %y\n", result.get(StepTimeout));
printf("deleted %y\n", deleted.waitForZero(StepTimeout) == 0);
printf("evaluated %d\n", evaluated);
%endif
