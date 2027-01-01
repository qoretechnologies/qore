# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the program of released-socket.qtest: the end of sockets and clients with and without their destructor

%modern

# the bound on every blocking wait: a hang guard only
const HangGuard = 60s;

# the time limit of the calls that wait for a server that never answers; one that is not ended by the deletion ends
# with a timeout error
const CallTimeout = 40s;

# makes the constructors of the classes below fail after they have kept their object
class Kept {
    public {
        static *object obj;
        static bool fail = False;
    }

    static check(object obj) {
        if (Kept::fail) {
            Kept::obj = obj;
            throw "TEST-ERROR", "not made";
        }
    }
}

class TestSocket inherits Socket {
    constructor() {
        Kept::check(self);
    }
}

class TestHttpClient inherits HTTPClient {
    constructor(hash<auto> opts) : HTTPClient(opts) {
        Kept::check(self);
    }
}

class TestFtpClient inherits FtpClient {
    constructor(string url) : FtpClient(url) {
        Kept::check(self);
    }
}

# calls the code that makes an object; with "fail", returns the object whose constructor failed
object sub make(code maker, bool fail) {
    if (!fail) {
        return maker();
    }
    Kept::fail = True;
    on_exit {
        Kept::fail = False;
        Kept::obj = NOTHING;
    }
    try {
        maker();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "TEST-ERROR") {
            rethrow;
        }
    }
    return Kept::obj;
}

# deletes the object; returns the exception raised, if any
string sub end(object obj, *string refuse) {
    if (refuse) {
        # debug-builtin-guard: released-socket.qtest skips without library debugging
        call_function("dbg_refuse_destructor", refuse);
    }
    try {
        delete obj;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

Socket sub make_listener() {
    Socket listener();
    listener.bindINET("127.0.0.1", 0, True, AF_INET);
    listener.listen();
    return listener;
}

Socket sub accept(Socket listener) {
    *Socket server = listener.accept(HangGuard);
    if (!server) {
        throw "ACCEPT-ERROR", "the connection was not accepted";
    }
    return server;
}

# deletes the object while a thread waits in a call of it for a server that never answers
/* maker: makes the object for a port; call: the call that waits; the result has the end of the deletion, of the call,
   and of the connection as the server sees it
*/
string sub in_use(code maker, code call, bool fail, *string refuse) {
    Socket listener = make_listener();
    int port = listener.getSocketInfo().port;
    object obj = make(object sub () { return maker(port); }, fail);
    Queue q();
    int tid = background sub (object o) {
        try {
            call(o, port);
            q.push("no exception");
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }(obj);
    Socket server = accept(listener);
    # debug-builtin-guard: released-socket.qtest skips without library debugging
    if (!call_function("dbg_wait_for_cancellable_wait", tid, 60000)) {
        return "the thread does not wait";
    }
    string rv = end(obj, refuse);
    try {
        rv += " / " + q.get(HangGuard);
    } catch (hash<ExceptionInfo> ex) {
        return rv + " / not ended: " + ex.err;
    }
    # the data that a client sent before is read first
    try {
        while (True) {
            server.recv(0, HangGuard);
        }
    } catch (hash<ExceptionInfo> ex) {
        rv += " / " + ex.err;
    }
    return rv;
}

# deletes the alias of the connection socket of a server, which is the last holder of that socket
string sub alias(*string refuse) {
    Socket listener = make_listener();
    Socket client();
    client.connect("127.0.0.1:" + listener.getSocketInfo().port, HangGuard);
    *Socket server = accept(listener);
    server.setServerOwned();
    object alias = server.getServerAlias();
    remove server;
    string rv = end(alias, refuse);
    try {
        client.recv(1, HangGuard);
    } catch (hash<ExceptionInfo> ex) {
        return rv + " / " + ex.err;
    }
    return rv + " / data";
}

sub run(string name, string cls, code maker, code call) {
    printf("%s, deleted: %s\n", name, in_use(maker, call, False));
    printf("%s, destructor refused: %s\n", name, in_use(maker, call, False, cls));
    printf("%s, constructor failed: %s\n", name, in_use(maker, call, True));
}

run("socket", "Socket", object sub (int port) { return new TestSocket(); }, sub (object o, int port) {
    Socket s = cast<Socket>(o);
    s.connect("127.0.0.1:" + port, HangGuard);
    s.recv(1, CallTimeout);
});
run("HTTP client", "HTTPClient", object sub (int port) {
    return new TestHttpClient({
        "url": "http://127.0.0.1:" + port,
        "timeout": CallTimeout.durationMilliseconds(),
    });
}, sub (object o, int port) {
    cast<HTTPClient>(o).get("/");
});
run("FTP client", "FtpClient", object sub (int port) {
    return new TestFtpClient("ftp://user@127.0.0.1:" + port);
}, sub (object o, int port) {
    FtpClient f = cast<FtpClient>(o);
    f.setTimeout(CallTimeout);
    f.connect();
});
printf("alias, deleted: %s\n", alias());
printf("alias, destructor refused: %s\n", alias("Socket"));
