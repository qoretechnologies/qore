# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Scenarios of dgc-deleted-member-orphans.qtest that need a debug build, run in a child process in each execution mode:
# another thread deletes the member x of a recursive set, and dbg_hold_object_cleanup() holds that deletion after it
# invalidated the set and before it releases x's members and rechecks the other members; meanwhile this thread
# rescans or deletes another member.  Each prints the number of the nodes it created that are still alive while the
# deletion is held and after it.  The recheck_work scenarios count the objects that the recheck scans
# (dbg_get_scan_object_count()).

%modern

our Counter destroyed();
our int before = 0;

class Node {
    public {
        *object x;
        *hash<auto> h;
        *object a;
    }

    constructor() {
        destroyed.inc();
    }

    destructor() {
        destroyed.dec();
    }
}

#! the deleted member: dbg_hold_object_cleanup() holds the deletion of an object that has private data
class Held inherits Mutex {
    public {
        *hash<auto> h;
    }

    constructor() {
        destroyed.inc();
    }

    destructor() {
        destroyed.dec();
    }
}

#! a cycle a -> h -> b -> a whose hash x holds as well, with a -> x (see make_shared() in scenarios.q)
Node sub make_shared(Held x) {
    Node a();
    Node b();
    b.a = a;
    a.h = {"b": b};
    a.x = x;
    x.h = a.h;
    return a;
}

#! deletes x in another thread and holds the deletion once x's private data is freed; returns the Counter that
#! releases it and the Counter that is zero when the deletion is done
list<Counter> sub delete_held(Held x) {
    Counter held(1);
    Counter release(1);
    Counter done(1);
    call_function("dbg_hold_object_cleanup", x, held, release);
    background sub (Held x) {
        delete x;
        remove x;
        done.dec();
    }(x);
    held.waitForZero();
    return (release, done);
}

#! a remaining member is rescanned while the deletion is held: the recheck finds it in its new set and leaves it
sub held_rescan() {
    Counter release;
    Counter done;
    {
        Held x();
        Node a = make_shared(x);
        (release, done) = delete_held(x);
        remove x;
        # releasing the last references rescans a and b; the hash that the held deletion still holds keeps them
        Node b = a.h.b;
        remove a;
        remove b;
    }
    printf("held_rescan (held): %d\n", destroyed.getCount() - before);
    release.dec();
    done.waitForZero();
}

#! a remaining member is deleted while the deletion is held: the recheck finds it deleted and leaves it
sub held_delete_other() {
    Counter release;
    Counter done;
    {
        Held x();
        Node a = make_shared(x);
        (release, done) = delete_held(x);
        remove x;
        delete a;
    }
    printf("held_delete_other (held): %d\n", destroyed.getCount() - before);
    release.dec();
    done.waitForZero();
}

#! a remaining member is referenced from outside the set until the held deletion is done: it is not collected
sub held_outside_ref() {
    Counter release;
    Counter done;
    Node a;
    {
        Held x();
        a = make_shared(x);
        (release, done) = delete_held(x);
        remove x;
    }
    printf("held_outside_ref (held): %d\n", destroyed.getCount() - before);
    release.dec();
    done.waitForZero();
    printf("held_outside_ref (after the deletion): %d\n", destroyed.getCount() - before);
    remove a;
}

#! the members that have references from outside the set (here from a list held by a local variable) are left to the
#! release of those references: the recheck scans nothing
sub recheck_work_outside_refs() {
    list<Node> kept;
    int walked;
    {
        Held x();
        Node a = make_shared(x);
        kept = (a, a.h.b);
        remove a;
        walked = dbg_get_scan_object_count();
        delete x;
        walked = dbg_get_scan_object_count() - walked;
    }
    printf("recheck_work_outside_refs (objects scanned): %d\n", walked);
    remove kept;
}

#! the first recheck gives the other members of its component a new set, which decides for them without another scan:
#! the component is scanned once (here it is kept by the hash held from outside)
sub recheck_work_one_scan() {
    hash<auto> h;
    int walked;
    {
        Held x();
        Node a = make_shared(x);
        h = a.h;
        remove a;
        walked = dbg_get_scan_object_count();
        delete x;
        walked = dbg_get_scan_object_count() - walked;
    }
    printf("recheck_work_one_scan (objects scanned): %d\n", walked);
    remove h;
}

hash<string, code> scenarios = {
    "held_rescan": \held_rescan(),
    "held_delete_other": \held_delete_other(),
    "held_outside_ref": \held_outside_ref(),
    "recheck_work_outside_refs": \recheck_work_outside_refs(),
    "recheck_work_one_scan": \recheck_work_one_scan(),
};
foreach hash<auto> i in (scenarios.pairIterator()) {
    before = destroyed.getCount();
    i.value();
    printf("%s: %d\n", i.key, destroyed.getCount() - before);
}
