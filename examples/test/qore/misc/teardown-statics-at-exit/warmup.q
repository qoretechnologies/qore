# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The main script of the children of teardown-statics-at-exit.qtest, run with the module "staticpgmcode" loaded first:
# it runs the code of late-code.q in a new Program, so that the function-local statics of the code that it needs are
# first used, and so destroyed, after the module's static Program was created (qore#8424); then it ends as the test
# requests: with exit() (QORE_TEARDOWN_EXIT set) or at the end of the script

%modern

string code = ReadOnlyFile::readTextFile(ENV.QORE_TEARDOWN_LATE_CODE);
Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
p.parse(code, "late-code");
int first = p.callFunction("late_run");
int second = p.callFunction("late_run");
printf("teardown-statics: main code returned %d %d\n", first, second);
if (ENV.QORE_TEARDOWN_EXIT) {
    # a background compile still in LLVM at exit() is detached, and the process then ends without static destructors
    # (QoreJIT::exitQuickly()): the test runs this child with QORE_JIT_SYNC_COMPILE=1, so that none is in flight; this
    # wait is for a run without it, where the build can wait
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        call_function("dbg_wait_bg_compile_idle");
    }
    exit(0);
}
