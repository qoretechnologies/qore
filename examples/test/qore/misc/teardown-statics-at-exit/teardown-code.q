# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The code of the static Program of the module "staticpgmcode" (QORE_STATICPGM_CODE_FILE) in
# teardown-statics-at-exit.qtest: its global object's destructor runs when the static object of the module that holds
# the Program is destroyed at the end of the process, and parses and runs the code of late-code.q in a new Program
# then (qore#8424).  It also calls a function of this Program that ran when the module was loaded, which the jit mode
# compiled then (QORE_JIT_SYNC_COMPILE): its native code uses the thread-local stacks of the catch blocks and of the
# on_exit, on_success and on_error handlers of compiled code and the caches of closure calls, which exit() destroyed
# before (qore#8448)

%modern
%no-child-restrictions

#! catch blocks, handlers and closure calls of compiled code
int sub teardown_compiled(int a) {
    int r = 0;
    {
        on_exit r += 1;
        on_success r += 2;
        on_error r += 100;
        r += a;
    }
    try {
        on_error r += 4;
        throw "TEARDOWN-HANDLER", "teardown";
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err == "TEARDOWN-HANDLER" ? 8 : 0;
    }
    code inc = int sub (int x) { return x + 1; };
    r += inc(inc(a));
    return r;
}

class Teardown {
    private {
        #! the value of the function when the module was loaded: the Program's globals are cleared before its objects
        #! are destroyed
        int at_load;
    }

    constructor() {
        # three calls: the first one compiles the function in the jit mode, the others run its native code
        at_load = teardown_compiled(3) + teardown_compiled(3) - teardown_compiled(3);
    }

    destructor() {
        # the function compiled when the module was loaded
        printf("teardown-statics: compiled code returned %d at load and %d at exit\n", at_load, teardown_compiled(3));
        string code = ReadOnlyFile::readTextFile(ENV.QORE_TEARDOWN_LATE_CODE);
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        p.parse(code, "late-code");
        # twice: the first call lowers and verifies the code, the second runs what the first one made
        int first = p.callFunction("late_run");
        int second = p.callFunction("late_run");
        printf("teardown-statics: late code returned %d %d\n", first, second);
        printf("staticpgmcode: teardown complete\n");
    }
}

our Teardown teardown_object();
