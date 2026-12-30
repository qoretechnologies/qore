# -*- mode: qore; indent-tabs-mode: nil -*-
# more code of one owner for the tests of the session record: each owner's Program parses it after
# RestHandlerPersistentSessionOwner.q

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
%requires RestHandler

#! A REST class that also runs code that the test gives it, on the thread of its request
class RecordClass inherits OwnerClass {
    constructor(string class_name, hash<string, code> api) : OwnerClass(class_name, api) {
    }

    #! makes the connection persistent and runs the test's code
    hash<HttpHandlerResponseInfo> getBeginInner(hash<auto> cx, *hash<auto> ah) {
        api.persist();
        api.inner(cx);
        return answer();
    }

    #! runs the test's code and answers with its text
    hash<HttpHandlerResponseInfo> getInner(hash<auto> cx, *hash<auto> ah) {
        return RestHandler::makeResponse(200, api.inner(cx));
    }

    #! the class's own answer to a path with the name "item", if it has no class for it
    hash<HttpHandlerResponseInfo> getItem(hash<auto> cx, *hash<auto> ah) {
        return answer();
    }
}

#! A REST class whose subclasses the test chooses, also in place of a registered one
class ChoosingClass inherits RecordClass {
    private {
        code choose;
    }

    constructor(string class_name, hash<string, code> api, code choose) : RecordClass(class_name, api) {
        self.choose = choose;
    }

    *AbstractRestClass subClass(string name, hash<auto> cx, *hash<auto> args) {
        return choose(self);
    }
}

#! A stream handler whose stream ends the persistence
class EndStream inherits OwnerStream {
    constructor(hash<auto> cx, *hash<auto> ah, code closed) : OwnerStream(cx, ah, closed) {
    }

    bool isPersistent() {
        return False;
    }
}

#! A REST handler of the owner that also answers a request without a class
class RecordRestHandler inherits OwnerRestHandler {
    constructor(Queue closed) : OwnerRestHandler(closed) {
    }

    #! the handler has the root path "/"
    removeRootPath(reference<string> path) {
    }

    hash<HttpHandlerResponseInfo> get(hash<auto> cx, *hash<auto> ah) {
        return RestHandler::makeResponse(200, sprintf("root %d %y", gettid(), isPersistent()));
    }
}

#! A handler of the owner that is not a REST handler: each request asks for persistence
class PlainHandler inherits AbstractHttpRequestHandler {
    private {
        Queue closed;
    }

    constructor(Queue closed) {
        self.closed = closed;
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        if (!isPersistent()) {
            Queue q = closed;
            notifyClosed(sub () { q.push(gettid()); });
            setPersistent(True);
        }
        return <HttpResponseInfo>{"code": 200, "body": sprintf("plain %d %y", gettid(), isPersistent())};
    }
}

#! The same with the method that the server asks before it serves a request on the thread of a session
class AskedHandler inherits PlainHandler {
    private {
        Queue asked;
    }

    constructor(Queue closed, Queue asked) : PlainHandler(closed) {
        self.asked = asked;
    }

    bool isSessionCode(hash<auto> cx, string key) {
        asked.push(key);
        return True;
    }
}

AbstractRestClass sub make_record_class(string class_name, hash<string, code> api) {
    return new RecordClass(class_name, api);
}

AbstractRestClass sub make_choosing_class(string class_name, hash<string, code> api, code choose) {
    return new ChoosingClass(class_name, api, choose);
}

AbstractRestStreamRequestHandler sub make_end_stream(hash<auto> cx, *hash<auto> ah, code closed) {
    return new EndStream(cx, ah, closed);
}

AbstractHttpRequestHandler sub make_record_handler(Queue closed) {
    return new RecordRestHandler(closed);
}

AbstractHttpRequestHandler sub make_plain_handler(Queue closed, *Queue asked) {
    return asked ? new AskedHandler(closed, asked) : new PlainHandler(closed);
}
