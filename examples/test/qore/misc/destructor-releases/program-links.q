#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# chains of Programs in which each is held by the exit hook or by a thread resource of the one before it: all are
# deleted, however long the chain is (qore#10306); prints a line for each chain.  Code for which no stack is left is
# refused, which is reported on stderr for an exit hook, and raised for a thread resource

%modern
%allow-weak-references

#! an object that a Program holds
class Link {
    public {
        int num;
    }
    constructor(int n) {
        num = n;
    }
}

#! the code of each Program; the hook and the resource hold the next Program
const LinkCode = "
    our Mutex m;
    our Sequence ran;
    sub twice() {
        # what the first block releases is deleted before the second one starts
        try {
            {
                AutoLock al(m);
            }
            {
                AutoLock al(m);
            }
        } catch (hash<ExceptionInfo> ex) {
            # no stack is left for it, as for any other code
            if (ex.err == \"STACK-LIMIT-EXCEEDED\") {
                rethrow;
            }
            printf(\"unexpected %s: %s\\n\", ex.err, ex.desc);
        }
        ran.next();
    }
    sub cleanup(auto next) {
        twice();
    }
    sub hook(auto next, Sequence s) {
        m = new Mutex();
        ran = s;
        register_exit_hook(sub () {
            twice();
            # the hook holds it
            auto held = next;
        });
    }
    sub resource(auto next, Sequence s) {
        m = new Mutex();
        ran = s;
        set_thread_resource(\\cleanup(), next);
    }
";

#! returns how many of the objects are deleted; a destructor would not count those deleted at the stack limit
int sub get_deleted(hash<auto> links) {
    return (map 1, links.iterator(), !boolean($1)).size();
}

#! deletes a chain of n Programs and prints how many of their objects were deleted and if all of the code ran
sub chain(string way, int n) {
    # weak references
    hash<auto> links = {};
    Sequence ran(0);
    *Program head;
    for (int i = 0; i < n; ++i) {
        Program p(PO_NEW_STYLE);
        p.parse(LinkCode, "link");
        Link l(i);
        links{i} := l;
        p.callFunction(way, (remove head, l), ran);
        head = remove p;
    }
    int before = get_deleted(links);
    string err = "none";
    try {
        remove head;
    } catch (hash<ExceptionInfo> ex) {
        # the first one; the others are in the chain of exceptions
        err = ex.err;
    }
    int runs = ran.getCurrent();
    # how many levels the stack holds depends on the build
    printf("%s, %d Programs: %d deleted before, %d deleted, %s, error %s\n", way, n, before, get_deleted(links),
        runs == n ? "all ran" : (runs ? "some ran" : "none ran"), err);
}

#! more than the levels of fill() that a stack of 256 KB holds
const MaxLevels = 600;

#! each level has a queue that holds such a Program; the queues are released from the stack limit outwards
int sub fill(reference<list<Program>> programs) {
    Queue q();
    q.push(pop programs);
    return fill(\programs) + 1;
}

#! the Programs are deleted where the stack limit has been reached: their code runs there as anywhere else
sub at_stack_limit(string way) {
    Sequence ran(0);
    # made here, as a parse needs more of the stack than a call and would end the recursion before its limit
    list<Program> programs = ();
    for (int i = 0; i < MaxLevels; ++i) {
        Program p(PO_NEW_STYLE);
        p.parse(LinkCode, "link");
        p.callFunction(way, NOTHING, ran);
        push programs, remove p;
    }
    string err = "none";
    try {
        fill(\programs);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    # the code of the innermost ones may find no stack; without a Program left, a level holds nothing at the limit
    int runs = ran.getCurrent();
    int used = MaxLevels - programs.size();
    printf("%s at the stack limit: %s, error %s\n", way,
        runs > 10 && runs <= used && programs ? "ran" : sprintf("%d of %d", runs, used), err);
    # the exit hooks of the others run in the same way
    remove programs;
}

sub in_thread(string way) {
    Counter running(1);
    background sub () {
        on_exit running.dec();
        chain(way, 300);
        at_stack_limit(way);
    }();
    running.waitForZero();
}

foreach string way in ("hook", "resource") {
    chain(way, 40);
}
if (Option::HAVE_MANAGE_STACK) {
    set_default_thread_stack_size(256 * 1024);
    foreach string way in ("hook", "resource") {
        in_thread(way);
    }
}
