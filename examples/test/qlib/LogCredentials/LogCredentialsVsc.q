#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# LogCredentialsVsc.q Copyright (C) 2026 Qore Technologies, s.r.o.
#
# the fixture of LogCredentials.qtest for VscDebugAdapter (qore#9192): the adapter reads the requests of the IDE from
# stdin, so it runs in a child interpreter whose stdin is a file of requests with a fake secret; its debug server
# answers with the secret in the values of the debugged program, and an event of the debug server has it too; every
# message of its logger is written to the file given as the first argument

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires Logger
%requires VscDebugAdapter

#! the fake credential; no real credential is ever used
const Secret = "Fake9192Secret";

#! an adapter whose debug server answers every command with the secret in the values of the debugged program
class FakeVscDebugAdapter inherits VscDebugAdapter {
    constructor(LoggerInterface logger) : VscDebugAdapter(logger) {
    }

    public *hash<auto> doCommandImpl(hash<auto> data) {
        return {
            "type": "response",
            "result": {"password": Secret, "value": "token=" + Secret},
        };
    }
}

Logger logger("vsc", LoggerLevel::getLevelAll());
LoggerAppenderFile appender("file", new LoggerLayoutPattern("%m%n"), ARGV[0]);
appender.open();
logger.addAppender(appender);

FakeVscDebugAdapter vda(logger);
# an event of the debug server with values of the debugged program; it is handled when the adapter runs
vda.pushEvent({"type": "event", "cmd": "fake9192", "value": {"password": Secret, "note": "token=" + Secret}});
vda.run();
