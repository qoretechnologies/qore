#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

# Sends dates to a local server in place of Insightly and prints what the server got and what its answer gives.  InsightlyDates.qtest runs this
# program in several time zones; the types of the data providers use the time zone of the process

%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires ../../TestConnectionCount.qm
%requires ../../RestActionTestServer.qm
%requires RestClientIo
%requires InsightlyDataProvider
%requires json

RestActionServer server();
foreach string request in (("POST /Events", "PUT /Events", "POST /Tasks", "PUT /Tasks")) {
    server.handler.setAnswer(request, {});
}
RestClientIo::RestClientIo rest({"url": server.url});
hash<string, AbstractDataProvider> providers = {
    "POST /Events": new InsightlyCreateCalendarEventDataProvider(rest),
    "PUT /Events": new InsightlyUpdateCalendarEventDataProvider(rest),
    "POST /Tasks": new InsightlyCreateTaskDataProvider(rest),
    "PUT /Tasks": new InsightlyUpdateTaskDataProvider(rest),
};

hash<auto> sub send(string request, hash<auto> dates) {
    # the hash can have values of any type
    hash<auto!> body = dates;
    if (request =~ /Events/) {
        body += {"EVENT_ID": 1, "TITLE": "x"};
    } else {
        body += {"TASK_ID": 1, "TITLE": "x", "STATUS": "Not Started"};
    }
    if (request =~ /^POST/) {
        remove body.EVENT_ID;
        remove body.TASK_ID;
    }
    providers{request}.doRequest(body);
    hash<auto> sent = parse_json(server.handler.takeRequests()[0].body);
    # Insightly returns the record as it was saved
    server.handler.setAnswer(request, sent);
    hash<auto> answer = providers{request}.doRequest(body);
    server.handler.takeRequests();
    server.handler.setAnswer(request, {});
    # the dates of the answer are passed on to an update
    string update = replace(request, "POST", "PUT");
    providers{update}.doRequest({(update =~ /Events/ ? "EVENT_ID" : "TASK_ID"): 1}
        + map {$1: answer{$1}}, keys answer, $1 =~ /_UTC$/);
    hash<auto> back = parse_json(server.handler.takeRequests()[0].body);
    return {"sent": sent, "answer": answer, "back": back};
}

hash<auto> output;
foreach auto value in ((
    "2026-07-01T10:30:15",
    "2026-07-01 10:30:15",
    "2026-12-01T10:30:15",
    "2026-07-01T10:30:15Z",
    "2026-07-01T10:30:15.987654-05:00",
    "2026-07-01",
    2026-07-01T23:30:15.5+05:30,
)) {
    hash<auto> event = map {$1: value}, ("START_DATE_UTC", "END_DATE_UTC", "REMINDER_DATE_UTC");
    hash<auto> task = map {$1: value}, ("START_DATE", "DUE_DATE", "REMINDER_DATE_UTC");
    hash<auto> sent = map {$1: send($1, $1 =~ /Events/ ? event : task)}, keys providers;
    output{value.typeCode() == NT_DATE ? "date" : value} = sent;
}
output."no dates" = map {$1: send($1, {})}, ("PUT /Events", "PUT /Tasks");
printf("%s\n", make_json(output));
