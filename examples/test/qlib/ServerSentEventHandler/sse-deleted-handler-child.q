#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child program of SseDeletedHandler.qtest: deletes handlers while other threads call the method that the argument
# names.
# A thread that ends while it holds a lock reports that on stderr only, so the test checks the output of this program.

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires HttpServerUtil
%requires ServerSentEventHandler

%exec-class SseDeletedHandlerChild

#! a hang guard only
const HangGuard = 60s;

#! the handlers deleted and the threads that use each
const Handlers = 200;
const Threads = 4;

#! the errors of a call of a method of an object that is deleted
const DeletedErrors = {
    "OBJECT-ALREADY-DELETED": True,
    "RUNTIME-OVERLOAD-ERROR": True,
    "RUNTIME-TYPE-ERROR": True,
};

class SseDeletedHandlerChild {
    public {
        const Calls = {
            "deregister": sub (ServerSentEventHandler h) { h.deregisterConnection("1"); },
            "list": sub (ServerSentEventHandler h) { h.getConnectionIds(); },
            "send": sub (ServerSentEventHandler h) { h.sendAll(<SseMessageInfo>{"data": "x"}); },
        };
    }

    constructor() {
        code<nothing(ServerSentEventHandler)> call = Calls{ARGV[0]};
        Queue errors();
        for (int i = 0; i < Handlers; ++i) {
            deleteHandler(call, errors);
        }
        while (errors.size()) {
            printf("%s\n", errors.get());
        }
        printf("handlers deleted: %d\n", Handlers);
    }

    private static deleteHandler(code<nothing(ServerSentEventHandler)> call, Queue errors) {
        ServerSentEventHandler handler();
        Counter started(Threads);
        Counter done(Threads);
        for (int j = 0; j < Threads; ++j) {
            background SseDeletedHandlerChild::useHandler(handler, call, started, done, errors);
        }
        if (started.waitForZero(HangGuard)) {
            errors.push("the threads did not start");
        }
        try {
            delete handler;
        } catch (hash<ExceptionInfo> ex) {
            errors.push(sprintf("delete: %s: %s", ex.err, ex.desc));
        }
        if (done.waitForZero(HangGuard)) {
            errors.push("the threads did not end");
        }
    }

    #! uses the handler until it is deleted
    private static useHandler(ServerSentEventHandler handler, code<nothing(ServerSentEventHandler)> call,
            Counter started, Counter done, Queue errors) {
        on_exit done.dec();
        bool first = True;
        while (True) {
            try {
                call(handler);
            } catch (hash<ExceptionInfo> ex) {
                if (!DeletedErrors{ex.err}) {
                    errors.push(sprintf("%s: %s", ex.err, ex.desc));
                }
                if (first) {
                    started.dec();
                }
                return;
            }
            if (first) {
                started.dec();
                first = False;
            }
        }
    }
}
