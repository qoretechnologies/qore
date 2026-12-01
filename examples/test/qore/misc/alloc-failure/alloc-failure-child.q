#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# run by alloc-failure.qtest: makes an allocation of a string's or a list's storage fail in an operation
# (dbg_fail_allocation(), debug builds only; an allocation of at least 64 KiB, which only the operation makes), and
# prints what the code got and that the process goes on; usage: alloc-failure-child.q <scenario>

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"

%requires HttpServerUtil
%requires HttpServer

%exec-class AllocFailureChild

#! makes the next allocation of a string's or a list's storage in this thread fail
sub fail_next_allocation() {
    call_function("dbg_fail_allocation", 1, 65536);
}

sub disarm() {
    call_function("dbg_fail_allocation", 0);
    call_function("dbg_fail_allocation", 0, -1);
}

#! makes the \a n th creation of a hash member that follows in this thread fail; 0: none
sub fail_hash_member(int n) {
    if (n) {
        call_function("dbg_fail_allocation", n, -1);
    }
}

#! the number of hashes that exist in the process
int sub live_hashes() {
    return call_function("dbg_live_hash_count");
}

#! the request handler of the server scenario: "/fail" fails for lack of memory in builtin code
class FailHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        if (hdr.path == "fail") {
            try {
                fail_next_allocation();
                string str = strmul("x", 100000);
                disarm();
                return makeResponse(200, sprintf("no exception: %d", str.size()));
            } catch (hash<ExceptionInfo> ex) {
                disarm();
                return makeResponse(503, ex.err);
            }
        }
        if (hdr.path == "fail-uncaught") {
            fail_next_allocation();
            on_exit disarm();
            string str = strmul("x", 100000);
            return makeResponse(200, sprintf("no exception: %d", str.size()));
        }
        return makeResponse(200, "pong");
    }
}

#! grows a list with an operation of the function itself (no builtin code), in which the allocation fails
int sub grow_list(int n) {
    list<int> l = ();
    for (int i = 0; i < n; ++i) {
        l += i;
    }
    return l.size();
}

#! grows a string with an operation of the function itself
int sub grow_string(int n) {
    string str = "";
    for (int i = 0; i < n; ++i) {
        str += "x";
    }
    return str.size();
}

#! grows a list that a closure refers to
int sub grow_closure_local(int n) {
    list<int> l = ();
    code size = int sub () { return l.size(); };
    for (int i = 0; i < n; ++i) {
        l += i;
    }
    return size();
}

#! a function between the caller and the function whose allocation fails
int sub grow_nested(int n) {
    int rv = grow_list(n);
    return rv;
}

#! grows a list of floats with the operation that native code makes without a runtime helper that handles a failed
#! allocation (qore_rt_list_push_float_in_place_unchecked())
int sub grow_floats(int n) {
    list<float> l = ();
    for (int i = 0; i < n; ++i) {
        float f = i * 1.5;
        push l, f;
    }
    return l.size();
}

#! calls grow_floats() directly: native code makes the call without a runtime helper
int sub grow_floats_nested(int n) {
    int rv = grow_floats(n);
    return rv;
}

#! makes a list with map, which grows it, while holding a lock
int sub grow_map_locked(Mutex m, int n) {
    AutoLock al(m);
    list<int> l = map $1, xrange(n);
    return l.size();
}

#! grows a list of floats as grow_floats() while holding a lock
int sub grow_floats_locked(Mutex m, int n) {
    AutoLock al(m);
    list<float> l = ();
    for (int i = 0; i < n; ++i) {
        float f = i * 1.5;
        push l, f;
    }
    return l.size();
}

#! grows a list with an on_exit handler that uses a local
int sub grow_on_exit(reference<list<string>> log, int n) {
    string tag = sprintf("on_exit %d", n);
    on_exit log += tag;
    list<int> l = ();
    for (int i = 0; i < n; ++i) {
        l += i;
    }
    return l.size();
}

#! counts the objects created and destroyed
class Counted {
    public {
        static int created = 0;
        static int destroyed = 0;
    }

    constructor() {
        ++created;
    }

    destructor() {
        ++destroyed;
    }
}

#! pushes new objects to a list
int sub push_objects(int n) {
    list<Counted> l = ();
    for (int i = 0; i < n; ++i) {
        push l, new Counted();
    }
    return l.size();
}

#! maps a list of a known size: the IR (CreateSizedList) and native code make the result with the size of the source
int sub map_sized(list<int> l) {
    return (map $1 + 1, l).size();
}

#! makes a list of new objects with map
int sub map_objects(int n) {
    list<Counted> l = map new Counted(), xrange(n);
    return l.size();
}

#! stores new objects past the end of a list
int sub index_objects(int n) {
    list<Counted> l = ();
    for (int i = 0; i < n; ++i) {
        l[i] = new Counted();
    }
    return l.size();
}

#! stores a new object in a new key of a hash
int sub hash_objects(int n) {
    hash<auto> h = {};
    h."key" = new Counted();
    return h.size() + n - 1;
}

#! stores a new object in a new key of a hash that the store creates (qore#7763)
int sub hash_new_objects(int fail_at) {
    *hash<auto> h;
    fail_hash_member(fail_at);
    h."key" = new Counted();
    return h.size();
}

#! as hash_new_objects(), using the value of the assignment
int sub hash_new_result_objects(int fail_at) {
    *hash<auto> h;
    fail_hash_member(fail_at);
    auto v = (h."key" = new Counted());
    return h.size() + (v ? 0 : 1);
}

#! as hash_new_objects() with a key that is not constant
int sub hash_new_dynamic_objects(int fail_at) {
    *hash<auto> h;
    string k = "key";
    fail_hash_member(fail_at);
    h{k} = new Counted();
    return h.size();
}

#! makes a hash with a key that is not constant
int sub make_hash_objects(int fail_at) {
    string k = "key";
    fail_hash_member(fail_at);
    hash<auto> h = {k: new Counted()};
    return h.size();
}

#! makes hashes with constant keys
int sub make_hash_1_objects(int fail_at) {
    fail_hash_member(fail_at);
    hash<auto> h = {"a": new Counted()};
    return h.size();
}

int sub make_hash_2_objects(int fail_at) {
    fail_hash_member(fail_at);
    hash<auto> h = {"a": new Counted(), "b": new Counted()};
    return h.size();
}

int sub make_hash_3_objects(int fail_at) {
    fail_hash_member(fail_at);
    hash<auto> h = {"a": new Counted(), "b": new Counted(), "c": new Counted()};
    return h.size();
}

#! makes a hash with the hash map operator
int sub hash_map_objects(int fail_at) {
    fail_hash_member(fail_at);
    hash<auto> h = map {$1.toString(): new Counted()}, (1, 2);
    return h.size();
}

#! changes a copy of a hash, which copies it
int sub hash_copy_objects(int fail_at) {
    hash<auto> h = {"a": new Counted(), "b": new Counted()};
    hash<auto> h2 = h;
    fail_hash_member(fail_at);
    h2."c" = h."a";
    return h.size() + h2.size();
}

#! holds a hash
class Box {
    public {
        hash<auto> h;
    }
}

#! removes a slice of the hash that the object holds
int sub slice_objects(Box b, int fail_at) {
    fail_hash_member(fail_at);
    hash<auto> r = remove b.h{"a", "b"};
    return r.size();
}

#! holds objects in members
class Pair {
    public {
        auto a;
        auto b;
    }
}

#! removes a slice of the object's members
int sub object_slice_objects(Pair p, int fail_at) {
    fail_hash_member(fail_at);
    hash<auto> r = remove p{"a", "b"};
    return r.size();
}

#! grows a list in a method
class Grower {
    int grow(int n) {
        list<int> l = ();
        for (int i = 0; i < n; ++i) {
            l += i;
        }
        return l.size();
    }
}

#! the number of lists that exist in the process, without the empty lists that the thread keeps for reuse as
#! implicit or call argument lists, whose number changes with the calls that it makes (qore#8056)
int sub live_lists() {
    return call_function("dbg_live_list_count");
}

#! a function called with an object made for the call, a temporary argument that the call takes over
int sub arg_function(Counted c, int n) {
    return n;
}

#! the targets of the method calls of arg_list_call()
class ArgListTarget {
    static int staticMethod(Counted c, int n) {
        return n;
    }

    int method(Counted c, int n) {
        return n;
    }

    int selfCall(int n) {
        return method(new Counted(), n);
    }
}

#! a subclass, whose objects make a call with named arguments of a method of ArgListTarget resolve its variant at run
#! time
class ArgListSub inherits ArgListTarget {
}

#! a subclass of Dir, whose objects make a call with named arguments of a method of Dir resolve its variant at run time
class ArgListDir inherits Dir {
}

#! makes a call of the shape \a name with the \a n th allocation of a string's or a list's storage failing from the
#! start of the call; the call is made in a function of its own: compiled code ends the function in which an allocation
#! fails with the exception (see compiled())
int sub arg_list_call(string name, Dir d, ArgListTarget t, code c, int n) {
    call_function("dbg_fail_allocation", n, 0);
    switch (name) {
        # a call of a builtin method with named arguments: its argument list is made when the call is made
        case "named-builtin":
            return d.listNames(regex: "^no-such-entry-7466", regex_options: 0).size();
        # the same with named arguments bound to the parameters at run time, which took the reference of an argument
        # before its slot could be allocated
        case "named-method":
            return t.method(c: new Counted(), n: n);
        case "function":
            return arg_function(new Counted(), n);
        case "static":
            return ArgListTarget::staticMethod(new Counted(), n);
        case "method":
            return t.method(new Counted(), n);
        case "self":
            return t.selfCall(n);
        case "closure":
            return c(new Counted(), n);
        case "call-function":
            return call_function(\arg_function(), new Counted(), n);
    }
    return 0;
}

class AllocFailureChild {
    constructor() {
        switch (ARGV[0]) {
            case "compiled": compiled(); break;
            case "locked": locked(); break;
            case "counts": counts(); break;
            case "sized-list": sizedList(True); break;
            case "sized-list-no-count": sizedList(False); break;
            case "member-counts": memberCounts(); break;
            case "arg-lists": argLists(True); break;
            case "arg-lists-no-objects": argLists(False); break;
            case "locked-unhandled": lockedUnhandled(); break;
            case "unhandled-direct": unhandled(False); break;
            case "unhandled-nested": unhandled(True); break;
            case "builtin": builtin(); break;
            case "callback": callback(); break;
            case "thread": thread(); break;
            case "server": server(); break;
            case "statement": statement(); break;
        }
    }

    #! builtin code (strmul()) that cannot allocate the string fails with a catchable exception
    static builtin() {
        try {
            fail_next_allocation();
            string s = strmul("x", 100000);
            printf("no exception: %d\n", s.size());
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        # the thread goes on
        printf("again: %d\n", strmul("x", 100000).size());
    }

    #! an operation whose own allocation fails (no builtin code is called) in a try block of the same function: the AST
    #! interpreter fails the statement, the other modes and compiled code the runtime helper of the operation
    static statement() {
        list<int> l = ();
        try {
            fail_next_allocation();
            for (int i = 0; i < 100000; ++i) {
                l += i;
            }
            printf("no exception: %d\n", l.size());
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        # the list that could not grow keeps its elements and grows again
        int n = l.size();
        bool ok = n > 0 && l[n - 1] == n - 1;
        l += n;
        printf("list: %y\n", ok && l.size() == n + 1 && l[n] == n);
        # the same for a string
        string str = "";
        try {
            fail_next_allocation();
            for (int i = 0; i < 100000; ++i) {
                str += "x";
            }
            printf("no exception: %d\n", str.size());
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        n = str.size();
        ok = n > 0 && str == strmul("x", n);
        str += "y";
        printf("string: %y\n", ok && str.size() == n + 1 && str[n] == "y");
        l = ();
        printf("again: %d\n", strmul("x", 100000).size());
    }

    #! an operation of a called function itself (no builtin code) that cannot allocate its memory fails the call; the
    #! caller catches the exception, and the function runs again; the calls are direct calls, not calls of closures
    static compiled() {
        Grower g();
        # the functions are called often enough to be compiled in the tiered mode
        for (int i = 0; i < 50; ++i) {
            grow_list(10);
            grow_string(10);
            grow_closure_local(10);
            grow_nested(10);
            g.grow(10);
        }
        # a local of the caller, which must keep its value
        string caller_local = "caller";
        try {
            fail_next_allocation();
            printf("list: no exception: %d\n", grow_list(100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("list: caught %s\n", ex.err);
        }
        disarm();
        printf("list: again: %d\n", grow_list(100000));
        try {
            fail_next_allocation();
            printf("string: no exception: %d\n", grow_string(100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("string: caught %s\n", ex.err);
        }
        disarm();
        printf("string: again: %d\n", grow_string(100000));
        try {
            fail_next_allocation();
            printf("closure-local: no exception: %d\n", grow_closure_local(100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("closure-local: caught %s\n", ex.err);
        }
        disarm();
        printf("closure-local: again: %d\n", grow_closure_local(100000));
        try {
            fail_next_allocation();
            printf("nested: no exception: %d\n", grow_nested(100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("nested: caught %s\n", ex.err);
        }
        disarm();
        printf("nested: again: %d\n", grow_nested(100000));
        try {
            fail_next_allocation();
            printf("method: no exception: %d\n", g.grow(100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("method: caught %s\n", ex.err);
        }
        disarm();
        printf("method: again: %d\n", g.grow(100000));
        printf("caller local: %s\n", caller_local);
    }

    #! a map whose result, made with the size of its source, cannot get its storage fails with the exception, and the
    #! result list is released: as many lists exist as before (qore#7466); the lists are not counted with \a count
    #! False (the AST interpreter, which holds one list more after a failed allocation, not lost)
    static sizedList(bool count) {
        list<int> small = (1, 2, 3, 4);
        for (int i = 0; i < 50; ++i) {
            map_sized(small);
        }
        list<int> l = range(99999);
        int lists = live_lists();
        try {
            fail_next_allocation();
            printf("no exception: %d\n", map_sized(l));
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        if (count) {
            printf("lists: %d\n", live_lists() - lists);
        }
        printf("again: %d\n", map_sized(l));
    }

    #! the value that an operation of compiled code was storing when its list could not grow is released: as many
    #! objects are destroyed as were created
    static counts() {
        for (int i = 0; i < 50; ++i) {
            push_objects(10);
            map_objects(10);
            index_objects(10);
            hash_objects(10);
        }
        foreach string name in (("push", "map", "index", "hash")) {
            try {
                if (name == "hash") {
                    # the next creation of a hash member fails
                    call_function("dbg_fail_allocation", 1, -1);
                } else {
                    fail_next_allocation();
                }
                switch (name) {
                    case "push": push_objects(100000); break;
                    case "map": map_objects(100000); break;
                    case "index": index_objects(100000); break;
                    case "hash": hash_objects(100000); break;
                }
                printf("%s: no exception\n", name);
            } catch (hash<ExceptionInfo> ex) {
                printf("%s: caught %s\n", name, ex.err);
            }
            disarm();
            printf("%s: balanced: %y\n", name, Counted::created == Counted::destroyed);
        }
    }

    #! the code of each case of memberCounts() with the creation of the hash member to fail (0: none)
    static int memberCase(string name, int fail_at) {
        switch (name) {
            case "hash-new": return hash_new_objects(fail_at);
            case "hash-new-result": return hash_new_result_objects(fail_at);
            case "hash-new-dynamic": return hash_new_dynamic_objects(fail_at);
            case "make-hash": return make_hash_objects(fail_at);
            case "make-hash-1": return make_hash_1_objects(fail_at);
            case "make-hash-2": return make_hash_2_objects(fail_at);
            case "make-hash-3": return make_hash_3_objects(fail_at);
            case "hash-map": return hash_map_objects(fail_at);
            case "hash-copy": return hash_copy_objects(fail_at);
            case "object-slice": {
                Pair p();
                p.a = new Counted();
                p.b = new Counted();
                on_exit if (fail_at) {
                    # the member of the result for "a" exists; the one for "b" cannot be created: "b" stays
                    printf("%s: kept: a: %y b: %y\n", name, exists p.a, exists p.b);
                }
                return object_slice_objects(p, fail_at);
            }
        }
        Box b();
        b.h = {"a": new Counted(), "b": new Counted()};
        on_exit if (fail_at) {
            # the member of the result for "a" exists; the one for "b" cannot be created: "b" stays in the hash
            printf("%s: kept: %y\n", name, keys b.h);
        }
        return slice_objects(b, fail_at);
    }

    #! runs a case of memberCounts() whose hash member cannot be created; returns the number of hashes before
    static int memberFailure(string name, int fail_at) {
        int hashes = live_hashes();
        try {
            memberCase(name, fail_at);
            printf("%s: no exception\n", name);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: caught %s\n", name, ex.err);
        }
        disarm();
        return hashes;
    }

    #! the values and the new hash of an operation that cannot create a hash member are released once, and a value
    #! that a removal could not store in its result stays in the hash (qore#7763): as many objects are destroyed as
    #! were created, and as many hashes exist as before
    static memberCounts() {
        hash<string, int> cases = {
            "hash-new": 1,
            "hash-new-result": 1,
            "hash-new-dynamic": 1,
            "make-hash": 1,
            "make-hash-1": 1,
            "make-hash-2": 2,
            "make-hash-3": 3,
            "hash-map": 2,
            "hash-copy": 2,
            "slice": 2,
            "object-slice": 2,
        };
        for (int i = 0; i < 50; ++i) {
            foreach string name in (keys cases) {
                memberCase(name, 0);
            }
        }
        foreach hash<auto> c in (cases.pairIterator()) {
            int hashes = memberFailure(c.key, c.value);
            printf("%s: balanced: %y\n", c.key, Counted::created == Counted::destroyed);
            printf("%s: hashes: %d\n", c.key, live_hashes() - hashes);
        }
    }

    #! the calls whose argument list cannot be allocated, or another allocation of the call: each allocation of a
    #! string's or a list's storage that the call makes fails in turn; the call fails with the exception, and the
    #! argument lists that it made are released: as many lists exist as before, and as many objects are destroyed as
    #! were created (qore#7466; an argument list that could not get its storage was lost in the IR interpreter); the
    #! objects are not counted with \a objects False (the AST interpreter, whose evaluation of an argument list does
    #! not release the value that it could not store; see counts())
    static argLists(bool objects) {
        Dir d = new ArgListDir();
        ArgListTarget t = new ArgListSub();
        code c = int sub (Counted c, int n) { return n; };
        list<string> names = ("named-builtin", "named-method", "function", "static", "method", "self", "closure",
            "call-function");
        for (int i = 0; i < 50; ++i) {
            foreach string name in (names) {
                arg_list_call(name, d, t, c, 0);
            }
        }
        # a call that a mode makes without an argument list or another allocation (a direct call in the IR) does not
        # fail: only that some call failed is printed
        int failed = 0;
        foreach string name in (names) {
            int leaked = 0;
            int created = Counted::created;
            int destroyed = Counted::destroyed;
            for (int n = 1; n <= 12; ++n) {
                int lists = live_lists();
                try {
                    arg_list_call(name, d, t, c, n);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "MEMORY-ALLOCATION-ERROR") {
                        ++failed;
                    } else {
                        printf("%s: %d: %s: %s\n", name, n, ex.err, ex.desc);
                    }
                }
                # a call that made fewer allocations than n leaves the failure armed: then the call of disarm() takes
                # it, which disarms it as well
                try {
                    disarm();
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "MEMORY-ALLOCATION-ERROR") {
                        rethrow;
                    }
                }
                if (live_lists() != lists) {
                    printf("%s: allocation %d: %d list(s) left\n", name, n, live_lists() - lists);
                    ++leaked;
                }
            }
            printf("%s: lists: %d\n", name, leaked);
            if (objects) {
                printf("%s: balanced: %y\n", name, Counted::created - created == Counted::destroyed - destroyed);
            }
        }
        printf("failed: %y\n", failed > 0);
    }

    #! a function that holds a lock and runs an on_exit handler that uses a local fails with the exception: the lock
    #! is released, the handler runs, and the function runs again
    static locked() {
        Mutex m();
        list<string> log;
        for (int i = 0; i < 50; ++i) {
            grow_map_locked(m, 10);
            grow_on_exit(\log, 10);
        }
        log = ();
        try {
            fail_next_allocation();
            printf("no exception: %d\n", grow_map_locked(m, 100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        printf("lock free: %y\n", !m.lockOwner() && m.trylock() == 0);
        m.unlock();
        try {
            fail_next_allocation();
            printf("no exception: %d\n", grow_on_exit(\log, 100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        printf("log: %y\n", log);
        printf("again: %d\n", grow_map_locked(m, 100000));
    }

    #! a function that holds a lock makes an allocation that no runtime helper handles: in the AST and IR modes the
    #! call fails with the exception and the lock is released; native code ends the process with the message of the
    #! terminate handler, as its frames were left without their cleanup
    static lockedUnhandled() {
        Mutex m();
        for (int i = 0; i < 50; ++i) {
            grow_floats_locked(m, 10);
        }
        try {
            fail_next_allocation();
            printf("no exception: %d\n", grow_floats_locked(m, 100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        printf("lock free: %y\n", !m.lockOwner() && m.trylock() == 0);
        m.unlock();
        printf("again: %d\n", grow_floats_locked(m, 100000));
    }

    #! an allocation of native code that no runtime helper handles: in the AST and IR modes the call fails with the
    #! exception; native code ends the process with the message of the terminate handler
    static unhandled(bool nested) {
        for (int i = 0; i < 50; ++i) {
            nested ? grow_floats_nested(10) : grow_floats(10);
        }
        try {
            fail_next_allocation();
            printf("no exception: %d\n", nested ? grow_floats_nested(100000) : grow_floats(100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        disarm();
        printf("again: %d\n", nested ? grow_floats_nested(100000) : grow_floats(100000));
    }

    #! builtin code that calls Qore code (call_function()) whose builtin call fails
    static callback() {
        code c = int sub (int n) {
            fail_next_allocation();
            on_exit disarm();
            return strmul("x", n).size();
        };
        try {
            printf("no exception: %d\n", call_function(c, 100000));
        } catch (hash<ExceptionInfo> ex) {
            printf("caught %s\n", ex.err);
        }
        printf("again: %d\n", call_function(c, 10));
    }

    #! a background thread whose builtin call fails ends with the exception; the process goes on
    static thread() {
        Counter cnt(1);
        background sub () {
            on_exit cnt.dec();
            try {
                fail_next_allocation();
                string s = strmul("x", 100000);
                printf("no exception: %d\n", s.size());
            } catch (hash<ExceptionInfo> ex) {
                printf("caught %s\n", ex.err);
            }
            disarm();
        }();
        cnt.waitForZero();
        printf("again: %d\n", strmul("x", 100000).size());
    }

    #! a server keeps serving after a request fails for lack of memory
    static server() {
        HttpServer srv(<HttpServerOptionInfo>{});
        on_exit srv.stop();
        srv.setDefaultHandler("fail", new FailHandler());
        int port = srv.addListener(<HttpListenerOptionInfo>{"service": 0, "node": "127.0.0.1"}).port;
        string url = sprintf("http://127.0.0.1:%d/", port);
        foreach string path in ("ping", "fail", "ping", "fail-uncaught", "ping") {
            hash<auto> info;
            try {
                HTTPClient hc({"url": url});
                hc.get(path, NOTHING, \info);
            } catch (hash<ExceptionInfo> ex) {
            }
            *string body = info."response-body";
            printf("%s: %d %s\n", path, info."response-headers".status_code,
                body =~ /MEMORY-ALLOCATION-ERROR/ ? "MEMORY-ALLOCATION-ERROR" : body);
        }
    }
}
