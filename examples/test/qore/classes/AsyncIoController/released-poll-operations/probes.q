# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the program of asyncio_released_poll_operations.qtest: the end of poll operations, notifiers and connections with and
# without their destructor

%modern

# the bound on every blocking wait: a hang guard only
const HangGuard = 60s;

# makes the constructors of the classes below fail after they have kept their object
class Kept {
    public {
        static *object obj;
        static bool fail = False;
        # gets a value for each step of an operation implemented in Qore
        static Queue<bool> steps();
    }

    static check(object obj) {
        if (Kept::fail) {
            Kept::obj = obj;
            throw "TEST-ERROR", "not made";
        }
    }
}

# a C++ operation that waits for a request without a time limit of the controller
class IdleOperation inherits HttpIdlePollOperationBase {
    constructor(Socket sock) : HttpIdlePollOperationBase(sock, 1h) {
        Kept::check(self);
    }
}

# an object with the C++ operations of two base classes; the controller continues the first one
class TwoOperations inherits HttpIdlePollOperationBase, PollPipeline {
    constructor(Socket sock) : HttpIdlePollOperationBase(sock, 1h), PollPipeline("second") {
        Kept::check(self);
    }

    string getGoal() {
        return "two";
    }

    string getState() {
        return "waiting";
    }

    bool goalReached() {
        return False;
    }
}

# an operation implemented in Qore that waits for data
class QoreOperation inherits AbstractPollOperation<auto> {
    private {
        Socket sock;
    }

    constructor(Socket sock) {
        self.sock = sock;
        Kept::check(self);
    }

    string getGoal() {
        return "recv";
    }

    string getState() {
        return "receiving";
    }

    bool goalReached() {
        return False;
    }

    *hash<SocketPollInfo> continuePoll() {
        Kept::steps.push(True);
        return <SocketPollInfo>{
            "events": SOCK_POLLIN,
            "socket": sock,
        };
    }
}

class TestNotifier inherits EventNotifier {
    constructor() {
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
        # debug-builtin-guard: asyncio_released_poll_operations.qtest skips without library debugging
        call_function("dbg_refuse_destructor", refuse);
    }
    try {
        delete obj;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

# a connected socket pair; the client never sends anything
hash<auto> sub pair() {
    Socket listener();
    listener.bindINET("127.0.0.1", 0, True, AF_INET);
    listener.listen();
    Socket client();
    client.connect("127.0.0.1:" + listener.getSocketInfo().port, HangGuard);
    *Socket server = listener.accept(HangGuard);
    if (!server) {
        throw "ACCEPT-ERROR", "the connection was not accepted";
    }
    return {"client": client, "server": server};
}

# submits an operation without a timeout and deletes it; the controller must end it as canceled
string sub operation(code maker, bool fail, *string refuse) {
    hash<auto> p = pair();
    Socket sock = p.server;
    object op = make(object sub () { return maker(sock); }, fail);
    string key = sprintf("released-poll-operation-%d", getpid());
    on_exit AsyncIoController::cancelByOwner(key);
    Queue<hash<SocketPollResultInfo>> rq();
    AsyncIoController::submit(<SocketPollOperationInfo>{
        "sock": sock,
        "spop": op,
        "owner": key,
        "key": key,
        "to": -1s,
        "resultQueue": rq,
    });
    # the first step has started: an operation that is deleted before that ends with the error of the step, also if its
    # destructor runs.  waitForProcessing() returns when the I/O thread has the operation, which can be before the step;
    # it makes the step before it reads its next command, and cancelByOwner() waits for that command
    if (!AsyncIoController::waitForProcessing(HangGuard)) {
        return "the operation was not processed";
    }
    AsyncIoController::cancelByOwner(key + "-none");
    # a step in Qore is made by another thread
    if (op instanceof QoreOperation) {
        Kept::steps.get(HangGuard);
    }
    string rv = end(op, refuse);
    Kept::steps.clear();
    hash<auto> r;
    try {
        r = rq.get(HangGuard);
    } catch (hash<ExceptionInfo> ex) {
        return rv + " / not ended: " + ex.err;
    }
    return sprintf("%s / %s", rv, r.ex ? r.ex.err : (r.canceled ? "canceled" : "not canceled"));
}

int sub descriptors() {
    Dir d();
    d.chdir("/dev/fd");
    return d.list().size();
}

# deletes a notifier that a connection still holds, to signal it later: its descriptor is closed
string sub notifier(bool fail, *string refuse) {
    AbstractHttpPollConnection conn();
    object n = make(object sub () { return new TestNotifier(); }, fail);
    conn.registerReadyNotifier(cast<EventNotifier>(n));
    int before = descriptors();
    string rv = end(n, refuse);
    int closed = before - descriptors();
    # signals a notifier that is closed
    conn.onConnectionReady();
    return sprintf("%s / %d closed", rv, closed);
}

# deletes a connection: the server sees its end
string sub connection(*string refuse) {
    Socket listener();
    listener.bindINET("127.0.0.1", 0, True, AF_INET);
    listener.listen();
    object conn = new Http1Connection("127.0.0.1", listener.getSocketInfo().port);
    cast<Http1Connection>(conn).waitForReady(60000);
    *Socket server = listener.accept(HangGuard);
    if (!server) {
        throw "ACCEPT-ERROR", "the connection was not accepted";
    }
    string rv = end(conn, refuse);
    try {
        server.recv(1, HangGuard);
    } catch (hash<ExceptionInfo> ex) {
        return rv + " / " + ex.err;
    }
    return rv + " / data";
}

# the notifiers come first: no I/O thread opens a descriptor meanwhile
printf("notifier, deleted: %s\n", notifier(False));
printf("notifier, destructor refused: %s\n", notifier(False, "EventNotifier"));
printf("notifier, constructor failed: %s\n", notifier(True));

code idle = object sub (Socket sock) { return new IdleOperation(sock); };
printf("C++ operation, deleted: %s\n", operation(idle, False));
printf("C++ operation, destructor refused: %s\n", operation(idle, False, "HttpIdlePollOperationBase"));
printf("C++ operation, constructor failed: %s\n", operation(idle, True));

code recv = object sub (Socket sock) { return sock.startPollRecvString(4); };
printf("socket operation, deleted: %s\n", operation(recv, False));
printf("socket operation, destructor refused: %s\n", operation(recv, False, "SocketPollOperation"));

code two = object sub (Socket sock) { return new TwoOperations(sock); };
printf("two operations, deleted: %s\n", operation(two, False));
printf("two operations, first destructor refused: %s\n", operation(two, False, "HttpIdlePollOperationBase"));
printf("two operations, second destructor refused: %s\n", operation(two, False, "PollPipeline"));
printf("two operations, constructor failed: %s\n", operation(two, True));

code qore = object sub (Socket sock) { return new QoreOperation(sock); };
printf("Qore operation, deleted: %s\n", operation(qore, False));
printf("Qore operation, destructor refused: %s\n", operation(qore, False, "AbstractPollOperation"));
printf("Qore operation, constructor failed: %s\n", operation(qore, True));

printf("connection, deleted: %s\n", connection());
printf("connection, destructor refused: %s\n", connection("Http1Connection"));
