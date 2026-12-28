#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by builtin-destructor-chain.qtest: chains of objects of builtin classes that hold each other, released at the last
# levels of a recursion that uses the stack up; arguments: the stack size of the threads, the number of objects in a
# chain

%modern
%no-child-restrictions

const Levels = 30;
int stack_size = (shift ARGV).toInt();
# global, as the threads make the chains
our int length = (shift ARGV).toInt();

#! held by the innermost object of a chain, whose destructor releases it
our Mutex lock();

#! a class that inherits a builtin one
class MyQueue inherits Queue {
}

#! drops the chain at the end of the stack that its destructor has
class Dropper {
    private { auto chain; }
    constructor(auto chain) { self.chain = chain; }
    destructor() {
        # the chain is made with the whole stack, and only the last reference to it is here
        held = remove chain;
        dive_to_end();
    }
}

our auto held;

#! the last reference to what is held was released in dive()
our bool dropped;
#! what is held was released at the end of the stack, in dive_to_end()
our bool at_end;

auto sub make_chain(string cls) {
    auto rv = new AutoLock(lock);
    int made = 0;
    for (int i = 0; i < length; ++i) {
        ++made;
        Queue q = cls == "MyQueue" ? new MyQueue() : new Queue();
        # the release of the data between two objects uses more stack
        q.push(cls == "Queue with data" ? {"a": ({"b": (rv,)},)} : rv);
        rv = q;
    }
    # a shorter chain would show nothing
    if (made < 20) {
        throw "CHAIN-TOO-SHORT", sprintf("the chain has %d objects", made);
    }
    return rv;
}

#! goes down the given number of levels, releases what is held there, and returns the number of levels
int sub dive(int levels) {
    if (levels > 0) {
        return dive(levels - 1) + 1;
    }
    dropped = True;
    remove held;
    return 1;
}

#! what dive_with() releases: nothing, a chain, or an object whose destructor releases one
enum Held {
    None = 0,
    Chain = 1,
    InDestructor = 2,
}

#! releases the object at the given level
/** The levels are looked for with nothing to release, by the same code: other code would have another frame.
*/
int sub dive_with(Held what, string cls, int levels) {
    if (what != Held::None) {
        held = make_chain(cls);
        if (!lock.lockOwner()) {
            throw "NOT-LOCKED", "the chain does not hold the lock";
        }
        if (what == Held::InDestructor) {
            held = new Dropper(remove held);
        }
    }
    return dive(levels);
}

#! releases what is held in the deepest call that the stack allows
int sub dive_to_end() {
    try {
        return dive_to_end() + 1;
    } catch (hash<ExceptionInfo> ex) {
        # only the deepest call has it
        if (exists held) {
            at_end = True;
            remove held;
        }
        return 1;
    }
}

#! calls itself until the stack ends; the first exit block that runs then releases what is held at the end of its own
#! stack
int sub dive_to_exit_block() {
    on_exit {
        if (exists held) {
            dive_to_end();
        }
    }
    return dive_to_exit_block() + 1;
}

#! what a run of code on a thread left
hashdecl RunInfo {
    #! the errors of the exceptions
    list<string> errs();
    #! the innermost object of the chain was released
    bool released = True;
}

#! runs the code on a thread with the given stack
/** The chain is made and released by this thread, as a lock is released by the thread that has it.
*/
hash<RunInfo> sub run(code c) {
    dropped = at_end = False;
    Queue q();
    background sub () {
        hash<RunInfo> info();
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            *hash<ExceptionInfo> e = ex;
            while (e) {
                push info.errs, e.err;
                e = e.next;
            }
        }
        if (lock.lockOwner()) {
            info.released = False;
            lock.unlock();
        }
        q.push(info);
    }();
    return q.get();
}

set_default_thread_stack_size(stack_size);
foreach string cls in (("Queue", "MyQueue", "Queue with data")) {
    # once with enough stack, so that the code is compiled
    hash<RunInfo> info = run(sub () { dive_with(Held::Chain, cls, 1); });
    printf("%s, whole stack: released=%d other=%d\n", cls, info.released.toInt(), info.errs.size());

    int tried = 0;
    int released = 0;
    int other = 0;
    # the last level that returns is looked for between one that does and one that does not
    int bottom = 1;
    int top = 32;
    while (!run(sub () { dive_with(Held::None, cls, top); }).errs) {
        bottom = top;
        top *= 2;
    }
    while (bottom < top - 1) {
        int mid = (bottom + top) / 2;
        if (run(sub () { dive_with(Held::None, cls, mid); }).errs) {
            top = mid;
        } else {
            bottom = mid;
        }
    }
    for (int i = 0; i < Levels && bottom - i > 0; ++i) {
        int levels = bottom - i;
        info = run(sub () { dive_with(Held::Chain, cls, levels); });
        # a call can start with a little less stack left than the one that looked for the last level
        if (!dropped) {
            remove held;
            continue;
        }
        ++tried;
        if (info.released) {
            ++released;
        }
        other += (map 1, info.errs, $1 != "STACK-LIMIT-EXCEEDED").size();
        # nothing of the chain is left
        if (exists held) {
            ++other;
            remove held;
        }
    }
    printf("%s, limit: tried=%d released=%d other=%d\n", cls, tried, released, other);

    # at the end of what a destructor has beyond the limit
    for (int i = 0; i < 3; ++i) {
        int levels = bottom - i;
        info = run(sub () { dive_with(Held::InDestructor, cls, levels); });
        if (dropped) {
            break;
        }
        remove held;
    }
    printf("%s, destructor: end=%d released=%d other=%d\n", cls, at_end.toInt(), info.released.toInt(),
        (map 1, info.errs, $1 != "STACK-LIMIT-EXCEEDED").size());
    remove held;

    # at the end of what an exit block has beyond the limit
    info = run(sub () {
        held = make_chain(cls);
        dive_to_exit_block();
    });
    printf("%s, exit block: end=%d released=%d other=%d\n", cls, at_end.toInt(), info.released.toInt(),
        (map 1, info.errs, $1 != "STACK-LIMIT-EXCEEDED").size());
    remove held;
}
printf("DONE\n");
