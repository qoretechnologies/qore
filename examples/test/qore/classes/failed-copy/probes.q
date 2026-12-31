# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

# the destructors that ran, in their order
class Log {
    public {
        static list<string> runs = ();
        static bool fail = False;
        static *Resource kept;
    }

    static string take() {
        string rv = runs.join(",");
        runs = ();
        return rv ? rv : "-";
    }
}

# what an object holds: closing it is noted, and it can be used only while it is open
class Handle {
    public {
        bool open = True;
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    close() {
        open = False;
        Log::runs += "close " + name;
    }
}

# owns a handle, and closes it in its destructor; its copies get a handle of their own at the end of copy()
class Resource {
    public {
        Handle h;
        string tag;
    }

    constructor(string tag) {
        self.tag = tag;
        h = new Handle(tag);
    }

    copy(Resource old) {
        if (Log::fail) {
            throw "COPY-ERROR", "Resource";
        }
        tag = old.tag + "'";
        h = new Handle(tag);
    }

    destructor() {
        Log::runs += "~Resource " + tag;
        h.close();
    }
}

# no copy() of its own
class Plain inherits Resource {
    constructor(string tag) : Resource(tag) {
    }

    destructor() {
        Log::runs += "~Plain " + tag;
    }
}

# the copy() of the base class ends, and that of this class fails
class Late inherits Resource {
    public {
        static bool fail = True;
    }

    constructor(string tag) : Resource(tag) {
    }

    copy(Late old) {
        if (fail) {
            throw "COPY-ERROR", "Late";
        }
    }

    destructor() {
        Log::runs += "~Late " + tag;
    }
}

# gives the copy to other code before it fails
class Published inherits Resource {
    constructor(string tag) : Resource(tag) {
    }

    copy(Published old) {
        Log::kept = self;
        throw "COPY-ERROR", "Published";
    }

    destructor() {
        Log::runs += "~Published " + tag;
    }
}

# copies itself until there is no stack left: the copy() of the innermost copy never starts
class Deep inherits Resource {
    constructor(string tag) : Resource(tag) {
    }

    copy(Deep old) {
        old.copy();
    }

    destructor() {
        Log::runs += "~Deep " + tag;
    }
}

# private data of builtin classes, and references to the copy itself
class WithQueue inherits Queue {
    public {
        *WithQueue me;
        code c;
    }

    copy(WithQueue old) {
        push("own");
        me = self;
        c = sub () { me = NOTHING; };
        throw "COPY-ERROR", "WithQueue";
    }

    destructor() {
        Log::runs += "~WithQueue";
    }
}

# holds its own lock when it fails
class WithMutex inherits Mutex {
    copy(WithMutex old) {
        lock();
        on_exit unlock();
        throw "COPY-ERROR", "WithMutex";
    }

    destructor() {
        Log::runs += "~WithMutex";
    }
}

class Noted {
    destructor() {
        Log::runs += "~Noted";
    }
}

# the private data of the copy hold the only reference to a value when it fails
class WithEvents inherits EventLoop {
    copy(WithEvents old) {
        addTimer(now() + 1h, new Noted());
        throw "COPY-ERROR", "WithEvents";
    }

    destructor() {
        Log::runs += "~WithEvents";
    }
}

# the same, and other code has the copy
class KeptEvents inherits EventLoop {
    public {
        static *KeptEvents kept;
    }

    copy(KeptEvents old) {
        addTimer(now() + 1h, new Noted());
        kept = self;
        throw "COPY-ERROR", "KeptEvents";
    }

    destructor() {
        Log::runs += "~KeptEvents";
    }
}

class Raiser {
    destructor() {
        throw "RAISER-ERROR", "destructor";
    }
}

# copy() ends, and the release of its parameter raises an exception
class ArgCleanup inherits Resource {
    constructor(string tag) : Resource(tag) {
    }

    copy(auto old) {
        old = new Raiser();
    }

    destructor() {
        Log::runs += "~ArgCleanup " + tag;
    }
}

# no copy() of its own: the inherited one ends, and the release of its parameter raises an exception
class PlainCleanup inherits ArgCleanup {
    constructor(string tag) : ArgCleanup(tag) {
    }

    destructor() {
        Log::runs += "~PlainCleanup " + tag;
    }
}

class Other {
    copy(Other old) {
        Log::runs += "Other copied";
    }

    destructor() {
        Log::runs += "~Other";
    }
}

# the same with a second base class, whose copy() does not run any more
class TwoBases inherits ArgCleanup, Other {
    constructor(string tag) : ArgCleanup(tag) {
    }
}

nothing sub delete_it(object o) {
    delete o;
}

# deletes the copy before its copy() has ended
class DeletedCopy inherits Resource {
    constructor(string tag) : Resource(tag) {
    }

    copy(DeletedCopy old) {
        delete_it(self);
    }

    destructor() {
        Log::runs += "~DeletedCopy " + tag;
    }
}

# another thread deletes the copy while its copy() waits
class DeletedByThread inherits Resource {
    constructor(string tag) : Resource(tag) {
    }

    copy(DeletedByThread old) {
        Counter deleted(1);
        DeletedByThread me = self;
        background sub () {
            on_exit deleted.dec();
            delete_it(me);
        }();
        deleted.waitForZero();
    }

    destructor() {
        Log::runs += "~DeletedByThread " + tag;
    }
}

# the copy is deleted before the copy() of the builtin base class
class DeletedBeforeBuiltin inherits DeletedCopy, Queue {
    constructor(string tag) : DeletedCopy(tag) {
    }

    destructor() {
        Log::runs += "~DeletedBeforeBuiltin " + tag;
    }
}

string sub copy_only(object o) {
    try {
        o.copy();
        return "returned";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub try_copy(object o) {
    try {
        object c = o.copy();
        return "copied " + c.className();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub state(Resource r) {
    return r.h.open ? "open" : "closed";
}

list<string> sub probes() {
    list<string> l = ();
    Log::take();
    {
        Resource r("a");
        Log::fail = True;
        l += "copy() raises: " + try_copy(r) + " " + state(r) + " " + Log::take();
        Log::fail = False;
        l += "copy() succeeds: " + try_copy(r) + " " + state(r) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        Plain p("b");
        Log::fail = True;
        l += "base copy() raises: " + try_copy(p) + " " + state(p) + " " + Log::take();
        Log::fail = False;
        l += "base copy() succeeds: " + try_copy(p) + " " + state(p) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        Late o("c");
        Late::fail = True;
        l += "derived copy() raises: " + try_copy(o) + " " + state(o) + " " + Log::take();
        Log::fail = True;
        l += "both would raise: " + try_copy(o) + " " + state(o) + " " + Log::take();
        Log::fail = Late::fail = False;
        l += "both succeed: " + try_copy(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        Published o("d");
        string err = try_copy(o);
        l += "published copy: " + err + " " + state(o) + " " + Log::take() + " " + Log::kept.tag;
        Log::kept = NOTHING;
        l += "released later: " + state(o) + " " + Log::take();
        try_copy(o);
        *Resource kept = Log::kept;
        delete kept;
        l += "deleted later: " + state(o) + " " + Log::take();
        Log::kept = NOTHING;
    }
    l += "the original: " + Log::take();
    {
        Deep o("e");
        l += "copy() does not start: " + try_copy(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        WithQueue q();
        q.push(1);
        l += sprintf("builtin base class: %s size %d %s", try_copy(q), q.size(), Log::take());
        WithEvents e();
        l += sprintf("values of private data: %s size %d %s", try_copy(e), e.timerCount(), Log::take());
        KeptEvents k();
        string err = try_copy(k);
        l += sprintf("values of a kept copy: %s size %d %s", err, KeptEvents::kept.timerCount(), Log::take());
        KeptEvents::kept = NOTHING;
        l += "values released later: " + Log::take();
        try_copy(k);
        delete KeptEvents::kept;
        l += "values deleted later: " + Log::take();
        WithMutex m();
        l += sprintf("held lock: %s lock %d %s", try_copy(m), m.trylock(), Log::take());
        m.unlock();
    }
    l += "the originals: " + Log::take();
    {
        ArgCleanup o("f");
        l += "after the end of copy(): " + try_copy(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        PlainCleanup o("g");
        l += "after the end of the inherited copy(): " + try_copy(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        TwoBases o("h");
        l += "before the copy() of the second base class: " + try_copy(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        DeletedCopy o("i");
        l += "deleted in copy(): " + copy_only(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        DeletedByThread o("j");
        l += "deleted by another thread in copy(): " + copy_only(o) + " " + state(o) + " " + Log::take();
    }
    l += "the original: " + Log::take();
    {
        DeletedBeforeBuiltin o("k");
        o.push(1);
        l += sprintf("deleted before the builtin copy(): %s %s size %d %s", copy_only(o), state(o), o.size(),
            Log::take());
    }
    l += "the original: " + Log::take();
    return l;
}
