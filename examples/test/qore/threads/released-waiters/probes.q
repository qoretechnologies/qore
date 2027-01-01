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

# two threads that wait for the same lock
hashdecl PairCase {
    code make;
    # the current thread takes and gives back what the threads wait for
    code hold;
    code release;
    # what the two threads call, and how each gives back what it got
    list<code> wait;
    list<code> done;
    # False if the class is not a lock
    bool lock = True;
}

const WriteLock = sub (object o) { cast<RWLock>(o).writeLock(); };
const WriteUnlock = sub (object o) { cast<RWLock>(o).writeUnlock(); };
const ReadLock = sub (object o) { cast<RWLock>(o).readLock(); };
const ReadUnlock = sub (object o) { cast<RWLock>(o).readUnlock(); };
const Lock = sub (object o) { cast<Mutex>(o).lock(); };
const Unlock = sub (object o) { cast<Mutex>(o).unlock(); };
const Enter = sub (object o) { cast<Gate>(o).enter(); };
const Exit = sub (object o) { cast<Gate>(o).exit(); };
const Acquire = sub (object o) { cast<Semaphore>(o).acquire(); };
const Release = sub (object o) { cast<Semaphore>(o).release(); };

#! two threads wait on a condition for one event
class Event {
    public {
        AbstractSmartLock lock;
        Condition cond();
        bool ready = False;
    }

    constructor(AbstractSmartLock lock) {
        self.lock = lock;
    }
}

const NoCall = sub (object o) {};
const SignalMutex = sub (object o) {
    Event e = cast<Event>(o);
    AutoLock al(cast<Mutex>(e.lock));
    e.ready = True;
    e.cond.signal();
};
const SignalRWLock = sub (object o) {
    Event e = cast<Event>(o);
    AutoWriteLock al(cast<RWLock>(e.lock));
    e.ready = True;
    e.cond.signal();
};
const WaitMutex = sub (object o) {
    Event e = cast<Event>(o);
    AutoLock al(cast<Mutex>(e.lock));
    while (!e.ready) {
        e.cond.wait(e.lock);
    }
};
const WaitWriteLock = sub (object o) {
    Event e = cast<Event>(o);
    AutoWriteLock al(cast<RWLock>(e.lock));
    while (!e.ready) {
        e.cond.wait(e.lock);
    }
};
const WaitReadLock = sub (object o) {
    Event e = cast<Event>(o);
    AutoReadLock al(cast<RWLock>(e.lock));
    while (!e.ready) {
        e.cond.wait(e.lock);
    }
};

const Pairs = {
    "Mutex": <PairCase>{
        "make": object sub () { return new Mutex(); },
        "hold": Lock, "release": Unlock, "wait": (Lock, Lock), "done": (Unlock, Unlock),
    },
    "Gate": <PairCase>{
        "make": object sub () { return new Gate(); },
        "hold": Enter, "release": Exit, "wait": (Enter, Enter), "done": (Exit, Exit),
    },
    "RWLock writers": <PairCase>{
        "make": object sub () { return new RWLock(); },
        "hold": WriteLock, "release": WriteUnlock, "wait": (WriteLock, WriteLock), "done": (WriteUnlock, WriteUnlock),
    },
    "RWLock readers": <PairCase>{
        "make": object sub () { return new RWLock(); },
        "hold": WriteLock, "release": WriteUnlock, "wait": (ReadLock, ReadLock), "done": (ReadUnlock, ReadUnlock),
    },
    # the release wakes only the reader
    "RWLock reader and writer": <PairCase>{
        "make": object sub () { return new RWLock(); },
        "hold": WriteLock, "release": WriteUnlock, "wait": (ReadLock, WriteLock), "done": (ReadUnlock, WriteUnlock),
    },
    "Semaphore": <PairCase>{
        "make": object sub () { return new Semaphore(1); },
        "hold": Acquire, "release": Release, "wait": (Acquire, Acquire), "done": (Release, Release),
        "lock": False,
    },
    # one signal for two threads: the one that is cancelled does not use it up
    "Condition with a Mutex": <PairCase>{
        "make": object sub () { return new Event(new Mutex()); },
        "hold": NoCall, "release": SignalMutex, "wait": (WaitMutex, WaitMutex), "done": (NoCall, NoCall),
        "lock": False,
    },
    "Condition with a write lock": <PairCase>{
        "make": object sub () { return new Event(new RWLock()); },
        "hold": NoCall, "release": SignalRWLock, "wait": (WaitWriteLock, WaitWriteLock), "done": (NoCall, NoCall),
        "lock": False,
    },
    "Condition with a read lock": <PairCase>{
        "make": object sub () { return new Event(new RWLock()); },
        "hold": NoCall, "release": SignalRWLock, "wait": (WaitReadLock, WaitReadLock), "done": (NoCall, NoCall),
        "lock": False,
    },
};

# two threads wait; returns what each wait ended with, sorted
string sub end_pair(string name, hash<PairCase> c, bool destroy) {
    object o = c.make();
    c.hold(o);
    Queue tids();
    Queue results();
    foreach int i in (xrange(2)) {
        # the variables of the loop are shared by its closures
        code wait = c.wait[i];
        code done = c.done[i];
        background sub (object lock) {
            tids.push(gettid());
            try {
                wait(lock);
                results.push("no exception");
                done(lock);
            } catch (hash<ExceptionInfo> ex) {
                results.push(ex.err);
            }
        }(o);
    }
    list<int> waiters = (tids.get(60s), tids.get(60s));
    foreach int tid in (waiters) {
        # debug-builtin-guard: released-waiters.qtest skips without library debugging
        if (!call_function("dbg_wait_for_cancellable_wait", tid, 60000)) {
            printf("%s: a thread does not wait\n", name);
            exit(1);
        }
    }
    if (destroy) {
        # the lock is released and deleted before a thread that the release woke has run
        # debug-builtin-guard: as above
        call_function("dbg_release_and_destroy_lock", o);
        delete o;
    } else {
        # the thread that the release wakes is cancelled before it has seen that the lock is free
        # debug-builtin-guard: as above
        call_function("dbg_cancel_first_woken", waiters[0], waiters[1]);
        c.release(o);
    }
    list<string> l = ();
    try {
        l += results.get(30s);
        l += results.get(30s);
    } catch (hash<ExceptionInfo> ex) {
        # the thread would never end
        printf("%s: a thread still waits: %s (%s)\n", name, ex.err, l.join(","));
        exit(1);
    }
    return sort(l).join(",");
}

foreach hash<auto> i in (Pairs.pairIterator()) {
    hash<PairCase> c = i.value;
    try {
        if (c.lock) {
            printf("%s, released and deleted: %s\n", i.key, end_pair(i.key, c, True));
        }
        printf("%s, the woken thread cancelled: %s\n", i.key, end_pair(i.key, c, False));
    } catch (hash<ExceptionInfo> ex) {
        # a thread that still waits would keep the program running
        printf("%s: %s: %s\n", i.key, ex.err, ex.desc);
        exit(1);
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
