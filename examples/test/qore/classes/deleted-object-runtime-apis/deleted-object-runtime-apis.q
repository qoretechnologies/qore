#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a deleted object given to a runtime API that took it before it was deleted (qore#7779); see
# ../deleted-object-runtime-apis.qtest

%modern
%enable-all-warnings

#! the bound on every blocking wait: a hang guard only, never a timing assertion
const HangGuard = 60s;

class C {
    int value() {
        return 1;
    }
}

#! an operation implemented in Qore that waits for an event of its notifier, which never comes
class WaitingOperation inherits AbstractPollOperation<auto> {
    private {
        EventNotifier notifier;
    }

    constructor(EventNotifier notifier) {
        self.notifier = notifier;
    }

    string getGoal() {
        return "waiting";
    }

    string getState() {
        return "waiting";
    }

    bool goalReached() {
        return False;
    }

    *hash<SocketPollInfo> continuePoll() {
        return <SocketPollInfo>{"events": SOCK_POLLIN, "socket": notifier};
    }
}

#! a pollable object without a descriptor whose descriptor read deletes a socket that is polled before it
class Deleter inherits AbstractPollableIoObject {
    private {
        Socket victim;
        *Counter read;
        bool del;
    }

    constructor(Socket victim, bool del, *Counter read) {
        self.victim = victim;
        self.del = del;
        self.read = read;
    }

    int getPollableDescriptor() {
        if (del) {
            delete victim;
        }
        if (read) {
            read.dec();
        }
        # no descriptor: the element waits for its poll timeout
        return -1;
    }
}

sub show(string label, code c) {
    try {
        printf("%s: %s\n", label, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", label, ex.err, ex.desc);
    }
}

string sub kept(auto v) {
    if (!exists v) {
        return "no value";
    }
    # typename() takes any value as it is: a method call on a deleted object would raise an exception
    return typename(v);
}

sub queue_tests() {
    # a typed queue gives the object it held, though it was deleted after it was queued
    show("Queue<C>::tryGet() of a deleted object", string sub () {
        Queue<C> q();
        C c();
        C other = c;
        q.push(c);
        delete other;
        *hash<QueueTryResult<C>> r = q.tryGet();
        return sprintf("result: %s, value: %s, queue size: %d", kept(r), kept(r.value), q.size());
    });
    show("Queue<C>::tryPop() of a deleted object", string sub () {
        Queue<C> q();
        C c();
        C other = c;
        q.push(c);
        delete other;
        *hash<QueueTryResult<C>> r = q.tryPop();
        return sprintf("result: %s, value: %s, queue size: %d", kept(r), kept(r.value), q.size());
    });
    show("Queue<C>::tryGet() of an object", string sub () {
        Queue<C> q();
        q.push(new C());
        *hash<QueueTryResult<C>> r = q.tryGet();
        return sprintf("value: %d", r.value.value());
    });
}

sub controller_tests() {
    # the result and the last state event of an operation canceled by the deletion of its object keep the operation
    # and its socket
    show("cancel by deletion", string sub () {
        string key = sprintf("deleted-object-runtime-apis-%d", gettid());
        EventNotifier n();
        WaitingOperation op(n);
        # a second reference to the operation's object, which the deletion below deletes
        object op_ref = op;
        Queue<hash<SocketPollStateInfo>> sq();
        Queue<hash<SocketPollResultInfo>> rq = AsyncIoController::submit(<SocketPollOperationInfo>{
            "sock": n,
            "spop": op,
            "owner": key,
            "key": key,
            "to": -1s,
            "stateQueue": sq,
        });
        on_exit AsyncIoController::cancelByOwner(key);
        # the operation is in the cache of an I/O thread
        AsyncIoController::getInfo();
        delete op;
        hash<SocketPollResultInfo> r = rq.get(HangGuard);
        hash<SocketPollStateInfo> last;
        while (*hash<QueueTryResult<hash<SocketPollStateInfo>>> h = sq.tryGet()) {
            last = h.value;
        }
        string rv = sprintf("canceled: %y, spop: %s (deleted: %y), sock: %s; last event: done: %y, spop: %s, sock: %s",
            r.canceled, kept(r.spop), r.spop == op_ref && !(op_ref instanceof AbstractPollOperation), kept(r.sock),
            last.done, kept(last.spop), kept(last.sock));
        remove op_ref;
        return rv;
    });
}

sub poll_tests() {
    Socket l();
    l.bind("127.0.0.1:0");
    l.listen();
    int port = l.getSocketInfo().port;

    # a socket deleted after its element is read, before it is polled, is closed for the poll, and a deleted socket
    # has no element in the result
    show("Socket::poll(): a socket deleted before it is polled", string sub () {
        Socket s1();
        s1.connect("127.0.0.1:" + port);
        Socket a1 = l.accept();
        Socket s2();
        s2.connect("127.0.0.1:" + port);
        Socket a2 = l.accept();
        a2.send("x");
        Socket victim = s1;
        list<hash<SocketPollInfo>> r = Socket::poll((
            <SocketPollInfo>{"events": SOCK_POLLIN, "socket": s1},
            <SocketPollInfo>{"events": SOCK_POLLIN, "socket": s2},
            <SocketPollInfo>{"events": SOCK_POLLIN, "socket": new Deleter(victim, True), "poll_timeout_ms": 100},
        ), HangGuard);
        return sprintf("elements: %d, s2: %y", r.size(), (map $1.events, r, $1.socket == s2));
    });

    # a socket deleted while it is polled has no element in the result (option d of qore#7779)
    show("Socket::poll(): a socket deleted while it is polled", string sub () {
        Socket s1();
        s1.connect("127.0.0.1:" + port);
        Socket a1 = l.accept();
        Socket s2();
        s2.connect("127.0.0.1:" + port);
        Socket a2 = l.accept();
        Socket victim = s1;
        Counter read(1);
        # the socket is deleted after its element was read, and before the poll can end: s2 is readable only after
        # the deletion
        background sub () {
            read.waitForZero();
            delete victim;
            a2.send("x");
        }();
        list<hash<SocketPollInfo>> r = Socket::poll((
            <SocketPollInfo>{"events": SOCK_POLLIN, "socket": s1},
            <SocketPollInfo>{"events": SOCK_POLLIN, "socket": s2},
            <SocketPollInfo>{"events": SOCK_POLLIN, "socket": new Deleter(victim, False, read),
                "poll_timeout_ms": HangGuard.durationMilliseconds()},
        ), HangGuard);
        # the poll ends when s2 is readable, or before if the deletion ends it: only s2 can have an element
        return sprintf("elements of other sockets than s2: %d", (select r, $1.socket != s2).size());
    });
}

queue_tests();
controller_tests();
poll_tests();
