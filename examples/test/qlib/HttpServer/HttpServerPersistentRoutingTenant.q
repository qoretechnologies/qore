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

#! An object that reports the thread that runs its destructor
class Marker {
    private {
        Queue released;
    }

    constructor(Queue released) {
        self.released = released;
    }

    destructor() {
        released.push(gettid());
    }
}

#! An object that reports the type of a string
class PosingMarker inherits Marker {
    constructor(Queue released) : Marker(released) {
    }

    int typeCode() {
        return NT_STRING;
    }
}

#! An object whose destructor raises an exception
class RaisingMarker {
    destructor() {
        throw "TEST-ERROR", "the destructor raises an exception";
    }
}

#! A handler that records what it gets, and the end of its persistent sessions
/** What the handler does depends on the end of the request's path:
    - \c start, \c persist: makes the connection persistent, with a close notification
    - \c tx-start: the same, and opens a "transaction": a thread resource that the close notification releases
    - \c stop: ends the persistence
    - \c purge: releases every thread resource of its thread (throw_thread_resource_exceptions())
    - \c leave: leaves a thread resource on its thread
    - \c stream: makes the connection persistent and answers with a \c send_callback that reports if its close
      notification ran before its response was sent
    - \c persist-throw: makes the connection persistent, then raises an exception
    - \c badcb: answers with a \c send_callback that raises an exception after its first chunk
    - \c marker: (in authenticateRequest()) leaves an object in the request context
    - \c changed-marker: (in preprocessRequest()) leaves an object in a key of the request context that the
      authenticator of the test changes
    - \c raising-changed-marker: the same, and leaves an object whose destructor raises an exception in another key
    - \c raising-old-marker: (in preprocessRequest()) leaves an object whose destructor raises an exception in the key
      that the authenticator of the test changes
    - \c badcb-marker: as \c badcb, with an object as the argument of the exception
    - \c badcb-code-marker: as \c badcb, with an object that reports the type of a string as the code of the
      exception
    - \c badcb-desc-marker: as \c badcb, with an object as the description of the exception
    - \c close: answers with a response that closes the connection
    - \c act: runs the action of the test (see setAction())
    - \c authfail: (in authenticateRequest()) makes the connection persistent and answers with a 304 response
    - \c end: (in isPersistentSessionEndRequest()) ends the session

    The response is <tt>"<name> <tid> <persistent>[ <extra>]"</tt>, where \c persistent is the persistence of the
    handler at the end of the request
*/
class RecordingHandler inherits AbstractHttpRequestHandler {
    private {
        #! the name of the handler, the first word of its responses
        string name;
        #! if the handler keeps its connection dedicated between its persistent requests
        bool keep_dedicated;
        Mutex m();
        #! the path, the X-Tenant header and the body of each request that the handler got
        list<string> seen = ();
        #! the paths of the requests that the handler was asked if they end its session
        list<string> end_checked = ();
        #! the thread of each close notification of the handler
        Queue closed();
        #! the thread of each release of the handler's "transaction" thread resource
        Queue tx_released();
        #! the thread of each release of a thread resource that the handler left
        Queue left_released();
        #! True while the "transaction" of the handler is open
        bool tx_open;
        #! the thread of the destructor of each object that a request of the handler left
        Queue marker_released();
        #! gets the thread of the handler's destructor
        *Queue destroyed;
        #! the action of the test
        *code action;
        #! the thread resource of the "transaction"
        *code tx;
        #! True if the close notification ran
        bool closed_flag;
    }

    constructor(string name, bool keep_dedicated = False, *AbstractAuthenticator auth)
            : AbstractHttpRequestHandler(auth) {
        self.name = name;
        self.keep_dedicated = keep_dedicated;
    }

    destructor() {
        if (destroyed) {
            destroyed.push(gettid());
        }
    }

    #! sets a queue that gets the thread of the handler's destructor
    setDestroyed(Queue q) {
        destroyed = q;
    }

    #! sets the code that a request whose path ends with "act" runs
    setAction(code c) {
        action = c;
    }

    #! returns the thread of the destructor of the next object that a request left
    int getMarkerReleased(timeout t) {
        return marker_released.get(t);
    }

    #! returns the number of released objects whose thread was not read yet
    int markersReleased() {
        return marker_released.size();
    }

    bool keepPersistentConnectionDedicated() {
        return keep_dedicated;
    }

    *hash<HttpResponseInfo> preprocessRequest(HttpListenerInterface listener, reference<hash<auto>> hdr,
            reference<hash<auto>> cx) {
        if (hdr.path =~ /raising-old-marker$/) {
            cx.changed_marker = new RaisingMarker();
        } else if (hdr.path =~ /changed-marker$/) {
            cx.changed_marker = new Marker(marker_released);
            if (hdr.path =~ /raising-/) {
                cx.raising_marker = new RaisingMarker();
            }
        }
    }

    *hash<HttpResponseInfo> authenticateRequest(HttpListenerInterface listener, hash<auto> hdr,
            reference<hash<auto>> cx) {
        if (hdr.path =~ /authfail$/) {
            record(hdr, NOTHING);
            persist();
            return <HttpResponseInfo>{"code": 304};
        }
        if (hdr.path =~ /[^-]marker$/) {
            cx.test_marker = new Marker(marker_released);
        }
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        record(hdr, body);
        string extra;
        if (hdr.path =~ /tx-start$/) {
            persist();
            Queue q = tx_released;
            tx = sub () {
                tx_open = False;
                q.push(gettid());
            };
            tx_open = True;
            set_thread_resource(tx);
        } else if (hdr.path =~ /tx-check$/) {
            extra = sprintf(" tx=%y", tx_open);
        } else if (hdr.path =~ /(start|persist|begin)$/) {
            persist();
        } else if (hdr.path =~ /(stop|commit)$/) {
            setPersistent(False);
        } else if (hdr.path =~ /purge$/) {
            try {
                throw_thread_resource_exceptions();
                extra = " purged";
            } catch (hash<ExceptionInfo> ex) {
                extra = sprintf(" %s", ex.err);
            }
        } else if (hdr.path =~ /leave$/) {
            Queue q = left_released;
            set_thread_resource(sub () {
                q.push(gettid());
            });
        } else if (hdr.path =~ /persist-throw$/) {
            persist();
            throw "TEST-ERROR", "the handler raises an exception after it makes the connection persistent";
        } else if (hdr.path =~ /close$/) {
            hash<HttpResponseInfo> rv = makeResponse(200, sprintf("%s %d closes", name, gettid()),
                {"Content-Type": MimeTypeText});
            rv.close = True;
            return rv;
        } else if (hdr.path =~ /act$/) {
            action();
        } else if (hdr.path =~ /badcb(-code|-desc)?(-marker)?$/) {
            # a chunked response whose send_callback raises an exception after its first chunk
            int n = 0;
            bool marker = hdr.path =~ /marker$/;
            *string part = (hdr.path =~ x/(code|desc)-marker$/)[0];
            Queue q = marker_released;
            return <HttpResponseInfo>{
                "code": 200,
                "hdr": {"Content-Type": MimeTypeText},
                "send_callback": auto sub () {
                    if (++n == 1) {
                        return "partial-";
                    }
                    if (part == "code") {
                        throw new PosingMarker(q), "the send_callback raises an exception after its first chunk";
                    }
                    if (part == "desc") {
                        throw "TEST-ERROR", new Marker(q);
                    }
                    throw "TEST-ERROR", "the send_callback raises an exception after its first chunk",
                        marker ? new Marker(q) : NOTHING;
                },
            };
        } else if (hdr.path =~ /stream$/) {
            persist();
            bool done;
            return <HttpResponseInfo>{
                "code": 200,
                "hdr": {"Content-Type": MimeTypeText},
                "send_callback": auto sub () {
                    if (done) {
                        return;
                    }
                    done = True;
                    return sprintf("closed-before-send=%y", closed_flag);
                },
            };
        }
        return makeResponse(200, sprintf("%s %d %y%s", name, gettid(), isPersistent(), extra ?? ""),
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

    #! makes the connection persistent with a close notification that records its thread and closes the transaction
    private persist() {
        Queue q = closed;
        closed_flag = False;
        notifyClosed(sub () {
            closed_flag = True;
            if (tx_open) {
                remove_thread_resource(tx);
                tx_open = False;
            }
            q.push(gettid());
        });
        setPersistent(True);
    }

    private record(hash<auto> hdr, *data body) {
        string b = body.typeCode() == NT_BINARY ? binary_to_string(body) : (body ?? "");
        m.lock();
        on_exit m.unlock();
        seen += sprintf("%s|%s|%s", hdr.path, hdr."x-tenant" ?? "", b);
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

    #! returns the thread of the next release of the transaction, waiting for it at most the given time
    int getTxReleased(timeout t) {
        return tx_released.get(t);
    }

    int txReleasedCount() {
        return tx_released.size();
    }

    #! returns the thread of the next release of a thread resource that the handler left
    int getLeftReleased(timeout t) {
        return left_released.get(t);
    }

    int leftReleasedCount() {
        return left_released.size();
    }
}

RecordingHandler sub handler(string name, bool keep_dedicated = False, *AbstractAuthenticator auth) {
    return new RecordingHandler(name, keep_dedicated, auth);
}
