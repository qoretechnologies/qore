#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# what the code of a destructor releases is deleted before the code goes on, however deep the deletion is nested
# (qore#10306); prints one line for each check that fails and the number of checks at the end

%modern
%allow-debugger

our int checks = 0;

sub check(string what, auto expected, auto actual) {
    ++checks;
    if (expected !== actual) {
        printf("%s: expected %y, got %y\n", what, expected, actual);
    }
}

#! the IDs of the objects deleted, in the order in which their destructors ended
our list<int> ended = ();
#! the number of errors in destructors
our int errors = 0;
our Mutex m();

#! an object whose destructor releases the next one in one of several ways; it ends after the destructor of that one
class Node {
    public {
        int id;
        string how;
        *Node next;
        auto data;
    }

    constructor(int id, string how, *Node next) {
        self.id = id;
        self.how = how;
        if (!next) {
            return;
        }
        switch (how) {
            case "list": data = (1, (next, 2)); break;
            case "hash": data = {"a": {"b": next}}; break;
            case "closure": data = auto sub () { return next; }; break;
            case "queue": {
                Queue q();
                q.push(next);
                data = q;
                break;
            }
            default: self.next = next;
        }
    }

    destructor() {
        switch (how) {
            case "delete": delete next; break;
            case "remove": remove next; break;
            case "assignment": next = NOTHING; break;
            case "throw": {
                try {
                    remove next;
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "TEST") {
                        ++errors;
                    }
                }
                ended += id;
                throw "TEST";
            }
            case "lock": {
                # the lock is released before the destructor of the next object takes it
                try {
                    {
                        AutoLock al(m);
                    }
                    {
                        AutoLock al(m);
                    }
                } catch (hash<ExceptionInfo> ex) {
                    ++errors;
                }
                remove next;
                break;
            }
            default: remove data;
        }
        ended += id;
    }
}

*Node sub get_chain(int n, string how) {
    *Node head;
    for (int i = 0; i < n; ++i) {
        head = new Node(i, how, remove head);
    }
    return head;
}

const Ways = ("delete", "remove", "assignment", "list", "hash", "closure", "queue", "lock", "throw");

sub releases(int n, string how) {
    ended = ();
    errors = 0;
    *Node head = get_chain(n, how);
    string err = "none";
    try {
        remove head;
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    string what = sprintf("%s, %d nested", how, n);
    # the innermost object, number 0, ends first
    check(what, (map $1, xrange(n)), ended);
    check(what + ": errors", 0, errors);
    check(what + ": exception", how == "throw" ? "TEST" : "none", err);
}

#! a link of a chain that is released as data
class Link {
    public {
        *Link next;
        auto data;
    }

    destructor() {
        ++count;
    }
}

our int count = 0;

#! the chain is an object's data, which is released after the object's destructor
Link sub get_data(int n) {
    Link head();
    for (int i = 1; i < n; ++i) {
        Link l();
        l.next = remove head;
        head = remove l;
    }
    return head;
}

#! its destructor releases an object that holds a long chain of data, and reads how much is deleted then
class Holder {
    public {
        *Holder next;
        *Link chain;
        int n;
        static list<int> seen = ();
    }

    constructor(int n, *Holder next) {
        self.n = n;
        self.next = next;
        chain = get_data(n);
    }

    destructor() {
        int before = count;
        remove chain;
        Holder::seen += count - before;
        remove next;
    }
}

sub long_chain(int holders, int n) {
    count = 0;
    Holder::seen = ();
    *Holder head;
    for (int i = 0; i < holders; ++i) {
        head = new Holder(n, remove head);
    }
    remove head;
    check(sprintf("%d destructors that release %d objects", holders, n), (map n, xrange(holders)), Holder::seen);
    check(sprintf("%d destructors that release %d objects: all", holders, n), holders * n, count);
}

#! queues that hold each other are data, too, and so is what they hold
sub queues(int n) {
    count = 0;
    Queue head();
    head.push(new Link());
    for (int i = 1; i < n; ++i) {
        Queue q();
        q.push(new Link());
        q.push(remove head);
        head = remove q;
    }
    remove head;
    check(sprintf("%d nested queues", n), n, count);
}

our int made = 0;

#! its destructor takes the same lock twice: the first block's lock is released before the second one takes it
class TwoBlocks {
    constructor() {
        ++made;
    }

    destructor() {
        try {
            {
                AutoLock al(m);
            }
            {
                AutoLock al(m);
            }
        } catch (hash<ExceptionInfo> ex) {
            ++errors;
        }
        ++count;
    }
}

#! each level has a queue that holds such an object; the queues are released from the stack limit outwards
int sub fill(int level) {
    Queue q();
    q.push(new TwoBlocks());
    return fill(level + 1) + 1;
}

#! a queue releases its data where the stack limit has been reached
sub at_stack_limit() {
    count = made = errors = 0;
    string err = "none";
    try {
        fill(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    check("queues at the stack limit: exception", "STACK-LIMIT-EXCEEDED", err);
    check("queues at the stack limit: levels", True, made > 10);
    check("queues at the stack limit: objects", made, count);
    check("queues at the stack limit: errors", 0, errors);
}

#! runs the code in a thread with a stack of the given size
sub in_thread(int stack_size, code test) {
    int default_size = get_default_thread_stack_size();
    set_default_thread_stack_size(stack_size);
    on_exit set_default_thread_stack_size(default_size);
    Queue q();
    background sub () {
        try {
            test();
            q.push("ok");
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }();
    check("thread", "ok", q.get());
}

#! a pool whose destroyResource() releases the next pool, with or without an exception that holds it
class ChainPool inherits AbstractConnectionPool {
    public {
        int id;
        bool raise;
        *ChainPool next;
    }

    constructor(int id, bool raise, *ChainPool next) : AbstractConnectionPool(<ConnectionPoolOptions>{
        "min": 1,
        "max": 1,
    }) {
        self.id = id;
        self.raise = raise;
        self.next = next;
        init();
    }

    AbstractPoolableResource createResource() {
        return new ChainResource();
    }

    destroyResource(AbstractPoolableResource resource) {
        {
            AutoLock al(m);
        }
        if (raise) {
            ended += id;
            throw "NEXT", "", remove next;
        }
        remove next;
        ended += id;
    }
}

class ChainResource inherits AbstractPoolableResource {
    close() {
    }
}

#! destroyResource() is code of a builtin class's destructor
sub pools(int n, bool raise) {
    ended = ();
    *ChainPool head;
    for (int i = 0; i < n; ++i) {
        head = new ChainPool(i, raise, remove head);
    }
    remove head;
    # with an exception, the next pool is deleted after the code has ended
    check(sprintf("%d pools, exception: %y", n, raise), (map raise ? n - 1 - $1 : $1, xrange(n)), ended);
}

#! a pool whose destroyResource() always raises an exception that holds a new pool ends at the stack limit
class EndlessPool inherits ChainPool {
    constructor() : ChainPool(0, False) {
        ++made;
    }

    destroyResource(AbstractPoolableResource resource) {
        ++count;
        throw "NEXT", "", new EndlessPool();
    }
}

sub endless_pools() {
    count = made = 0;
    {
        EndlessPool p();
    }
    # the hard limit of the release of an exception would end them at 200
    check("endless pools: more than the depth of 16", True, count > 16);
    check("endless pools: ended by the stack", True, count < 200);
    # the last ones reach the stack limit and create no other one
    check("endless pools: end", True, made >= count);
}

#! a thread resource whose cleanup() releases the next one
class ChainThreadResource inherits AbstractThreadResource {
    public {
        int id;
        *ChainThreadResource next;
    }

    constructor(int id, *ChainThreadResource next) {
        self.id = id;
        self.next = next;
        set_thread_resource(self);
    }

    cleanup() {
        remove next;
        ended += id;
    }
}

sub thread_resources(int n) {
    ended = ();
    *ChainThreadResource head;
    for (int i = 0; i < n; ++i) {
        head = new ChainThreadResource(i, remove head);
    }
    remove head;
    check(sprintf("%d thread resources", n), (map $1, xrange(n)), ended);
}

#! an object whose destructor adds its name to a list
class Named {
    public {
        static list<string> events = ();
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        Named::events += name;
    }
}

#! the code of a Program with an exit hook and with objects that its variables and constants hold
const ProgramCode = "
    our Mutex m();
    our string result = 'none';
    our code<nothing(string)> report;

    class Owned {
        public {
            string name;
            *code<nothing(string)> own;
        }
        constructor(string name, *code<nothing(string)> own) {
            self.name = name;
            self.own = own;
        }
        destructor() {
            # the variables can be released in any order, so the object of one has the code itself
            code<nothing(string)> c = own ?? report;
            c(name);
        }
    }

    our *Owned global;
    const Constant = new Owned('constant');

    sub init(code<nothing(string)> c) {
        report = c;
        global = new Owned('global', c);
        register_exit_hook(sub () {
            # the lock of the first block is released before the second block takes it
            try {
                {
                    AutoLock al(m);
                }
                {
                    AutoLock al(m);
                }
                result = 'hook';
            } catch (hash<ExceptionInfo> ex) {
                result = ex.err;
            }
            report(result);
        });
    }
";

our list<string> events = ();

#! a Program is deleted with its data and its exit hook has run before its deletion returns, at each depth of a chain
sub programs(int depth) {
    events = ();
    {
        Program p(PO_NEW_STYLE);
        p.parse(ProgramCode, "program");
        p.run();
        p.callFunction("init", nothing sub (string event) { events += event; });
        Link head();
        head.data = (new Named("before"), remove p, new Named("after"));
        Named::events = ();
        for (int i = 0; i < depth; ++i) {
            Link l();
            l.next = remove head;
            head = remove l;
        }
        remove head;
    }
    # the objects of its constants first, while its variables have their values
    check(sprintf("a Program at depth %d", depth), ("hook", "constant", "global"), events);
    check(sprintf("a Program at depth %d: others", depth), ("after", "before"), sort(Named::events));
}

#! the thread that deletes an object of a Program enters the Program: its handlers and initialization code run then
sub handlers(int depth) {
    list<string> log = ();
    Mutex m();
    # the lock of the first block is released before the second block takes it
    code<nothing(string)> twice = sub (string what) {
        try {
            {
                AutoLock al(m);
            }
            {
                AutoLock al(m);
            }
            log += what;
        } catch (hash<ExceptionInfo> ex) {
            log += what + " " + ex.err;
        }
    };
    Program p(PO_NEW_STYLE);
    p.parse("class Item { public { code c; } constructor(code c) { self.c = c; } destructor() { c('object'); } }"
        " Item sub get(code c) { return new Item(c); }", "handlers");
    Link head();
    head.data = p.callFunction("get", twice);
    p.setThreadEntryHandler(sub () { twice("enter"); }, sub (auto v) { twice("exit"); });
    p.setThreadInit(sub () { twice("init"); });
    for (int i = 0; i < depth; ++i) {
        Link l();
        l.next = remove head;
        head = remove l;
    }
    # a new thread has not entered the Program yet
    Queue q();
    background sub () {
        remove head;
        q.push(True);
    }();
    q.get();
    check(sprintf("handlers at depth %d", depth), ("enter", "init", "object", "exit"), log);
}

#! the value of the entry handler, a lock guard, is released before the Program is left: the next entry can lock again
sub guards(int depth, string how) {
    Mutex m();
    list<string> log = ();
    code<nothing(string)> note = sub (string what) {
        log += what;
    };
    Program p(PO_NEW_STYLE);
    p.parse("class Item { public { code c; } constructor(code c) { self.c = c; } destructor() { c('object'); } }"
        " Item sub get(code c) { return new Item(c); }", "guards");
    Link head();
    head.data = (p.callFunction("get", note), p.callFunction("get", note));
    *code on_exit_code;
    switch (how) {
        case "taken": on_exit_code = sub (auto guard) {}; break;
        case "returned": on_exit_code = auto sub (auto guard) { return guard; }; break;
    }
    p.setThreadEntryHandler(auto sub () { return new AutoLock(m); }, on_exit_code);
    for (int i = 0; i < depth; ++i) {
        Link l();
        l.next = remove head;
        head = remove l;
    }
    Queue q();
    background sub () {
        try {
            remove head;
        } catch (hash<ExceptionInfo> ex) {
            log += ex.err;
        }
        q.push(True);
    }();
    q.get();
    check(sprintf("guard %s at depth %d", how, depth), ("object", "object"), log);
}

#! calls the given code when a thread enters or leaves a Program
class AttachDebugger inherits DebugProgram {
    private {
        code<nothing(string)> c;
    }

    constructor(code<nothing(string)> c) {
        self.c = c;
    }

    onAttach(ProgramControl pgm, reference rs, reference rts) {
        rs = DebugRun;
        c("attach");
    }

    onDetach(ProgramControl pgm, reference rs, reference rts) {
        c("detach");
    }

    onStep(ProgramControl pgm, int blockStatementId, *int statementId, *int breakpointId, reference flow,
            reference rs, reference rts) {
    }

    onFunctionEnter(ProgramControl pgm, int statementId, reference rs, reference rts) {
    }

    onFunctionExit(ProgramControl pgm, int statementId, reference result, reference rs, reference rts) {
    }

    onException(ProgramControl pgm, int statementId, hash<auto> ex, reference dismiss, reference rs,
            reference rts) {
    }

    onExit(ProgramControl pgm, int statementId, reference result, reference rs, reference rts) {
    }
}

#! the callbacks of a debugger when a thread enters a Program only for a destructor
sub debugger(int depth) {
    list<string> log = ();
    Mutex m();
    code<nothing(string)> twice = sub (string what) {
        try {
            {
                AutoLock al(m);
            }
            {
                AutoLock al(m);
            }
            log += what;
        } catch (hash<ExceptionInfo> ex) {
            log += what + " " + ex.err;
        }
    };
    Program p(PO_NEW_STYLE | PO_ALLOW_DEBUGGER);
    p.parse("class Item { public { code c; } constructor(code c) { self.c = c; } destructor() { c('object'); } }"
        " Item sub get(code c) { return new Item(c); }", "debugger");
    Link head();
    head.data = p.callFunction("get", twice);
    AttachDebugger dbg(twice);
    dbg.addProgram(ProgramControl::resolveProgramId(p.getProgramId()));
    for (int i = 0; i < depth; ++i) {
        Link l();
        l.next = remove head;
        head = remove l;
    }
    Queue q();
    background sub () {
        remove head;
        q.push(True);
    }();
    q.get();
    dbg.removeProgram(ProgramControl::resolveProgramId(p.getProgramId()));
    check(sprintf("debugger at depth %d", depth), ("attach", "object", "detach"), log);
}

#! Programs that hold each other are deleted without a recursion that the stack does not bound
sub program_chain(int n) {
    count = 0;
    *Program head;
    for (int i = 0; i < n; ++i) {
        Program p(PO_NEW_STYLE);
        p.parse("our auto next; sub set(auto v) { next = v; }", "link");
        p.callFunction("set", (remove head, new Link()));
        head = remove p;
    }
    remove head;
    check(sprintf("%d Programs", n), n, count);
}

foreach string how in (Ways) {
    # deletions nest to a depth of 16 before a loop makes them
    foreach int n in ((1, 2, 16, 17, 18, 34, 60)) {
        releases(n, how);
    }
}
# the deletion loop makes each 16th deletion of a chain, so all depths of three rounds are checked
map programs($1), xrange(52);
map handlers($1), xrange(52);
foreach string how in ("taken", "ignored", "returned") {
    map guards($1, how), xrange(52);
}
map debugger($1), xrange(52);
program_chain(40);
long_chain(1, 5000);
long_chain(20, 500);
queues(40);
queues(5000);
in_thread(256 * 1024, sub () { long_chain(3, 5000); });
in_thread(256 * 1024, sub () { queues(5000); });
foreach int n in ((1, 2, 17, 18, 60)) {
    pools(n, False);
    pools(n, True);
    thread_resources(n);
}
# without a check of the stack these recursions would not end
if (Option::HAVE_MANAGE_STACK) {
    in_thread(256 * 1024, sub () { at_stack_limit(); });
    in_thread(256 * 1024, sub () { endless_pools(); });
    in_thread(256 * 1024, sub () { program_chain(300); });
}
printf("%d checks\n", checks);
