# -*- mode: qore; indent-tabs-mode: nil -*-
# more code of one owner for the tests of the sessions that streams open: each owner's Program parses it after
# RestHandlerPersistentSessionOwner.q and RestHandlerSessionRecord.q

/*
    Copyright (C) 2026 Qore Technologies, s.r.o., all rights reserved

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

%modern
%requires HttpServerUtil
%requires RestSchemaValidator
%requires RestHandler

#! A persistent stream handler that reports each call of its methods by name
class ReportingStream inherits OwnerStream {
    private {
        code report;
    }

    constructor(hash<auto> cx, *hash<auto> ah, code closed, code report) : OwnerStream(cx, ah, closed) {
        self.report = report;
    }

    *code getPersistentClosedNotification() {
        report("getPersistentClosedNotification");
        return OwnerStream::getPersistentClosedNotification();
    }

    *int getTimeout() {
        report("getTimeout");
        return OwnerStream::getTimeout();
    }

    bool isPersistent() {
        report("isPersistent");
        return True;
    }

    streamError(hash<auto> ex) {
        report("streamError");
        OwnerStream::streamError(ex);
    }

    private nothing recvImpl(hash<auto> v) {
        report("recvImpl");
    }

    private hash<auto> getResponseHeaderMessageImpl() {
        report("getResponseHeaderMessageImpl");
        return OwnerStream::getResponseHeaderMessageImpl();
    }
}

#! A schema validator that runs code before it refuses the message body
class RefusingValidator inherits NullRestSchemaValidator {
    private {
        code run;
    }

    constructor(code run) {
        self.run = run;
    }

    private hash<RestRequestServerInfo> parseRequestImpl(string method, string path, *data http_body,
            reference<hash<auto>> headers) {
        run();
        throw "SCHEMA-VALIDATION-ERROR", "the message body is refused";
    }
}

#! A REST class with a persistent stream of its own Program
class OwnStreamClass inherits OwnerClass {
    private {
        code closed;
    }

    constructor(string class_name, hash<string, code> api, code closed) : OwnerClass(class_name, api) {
        self.closed = closed;
    }

    AbstractRestStreamRequestHandler streamPostStream(hash<auto> cx, *hash<auto> ah) {
        return new OwnerStream(cx, ah, closed);
    }
}

#! A REST class that makes requests itself while it serves one, with code of the test
class CallingClass inherits OwnerClass {
    constructor(string class_name, hash<string, code> api) : OwnerClass(class_name, api) {
    }

    hash<HttpHandlerResponseInfo> getInner(hash<auto> cx, *hash<auto> ah) {
        return RestHandler::makeResponse(200, api.inner(cx, ah));
    }
}

#! A REST handler of the owner whose own streams the test gives
class StreamRestHandler inherits RecordRestHandler {
    private {
        code give;
    }

    constructor(Queue closed, code give) : RecordRestHandler(closed) {
        self.give = give;
    }

    AbstractRestStreamRequestHandler streamPostStream(hash<auto> cx, *hash<auto> ah) {
        return give(cx, ah);
    }
}

AbstractRestStreamRequestHandler sub make_reporting_stream(hash<auto> cx, *hash<auto> ah, code closed, code report) {
    return new ReportingStream(cx, ah, closed, report);
}

AbstractRestClass sub make_own_stream_class(string class_name, hash<string, code> api, code closed) {
    return new OwnStreamClass(class_name, api, closed);
}

AbstractRestClass sub make_calling_class(string class_name, hash<string, code> api) {
    return new CallingClass(class_name, api);
}

AbstractRestSchemaValidator sub make_refusing_validator(code run) {
    return new RefusingValidator(run);
}

AbstractHttpRequestHandler sub make_stream_handler(Queue closed, code give) {
    return new StreamRestHandler(closed, give);
}

#! A handler that no server has; it answers each request itself, without calling a method
class DispatchingHandler inherits RestHandler {
    constructor() : RestHandler(NOTHING, new OwnerValidator()) {
    }

    hash<auto> run(hash<auto> request) {
        return dispatchRequest(request.listener, request.socket, NOTHING, "get", "", request.cx);
    }

    hash<HttpHandlerResponseInfo> handleRequest(HttpListenerInterface listener, RestHandler rh, Socket s,
            *list<string> cl, string mn, hash<auto> cx, *hash<auto> args) {
        return RestHandler::makeResponse(200, "answering");
    }
}

#! dispatches a request with a handler of the owner, which chooses itself for it
hash<auto> sub dispatch_with_handler(hash<auto> request) {
    DispatchingHandler handler();
    return handler.run(request);
}

#! dispatches a request for a stream on an object, as a REST handler does
hash<auto> sub dispatch_stream(AbstractRestClass cls, hash<auto> request, hash<auto> cx, hash<auto> args) {
    return cls.handleRequest(request.listener, request.handler, request.socket, NOTHING, "postStream", cx, args);
}
