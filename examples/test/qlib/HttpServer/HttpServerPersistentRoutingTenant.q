# -*- mode: qore; indent-tabs-mode: nil -*-
# the handlers of a tenant for HttpServerPersistentRouting.qtest, parsed into a Program of their own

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
%requires Mime

#! A handler that records what it gets, and the end of its persistent sessions
class RecordingHandler inherits AbstractHttpRequestHandler {
    private {
        #! the name of the handler, the first word of its responses
        string name;
        Mutex m();
        #! the path, the X-Tenant header and the body of each request that the handler got
        list<string> seen = ();
        #! the paths of the requests that the handler was asked if they end its session
        list<string> end_checked = ();
        #! the thread of each close notification of the handler
        Queue closed();
    }

    constructor(string name) {
        self.name = name;
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        string b = body.typeCode() == NT_BINARY ? binary_to_string(body) : (body ?? "");
        {
            m.lock();
            on_exit m.unlock();
            seen += sprintf("%s|%s|%s", hdr.path, hdr."x-tenant" ?? "", b);
        }
        if (hdr.path =~ /(start|persist)$/) {
            Queue q = closed;
            notifyClosed(sub () {
                q.push(gettid());
            });
            setPersistent(True);
        } else if (hdr.path =~ /stop$/) {
            setPersistent(False);
        }
        return makeResponse(200, sprintf("%s %d %y", name, gettid(), isPersistent()),
            {"Content-Type": MimeTypeText});
    }

    bool isPersistentSessionEndRequest(hash<auto> hdr) {
        {
            m.lock();
            on_exit m.unlock();
            end_checked += hdr.path;
        }
        return hdr.path =~ /end$/;
    }

    list<string> getSeen() {
        m.lock();
        on_exit m.unlock();
        return seen;
    }

    list<string> getEndChecked() {
        m.lock();
        on_exit m.unlock();
        return end_checked;
    }

    #! returns the thread of the next close notification, waiting for it at most the given time
    int getClosed(timeout t) {
        return closed.get(t);
    }

    int closedCount() {
        return closed.size();
    }
}

RecordingHandler sub handler(string name) {
    return new RecordingHandler(name);
}
