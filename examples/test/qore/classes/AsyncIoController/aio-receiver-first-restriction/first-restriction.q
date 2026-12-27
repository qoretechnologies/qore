#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# child script of aio-receiver-first-restriction.qtest: it loads no module, so that no Program of the process has a
# restriction when the step of the operation fails; the first restricted Program of the process is created while the
# result of the step is held, and submits the same operation again

%modern

%exec-class FirstRestriction

const HangGuard = 60s;

class HostOp inherits AbstractPollOperation<auto> {
    private {
        Queue<auto> q;
    }

    constructor(Queue<auto> q) {
        self.q = q;
    }

    string getGoal() {
        return "fail";
    }

    string getState() {
        return "failing";
    }

    bool goalReached() {
        return False;
    }

    *hash<SocketPollInfo> continuePoll() {
        throw "HOST-AIO-ERROR", "cannot open /aio-9181/conf/secret.dat", "/aio-9181/conf/secret.dat";
    }

    onComplete(hash<SocketPollResultInfo> result) {
        # the first submission, which is replaced, is canceled
        if (!result.canceled) {
            q.push(result.ex);
        }
    }
}

class FirstRestriction {
    public {
        const Source = "%new-style
nothing sub submit(object op, object n, string key, Queue rq) {
    AsyncIoController::submit(<SocketPollOperationInfo>{\"sock\": n, \"spop\": op, \"key\": key, \"owner\": key,
        \"resultQueue\": rq});
}
";
    }

    constructor() {
        EventNotifier n();
        Queue<auto> oc();
        HostOp op(oc);
        Queue<hash<SocketPollResultInfo>> rq1();
        Queue<hash<SocketPollResultInfo>> rq2();
        call_function("dbg_async_io_hold_step_results", True);
        AsyncIoController::submit(<SocketPollOperationInfo>{"sock": n, "spop": op, "key": "first", "owner": "first",
            "resultQueue": rq1});
        printf("held: %y\n", call_function("dbg_async_io_wait_held_step_results", 1, HangGuard));
        {
            Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
            p.parse(Source, "restricted");
            p.callFunction("submit", op, n, "first", rq2);
        }
        call_function("dbg_async_io_hold_step_results", False);
        call_function("dbg_async_io_release_held_step_results");
        show("result queue", rq2.get(HangGuard).ex);
        show("onComplete()", oc.get(HangGuard));
    }

    static show(string label, *hash<auto> ex) {
        printf("%s: %y %y %y %y\n", label, ex.err, ex.desc, ex.arg, ex.file);
    }
}
