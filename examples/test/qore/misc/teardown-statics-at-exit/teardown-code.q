# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The code of the static Program of the module "staticpgmcode" (QORE_STATICPGM_CODE_FILE) in
# teardown-statics-at-exit.qtest: its global object's destructor runs when the static object of the module that holds
# the Program is destroyed at the end of the process, and parses and runs the code of late-code.q in a new Program
# then (qore#8424)

%modern
%no-child-restrictions

class Teardown {
    destructor() {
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
