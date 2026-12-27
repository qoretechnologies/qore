# -*- mode: qore; indent-tabs-mode: nil -*-
# the code of one owner for RestHandlerPersistentSessionOwner.qtest: each owner parses it into a Program of its own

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

#! A REST class that answers with its name, its thread and its persistence
class OwnerClass inherits AbstractRestClass {
    private {
        string class_name;
        #! the calls that the test gives to the class (see Api in the test)
        hash<string, code> api;
    }

    constructor(string class_name, hash<string, code> api) {
        self.class_name = class_name;
        self.api = api;
    }

    string name() {
        return class_name;
    }

    hash<HttpHandlerResponseInfo> get(hash<auto> cx, *hash<auto> ah) {
        return answer();
    }

    #! answers with the path of the class in the request's context
    hash<HttpHandlerResponseInfo> getPath(hash<auto> cx, *hash<auto> ah) {
        return RestHandler::makeResponse(200, "path=" + cx.rest_api_path + ";");
    }

    #! makes the connection persistent
    hash<HttpHandlerResponseInfo> getBegin(hash<auto> cx, *hash<auto> ah) {
        api.persist();
        return answer();
    }

    #! ends the persistence
    hash<HttpHandlerResponseInfo> getStop(hash<auto> cx, *hash<auto> ah) {
        api.stop();
        return answer();
    }

    private hash<HttpHandlerResponseInfo> answer() {
        return RestHandler::makeResponse(200, sprintf("%s %d %y", class_name, gettid(), api.persistent()));
    }
}

#! A REST class that finds its subclasses with subClassImpl()
class DynamicClass inherits OwnerClass {
    private {
        AbstractRestClass found;
    }

    constructor(string class_name, hash<string, code> api, AbstractRestClass found) : OwnerClass(class_name, api) {
        self.found = found;
    }

    *AbstractRestClass subClassImpl(string name, hash<auto> cx, *hash<auto> args) {
        return name == "found" ? found : NOTHING;
    }
}

#! A REST class without its class list that reports the thread of each call of its memberGate()
class GatedClass inherits OwnerClass {
    constructor(string class_name, hash<string, code> api) : OwnerClass(class_name, api) {
    }

    removeClassList() {
        remove self.class_hash;
    }

    auto memberGate(string name) {
        api.gate();
        return NOTHING;
    }
}

#! A stream handler with a persistent stream that answers with its thread
class OwnerStream inherits AbstractRestStreamRequestHandler {
    private {
        code closed;
    }

    constructor(hash<auto> cx, *hash<auto> ah, code closed) : AbstractRestStreamRequestHandler(cx, ah) {
        self.closed = closed;
    }

    *code getPersistentClosedNotification() {
        return closed;
    }

    bool isPersistent() {
        return True;
    }

    private nothing recvImpl(hash<auto> v) {
    }

    private hash<auto> getResponseHeaderMessageImpl() {
        return {"code": 200, "body": sprintf("stream %d True", gettid())};
    }

    private auto sendImpl() {
    }
}

#! A schema validator that changes nothing
class OwnerValidator inherits NullRestSchemaValidator {
}

#! A REST handler of the owner, with a class and a schema validator of its own
class OwnerRestHandler inherits RestHandler {
    private {
        Queue closed;
    }

    constructor(Queue closed) : RestHandler(NOTHING, new OwnerValidator()) {
        self.closed = closed;
        Queue q = closed;
        addClass(new OwnerClass("own", {
            "persist": sub () {
                AbstractHttpRequestHandler h = OwnerRestHandler::current();
                h.notifyClosed(sub () { q.push(gettid()); });
                h.setPersistent(True);
            },
            "stop": sub () { OwnerRestHandler::current().setPersistent(False); },
            "persistent": bool sub () { return OwnerRestHandler::current().isPersistent(); },
        }));
    }

    removeRootPath(reference<string> path) {
        path =~ s/^\/?rest\///;
    }

    #! returns the handler that serves the request of the calling thread
    static AbstractHttpRequestHandler current() {
        return get_thread_data("owner_rest_handler");
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data b) {
        save_thread_data("owner_rest_handler", self);
        on_exit remove_thread_data("owner_rest_handler");
        return RestHandler::handleRequest(listener, s, cx, hdr, b);
    }
}

#! A REST handler of the owner that also overrides the method that serves a path that starts with an empty name
class OverridingRestHandler inherits OwnerRestHandler {
    private {
        Queue handed;
    }

    constructor(Queue closed, Queue handed, AbstractRestClass other) : OwnerRestHandler(closed) {
        self.handed = handed;
        addClass(other);
    }

    hash<HttpHandlerResponseInfo> handleRequest(HttpListenerInterface listener, RestHandler rh, Socket s,
            *list<string> cl, string mn, hash<auto> cx, *hash<auto> args) {
        handed.push(gettid());
        return OwnerRestHandler::handleRequest(listener, rh, s, cl, mn, cx, args);
    }
}

AbstractRestClass sub make_class(string class_name, hash<string, code> api) {
    return new OwnerClass(class_name, api);
}

AbstractRestClass sub make_dynamic(string class_name, hash<string, code> api, AbstractRestClass found) {
    return new DynamicClass(class_name, api, found);
}

AbstractRestClass sub make_gated(string class_name, hash<string, code> api) {
    GatedClass rv(class_name, api);
    rv.removeClassList();
    return rv;
}

AbstractRestStreamRequestHandler sub make_stream(hash<auto> cx, *hash<auto> ah, code closed) {
    return new OwnerStream(cx, ah, closed);
}

AbstractRestSchemaValidator sub make_validator() {
    return new OwnerValidator();
}

AbstractHttpRequestHandler sub make_handler(Queue closed) {
    return new OwnerRestHandler(closed);
}

AbstractHttpRequestHandler sub make_overriding_handler(Queue closed, Queue handed, AbstractRestClass other) {
    return new OverridingRestHandler(closed, handed, other);
}

#! the owner's code adds a class to another one
sub add_class(AbstractRestClass parent, AbstractRestClass child) {
    parent.addClass(child);
}
