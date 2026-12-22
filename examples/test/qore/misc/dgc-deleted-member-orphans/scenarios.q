# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Scenarios of dgc-deleted-member-orphans.qtest, run in a child process in each execution mode.  Each prints the number
# of the nodes it created that are still alive after it released everything (0: every destructor ran), and some print
# it while a node is still held as well.

%modern

our Counter destroyed();
# the nodes alive before the scenario that runs
our int before = 0;

#! A node of the graphs below; its destructor counts the nodes destroyed
class Node {
    public {
        *object x;
        *hash<auto> h;
        *object a;
        *list<auto> xs;
        *code c;
    }

    constructor() {
        destroyed.inc();
    }

    destructor() {
        destroyed.dec();
    }

    #! releases the closure; called while the object has a real reference, the reference of the call
    clear() {
        c = NOTHING;
    }
}

#! Builds a cycle a -> h -> b -> a whose hash x holds as well, with a -> x: x is in the cycle's recursive set
/** Deleting x releases its reference to the hash, which a holds still: no member is dereferenced, and the cycle of a
    and b is left with references from its own members only.
*/
Node sub make_shared(Node x) {
    Node a();
    Node b();
    b.a = a;
    a.h = {"b": b};
    a.x = x;
    x.h = a.h;
    return a;
}

#! deleting the member that shares the container leaves a garbage cycle that must be collected
sub delete_shared() {
    {
        Node x();
        make_shared(x);
        delete x;
    }
}

#! as make_shared(), with \a m nodes in the shared hash, each referencing a: the recursive set has m + 2 members
Node sub make_shared_n(Node x, int m) {
    Node a();
    hash<auto> h;
    for (int i = 0; i < m; ++i) {
        Node b();
        b.a = a;
        h{"b" + i} = b;
    }
    a.h = remove h;
    a.x = x;
    x.h = a.h;
    return a;
}

#! as delete_shared(), with sets of 3 to 40 members: the deletion keeps the other members on its stack up to a
#! number of them (RSetOrphans::InlineMembers), and in memory allocated for them beyond it
sub delete_shared_sizes() {
    for (int n = 3; n <= 40; ++n) {
        Node x();
        make_shared_n(x, n - 2);
        delete x;
    }
}

#! as make_shared(), with the container a list in the hash and two cycles hanging off it
sub make_shared_list(Node x) {
    Node a();
    Node b();
    Node c();
    b.a = a;
    c.a = b;
    a.h = {"l": (b, c)};
    a.x = x;
    x.h = a.h;
}

#! as delete_shared(), with the container a list; the locals of the graph are released before the deletion, so no
#! dereference follows it
sub delete_shared_list() {
    {
        Node x();
        make_shared_list(x);
        delete x;
    }
}

#! as make_shared(), but x references b itself instead of sharing the hash
sub make_direct(Node x) {
    Node a();
    Node b();
    b.a = a;
    a.h = {"b": b};
    a.x = x;
    x.a = b;
}

#! the deleted member holds its own reference to a member: releasing it dereferences the member, which rescans
sub delete_direct() {
    {
        Node x();
        make_direct(x);
        delete x;
    }
}

#! a member that is still referenced from outside the remaining cycle is not collected
sub delete_shared_held() {
    Node kept;
    {
        Node x();
        Node a = make_shared(x);
        kept = a;
        delete x;
    }
    # a and b are alive, x is deleted (its destructor ran)
    printf("delete_shared_held (held): %d\n", destroyed.getCount() - before);
    remove kept;
}

#! a reference to a member, held by another thread, defers the collection to its release
sub delete_shared_ref_thread() {
    Queue to_thread();
    Queue to_main();
    {
        Node x();
        Node a = make_shared(x);
        background sub () {
            # a reference from outside the set: a local variable of this thread
            Node mine = to_thread.get();
            to_main.push(True);
            # the main thread deletes x and releases its references meanwhile
            to_thread.get();
            remove mine;
            to_main.push(True);
        }();
        to_thread.push(a);
        to_main.get();
        remove a;
        delete x;
    }
    printf("delete_shared_ref_thread (held): %d\n", destroyed.getCount() - before);
    to_thread.push(True);
    to_main.get();
}

#! a container held by another thread keeps a member referenced from outside until it is released
sub delete_shared_container_thread() {
    Queue to_thread();
    Queue to_main();
    {
        Node x();
        Node a = make_shared(x);
        background sub () {
            hash<auto> h = to_thread.get();
            to_main.push(True);
            to_thread.get();
            remove h;
            to_main.push(True);
        }();
        to_thread.push(a.h);
        to_main.get();
        remove a;
        delete x;
    }
    printf("delete_shared_container_thread (held): %d\n", destroyed.getCount() - before);
    to_thread.push(True);
    to_main.get();
}

#! two threads delete two members of the same recursive set at the same time
sub delete_shared_concurrent() {
    Counter ready(2);
    Counter go(1);
    Counter done(2);
    {
        Node x1();
        Node x2();
        Node a();
        Node b();
        b.a = a;
        a.h = {"b": b};
        a.xs = (x1, x2);
        x1.h = a.h;
        x2.h = a.h;
        code del = sub (Node x) {
            ready.dec();
            go.waitForZero();
            delete x;
            done.dec();
        };
        background del(x1);
        background del(x2);
        remove x1;
        remove x2;
        remove a;
        remove b;
        ready.waitForZero();
        go.dec();
        done.waitForZero();
    }
}

#! many graphs at once in several threads
sub delete_shared_threads() {
    Counter done(8);
    for (int t = 0; t < 8; ++t) {
        background sub () {
            for (int i = 0; i < 50; ++i) {
                Node x();
                make_shared(x);
                delete x;
            }
            done.dec();
        }();
    }
    done.waitForZero();
}

#! builds a cycle a -> closure -> v -> h -> b -> a, where v is a variable bound by the closure, and b -> h -> b
sub make_closure_var(reference<*Node> ar) {
    Node a();
    Node b();
    hash<auto> h = {"b": b};
    b.h = h;
    b.a = a;
    auto v = h;
    a.c = auto sub () { return v; };
    ar = a;
}

#! a method of a recursive set's member releases the last reference to a closure-bound variable of the set
/** The variable is deleted while its set is still valid (ClosureVarValue::deref()): the release of the hash that it
    holds, which b holds as well, dereferences no member, and the cycle of b and the hash must be rechecked.
*/
sub delete_closure_var() {
    *Node a;
    make_closure_var(\a);
    a.clear();
    # a is alive, b is collected
    printf("delete_closure_var (held): %d\n", destroyed.getCount() - before);
    remove a;
}

#! an object whose deserialization fails; it joins a cycle like x in make_shared() before it fails
class Restored inherits Serializable {
    public {
        *hash<auto> h;
        bool reject = False;
    }

    private:internal deserializeMembers(hash<auto> members) {
        self += members;
        if (reject) {
            {
                Node a();
                Node b();
                b.a = a;
                a.h = {"b": b};
                a.x = self;
                h = a.h;
            }
            throw "RESTORE-REJECTED";
        }
    }
}

#! a failed deserialization clears the members of its objects (qore_object_private::obliterateMembers())
sub delete_shared_deserialize() {
    hash<SerializationInfo> state = (new Restored()).serializeToData();
    state._index."0"._class_data.Restored.reject = True;
    try {
        Restored r = Serializable::deserialize(state);
        printf("delete_shared_deserialize: unexpected %y\n", r);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "RESTORE-REJECTED") {
            rethrow;
        }
    }
}

hash<string, code> scenarios = {
    "delete_shared": \delete_shared(),
    "delete_shared_list": \delete_shared_list(),
    "delete_direct": \delete_direct(),
    "delete_shared_held": \delete_shared_held(),
    "delete_shared_ref_thread": \delete_shared_ref_thread(),
    "delete_shared_container_thread": \delete_shared_container_thread(),
    "delete_shared_concurrent": \delete_shared_concurrent(),
    "delete_shared_threads": \delete_shared_threads(),
    "delete_shared_deserialize": \delete_shared_deserialize(),
    "delete_shared_sizes": \delete_shared_sizes(),
    "delete_closure_var": \delete_closure_var(),
};
foreach hash<auto> i in (scenarios.pairIterator()) {
    before = destroyed.getCount();
    i.value();
    printf("%s: %d\n", i.key, destroyed.getCount() - before);
}
