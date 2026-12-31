# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the program of released-waiters.qtest: what a thread that waits on an object gets when the object ends

%modern
%no-child-restrictions

# the object whose constructor or copy() failed
class Kept {
    public {
        static *object obj;
        static bool fail = False;
    }

    static check(object o) {
        if (fail) {
            obj = o;
            throw "TEST-ERROR", "not made";
        }
    }
}

class TestCounter inherits Counter {
    constructor() : Counter(1) {
        Kept::check(self);
    }

    copy(TestCounter old) {
        Kept::check(self);
    }
}

class TestSemaphore inherits Semaphore {
    constructor() : Semaphore(1) {
        Kept::check(self);
    }

    copy(TestSemaphore old) {
        Kept::check(self);
    }
}

class TestWaitGroup inherits WaitGroup {
    constructor() {
        Kept::check(self);
    }

    copy(TestWaitGroup old) {
        Kept::check(self);
    }
}

class TestMutex inherits Mutex {
    constructor() {
        Kept::check(self);
    }

    copy(TestMutex old) {
        Kept::check(self);
    }
}

class TestRWLock inherits RWLock {
    constructor() {
        Kept::check(self);
    }

    copy(TestRWLock old) {
        Kept::check(self);
    }
}

class TestGate inherits Gate {
    constructor() {
        Kept::check(self);
    }

    copy(TestGate old) {
        Kept::check(self);
    }
}

class TestQueue inherits Queue {
    constructor() : Queue(1) {
        Kept::check(self);
    }

    copy(TestQueue old) {
        Kept::check(self);
    }
}

# a Channel cannot be copied
class TestChannel inherits Channel {
    constructor() : Channel(0) {
        Kept::check(self);
    }
}

# a Promise cannot be copied; its end wakes the thread that waits on its Future
class TestPromise inherits Promise<auto> {
    constructor() {
        Kept::check(self);
    }
}

# what is tested with an object of each class
hashdecl WaitCase {
    # the builtin class
    string cls;
    # makes an object
    code make;
    # makes the next call of "wait" block
    *code hold;
    # blocks until the object ends
    code wait;
    # False if objects of the class cannot be copied or derived from
    bool copies = True;
    bool derived = True;
}

const Cases = {
    "Counter": <WaitCase>{
        "cls": "Counter",
        "make": object sub () { return new TestCounter(); },
        "wait": sub (object o) { cast<Counter>(o).waitForZero(); },
    },
    "Semaphore": <WaitCase>{
        "cls": "Semaphore",
        "make": object sub () { return new TestSemaphore(); },
        "hold": sub (object o) { cast<Semaphore>(o).acquire(); },
        "wait": sub (object o) { cast<Semaphore>(o).acquire(); },
    },
    "WaitGroup": <WaitCase>{
        "cls": "WaitGroup",
        "make": object sub () { return new TestWaitGroup(); },
        "hold": sub (object o) { cast<WaitGroup>(o).add(1); },
        "wait": sub (object o) { cast<WaitGroup>(o).wait(); },
    },
    "WaitGroup with a timeout": <WaitCase>{
        "cls": "WaitGroup",
        "make": object sub () { return new TestWaitGroup(); },
        "hold": sub (object o) { cast<WaitGroup>(o).add(1); },
        "wait": sub (object o) { cast<WaitGroup>(o).wait(10m); },
    },
    "Mutex": <WaitCase>{
        "cls": "Mutex",
        "make": object sub () { return new TestMutex(); },
        "hold": sub (object o) { cast<Mutex>(o).lock(); },
        "wait": sub (object o) { cast<Mutex>(o).lock(); },
    },
    "RWLock writer": <WaitCase>{
        "cls": "RWLock",
        "make": object sub () { return new TestRWLock(); },
        "hold": sub (object o) { cast<RWLock>(o).writeLock(); },
        "wait": sub (object o) { cast<RWLock>(o).writeLock(); },
    },
    "RWLock reader": <WaitCase>{
        "cls": "RWLock",
        "make": object sub () { return new TestRWLock(); },
        "hold": sub (object o) { cast<RWLock>(o).writeLock(); },
        "wait": sub (object o) { cast<RWLock>(o).readLock(); },
    },
    "Gate": <WaitCase>{
        "cls": "Gate",
        "make": object sub () { return new TestGate(); },
        "hold": sub (object o) { cast<Gate>(o).enter(); },
        "wait": sub (object o) { cast<Gate>(o).enter(); },
    },
    "Queue reader": <WaitCase>{
        "cls": "Queue",
        "make": object sub () { return new TestQueue(); },
        "wait": sub (object o) { cast<Queue>(o).get(); },
    },
    "Queue writer": <WaitCase>{
        "cls": "Queue",
        "make": object sub () { return new TestQueue(); },
        "hold": sub (object o) { cast<Queue>(o).push(1); },
        "wait": sub (object o) { cast<Queue>(o).push(2); },
    },
    "Channel receiver": <WaitCase>{
        "cls": "Channel",
        "make": object sub () { return new TestChannel(); },
        "wait": sub (object o) { cast<Channel>(o).recv(); },
        "copies": False,
    },
    "Channel sender": <WaitCase>{
        "cls": "Channel",
        "make": object sub () { return new TestChannel(); },
        "wait": sub (object o) { cast<Channel>(o).send(1); },
        "copies": False,
    },
    "Future": <WaitCase>{
        "cls": "FutureImpl",
        "make": object sub () {
            # the Promise is kept: its end would end the wait as well
            promise = new Promise();
            return promise.getFuture();
        },
        "wait": sub (object o) { cast<Future>(o).get(); },
        "copies": False,
        "derived": False,
    },
    "Promise": <WaitCase>{
        "cls": "Promise",
        "make": object sub () { return new TestPromise(); },
        "wait": sub (object o) {
            # the thread keeps only the Future
            Future<auto> future = cast<Promise<auto>>(o).getFuture();
            future.get();
        },
        "copies": False,
    },
};

our *Promise promise;

# returns the codes of an exception and of those that follow it
list<string> sub codes(*hash<ExceptionInfo> ex) {
    list<string> l = ();
    while (ex) {
        l += ex.err;
        ex = ex.next;
    }
    return l;
}

# deletes the object while a thread waits on it; returns what the call that deletes it raised, and what the waiting call
# raised
string sub end_object(hash<WaitCase> c, object o, bool refuse) {
    if (c.hold) {
        call_function(c.hold, o);
    }
    Queue tids();
    Queue results();
    code wait = c.wait;
    background sub () {
        tids.push(gettid());
        try {
            wait(o);
            results.push("no exception");
        } catch (hash<ExceptionInfo> ex) {
            results.push(ex.err);
        }
    }();
    int tid = tids.get(60s);
    # debug-builtin-guard: released-waiters.qtest skips without library debugging
    if (!call_function("dbg_wait_for_cancellable_wait", tid, 60000)) {
        printf("%s: the thread does not wait\n", c.cls);
        exit(1);
    }
    list<string> raised = ();
    try {
        if (refuse) {
            # debug-builtin-guard: as above
            call_function("dbg_refuse_destructor", c.cls);
        }
        delete o;
    } catch (hash<ExceptionInfo> ex) {
        raised = codes(ex);
    }
    string result;
    try {
        result = results.get(30s);
    } catch (hash<ExceptionInfo> ex) {
        # the thread would never end
        printf("%s: the thread still waits: %s\n", c.cls, ex.err);
        exit(1);
    }
    return sprintf("%s / %s", raised.join(","), result);
}

# returns the object whose constructor or copy() failed
object sub failed(code make) {
    Kept::fail = True;
    on_exit {
        Kept::fail = False;
        Kept::obj = NOTHING;
    }
    try {
        make();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "TEST-ERROR") {
            rethrow;
        }
    }
    return Kept::obj;
}

foreach hash<auto> i in (Cases.pairIterator()) {
    hash<WaitCase> c = i.value;
    code make = c.make;
    printf("%s, deleted: %s\n", i.key, end_object(c, make(), False));
    printf("%s, destructor refused: %s\n", i.key, end_object(c, make(), True));
    if (c.derived) {
        printf("%s, constructor failed: %s\n", i.key, end_object(c, failed(make), False));
    }
    if (c.copies) {
        object orig = make();
        printf("%s, copy failed: %s\n", i.key, end_object(c, failed(object sub () { return orig.copy(); }), False));
        # the original is not concerned
        printf("%s, the original: %s\n", i.key, end_object(c, orig, False));
    }
}

# the lock that an AutoLock holds is released
{
    Mutex m();
    AutoLock al(m);
    list<string> raised = ();
    try {
        # debug-builtin-guard: as above
        call_function("dbg_refuse_destructor", "AutoLock");
        delete al;
    } catch (hash<ExceptionInfo> ex) {
        raised = codes(ex);
    }
    bool free = !m.trylock();
    printf("AutoLock, destructor refused: %s / %s\n", raised.join(","), free ? "free" : "held");
    if (free) {
        m.unlock();
    }
}
