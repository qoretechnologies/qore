#!/usr/bin/env qore
# Exceptions whose release raises further exceptions, without an end or with one; see ../exception-release.qtest
# environment: RELEASE_WHERE: thread, main, pool, on_exit, catch, sandbox or reset; RELEASE_KIND: same, alternating,
# builtin, multi, pool_resource, finite, trusted, trusted_holder or thread_resource_chain;
# RELEASE_COUNT: the number of objects of the kind
%modern

const Kind = getenv("RELEASE_KIND") ?? "same";
const Where = getenv("RELEASE_WHERE") ?? "thread";
const Count = (getenv("RELEASE_COUNT") ?? "10").toInt();

# the classes defined in the child program
const Classes = "
# the release of the argument of an exception runs its destructor, which raises the next exception
class Again {
    destructor() {
        throw 'AGAIN', 'again', new Again();
    }
}

# the argument of an exception can be a list: each object's destructor raises a new exception whose argument is a
# list of several objects, so one release raises more than one exception per round.  The release still ends, because
# the limit counts the exceptions raised, not the rounds
class Multi {
    destructor() {
        throw 'MULTI', 'multi', (new Multi(), new Multi(), new Multi());
    }
}

class Ping {
    destructor() {
        throw 'PING', 'ping', new Pong();
    }
}

class Pong {
    destructor() {
        throw 'PONG', 'pong', new Ping();
    }
}

# each object is in the gate until its member is destroyed, which a builtin destructor does
class Holder {
    private {
        Gate g;
        AutoGate ag;
    }
    constructor(Gate g) {
        self.g = g;
        ag = new AutoGate(g);
    }
    destructor() {
        throw 'HOLDER', 'holder', new Holder(g);
    }
}

class Finite {
    private {
        int n;
        Counter c;
    }
    constructor(int n, Counter c) {
        self.n = n;
        self.c = c;
    }
    destructor() {
        c.inc();
        if (n > 1) {
            throw 'FINITE', 'finite: ' + n, new Finite(n - 1, c);
        }
    }
}

# a connection pool with one resource placed in an exception's argument: releasing the exception destroys the pool,
# which runs destroyResource() during the release.  This exercises the one built-in place that runs during a release
# (ConnectionPool), to show it is memory-safe; this pool's destroyResource() raises nothing, so this single-pool
# case does not chain (unlike the PoolChain case below)
class PoolRes inherits Qore::Thread::AbstractPoolableResource {
    nothing close() {}
}
class PoolHolder inherits Qore::Thread::AbstractConnectionPool {
    constructor() : Qore::Thread::AbstractConnectionPool(
            new hash<Qore::Thread::ConnectionPoolOptions>(('min': 1, 'max': 1))) {
        init();
    }
    Qore::Thread::AbstractPoolableResource createResource() {
        return new PoolRes();
    }
    destroyResource(Qore::Thread::AbstractPoolableResource resource) {
        stderr.printf('destroyResource ran during the release\n');
    }
}

# a chain of connection pools: each pool's destroyResource() raises an exception whose argument is the next pool, so
# releasing it destroys that pool during the release, which runs its destroyResource() through ConnectionPool's
# nested ExceptionSink::clear() - the one C++ path that starts a release inside a release.  The pool runs through
# its builtin destructor (so the release cap's destructor helper does see it), but the release count does not grow
# with the chain: object deletions recurse only to QORE_OBJECT_DELETE_RECURSION_DEPTH and defer deeper ones to the
# thread deletion loop, so each nested release returns its count and the peak stays near that depth, below the cap;
# the chain is bounded instead by the Qore stack-depth guard (the stack of the elided recursion is charged to it)
class PoolChainRes inherits Qore::Thread::AbstractPoolableResource {
    nothing close() {}
}
class PoolChain inherits Qore::Thread::AbstractConnectionPool {
    private {
        int n;
        Counter c;
    }
    constructor(int n, Counter c) : Qore::Thread::AbstractConnectionPool(
            new hash<Qore::Thread::ConnectionPoolOptions>(('min': 1, 'max': 1))) {
        self.n = n;
        self.c = c;
        init();
    }
    Qore::Thread::AbstractPoolableResource createResource() {
        return new PoolChainRes();
    }
    destroyResource(Qore::Thread::AbstractPoolableResource resource) {
        c.inc();
        if (n > 1) {
            throw 'POOLCHAIN', 'pool: ' + n, new PoolChain(n - 1, c);
        }
    }
}

# a connection pool whose destroyResource() counts (raising nothing): used by the trusted_pool kind, where a trusted
# TPoolChain chain carries one of these per link and drives the release to the hard cap; the pool destroyed at the cap
# has its destroyResource() skipped by QoreConnectionPool::destroyResourceImpl(), so the counter stops one short
class TrustedPool inherits Qore::Thread::AbstractConnectionPool {
    private {
        Counter c;
    }
    constructor(Counter n_c) : Qore::Thread::AbstractConnectionPool(
            new hash<Qore::Thread::ConnectionPoolOptions>(('min': 1, 'max': 1))) {
        c = n_c;
        init();
    }
    Qore::Thread::AbstractPoolableResource createResource() {
        return new PoolRes();
    }
    destroyResource(Qore::Thread::AbstractPoolableResource resource) {
        c.inc();
    }
}

# a nested release whose loop iterates and charges the shared budget: AgainN re-raises in its destructor like Again,
# but counts each round and ends after l rounds
class AgainN {
    private {
        int n;
        Counter c;
    }
    constructor(int n, Counter c) {
        self.n = n;
        self.c = c;
    }
    destructor() {
        c.inc();
        if (n > 1) {
            throw 'AGAINN', 'nested: ' + n, new AgainN(n - 1, c);
        }
    }
}
# a pool whose destroyResource() raises an l-long AgainN chain: releasing it starts a NESTED release (depth 2) via
# ConnectionPool::clear() whose loop iterates, so the shared per-thread budget - not a fresh one - must bound it
class PoolAgain inherits Qore::Thread::AbstractConnectionPool {
    private {
        int l;
        Counter c;
    }
    constructor(int l, Counter c) : Qore::Thread::AbstractConnectionPool(
            new hash<Qore::Thread::ConnectionPoolOptions>(('min': 1, 'max': 1))) {
        self.l = l;
        self.c = c;
        init();
    }
    Qore::Thread::AbstractPoolableResource createResource() {
        return new PoolChainRes();
    }
    destroyResource(Qore::Thread::AbstractPoolableResource resource) {
        throw 'POOLAGAIN', 'poolagain', new AgainN(l, c);
    }
}
# an outer chain of k rounds whose last round releases a PoolAgain(l): the outer release spends part of the budget,
# then a nested release runs the AgainN(l) chain.  With the shared budget the total is bounded at the soft cap; a bug
# that gives the nested release a fresh budget lets the total reach about k + l with no cap
class NestedCap {
    private {
        int k;
        int l;
        Counter c;
    }
    constructor(int k, int l, Counter c) {
        self.k = k;
        self.l = l;
        self.c = c;
    }
    destructor() {
        c.inc();
        if (k > 1) {
            throw 'NESTEDCAP', 'outer: ' + k, new NestedCap(k - 1, l, c);
        }
        throw 'NESTEDCAP-POOL', 'nested', new PoolAgain(l, c);
    }
}

# an AbstractThreadResource whose cleanup() raises during thread-resource cleanup at thread exit: Qore calls
# cleanup() with the thread's own ExceptionSink, and the exception it throws is reported and its argument released
# on that thread, so this exercises the thread-resource-cleanup entry into the release, distinct from an unhandled
# throw.  The argument is a bounded Finite chain of a user class, so the release caps at the soft limit
class TRes inherits Qore::Thread::AbstractThreadResource {
    private {
        int n;
        Counter c;
    }
    constructor(int n, Counter c) {
        self.n = n;
        self.c = c;
    }
    cleanup() {
        throw 'TRES', 'tres', new Finite(n, c);
    }
}

# a chain of still-set thread resources whose cleanup() raises: when the thread exits with an unhandled exception
# whose argument holds them, releasing that argument deletes each one while it is still set, and
# AbstractThreadResource::destructor() runs cleanup() during that release.  Each cleanup() raises one exception, so
# the release is driven to the hard cap; cleanup() is a method, not a destructor, so the soft-cap destructor skip
# does not bound it - only the hard-cap guard in QoreThreadResource::cleanup() does, which leaves out the remaining
# cleanups once the hard cap is reached
class TResChain inherits Qore::Thread::AbstractThreadResource {
    private {
        Counter c;
    }
    constructor(Counter c) {
        self.c = c;
        set_thread_resource(self);
    }
    cleanup() {
        c.inc();
        throw 'TRESCHAIN', 'tres-chain';
    }
}
";

# the dispatch of a kind to a first object; the trusted kinds use classes of the TrustedChain library module, whose
# re-raising destructors are kept until the hard cap (unlike the user classes above, which are left out at the soft
# cap)
const GetInline = "
auto sub get(string kind, int count, Counter c, Gate g) {
    switch (kind) {
        case 'same': return new Again();
        case 'alternating': return new Ping();
        case 'builtin': return new Holder(g);
        case 'multi': return (new Multi(), new Multi(), new Multi());
        case 'pool_resource': return new PoolHolder();
        case 'pool_chain': return new PoolChain(count, c);
        case 'nested_cap': return new NestedCap(count, count, c);
    }
    return new Finite(count, c);
}
";

const GetTrusted = "
auto sub get(string kind, int count, Counter c, Gate g) {
    switch (kind) {
        case 'same': return new Again();
        case 'alternating': return new Ping();
        case 'builtin': return new Holder(g);
        case 'multi': return (new Multi(), new Multi(), new Multi());
        case 'pool_resource': return new PoolHolder();
        case 'pool_chain': return new PoolChain(count, c);
        case 'nested_cap': return new NestedCap(count, count, c);
        case 'trusted': return new TrustedChain::TChain();
        case 'trusted_holder': return new TrustedChain::THolder(g);
        case 'trusted_pool': return new TrustedChain::TPoolChain(auto sub () { return new TrustedPool(c); });
    }
    return new Finite(count, c);
}
";

const Raise = "
sub raise(string place, string kind, int count, Counter c, Gate g) {
    if (kind == 'thread_resource') {
        # the first exception comes from a thread resource's cleanup() at thread exit, not from a throw here
        set_thread_resource(new TRes(count, c));
        return;
    }
    if (kind == 'thread_resource_chain') {
        # a chain of still-set thread resources, thrown as the argument of an unhandled exception; releasing that
        # argument at thread exit deletes each still-set resource and runs its cleanup() during the release
        list<TResChain> trl = ();
        for (int i = 0; i < count; ++i) {
            push trl, new TResChain(c);
        }
        throw 'FIRST', 'first', trl;
    }
    switch (place) {
        case 'on_exit': {
            on_exit {
                throw 'FIRST', 'first', get(kind, count, c, g);
            }
            break;
        }
        case 'catch': {
            try {
                throw 'FIRST', 'first', get(kind, count, c, g);
            } catch (hash<ExceptionInfo> ex) {
            }
            break;
        }
        default:
            throw 'FIRST', 'first', get(kind, count, c, g);
    }
}
";

# the trusted kinds (and the reset scenario, which releases a trusted chain) need the TrustedChain library module
const Trusted = Kind == "trusted" || Kind == "trusted_holder" || Kind == "trusted_pool" || Where == "reset";
const Src = (Trusted ? "%requires TrustedChain\n" : "") + Classes + (Trusted ? GetTrusted : GetInline) + Raise;

Program p(PO_NEW_STYLE);
if (Where == "sandbox") {
    p.setSandboxManager(new SandboxManager());
}
p.parse(Src, "child");
Counter destroyed();
Gate gate();
code raise = sub () {
    p.callFunction("raise", Where, Kind, Count, destroyed, gate);
};

# condition (b): a smaller thread stack makes the stack-depth guard stop a long pool chain sooner, so the
# truncation path runs quickly and is exercised on a small stack as well as the default one; the guard must
# stop the chain cleanly on any stack size, never letting it overrun the stack
if (Where != "main") {
    *string stack = getenv("RELEASE_STACK");
    if (exists stack && Option::HAVE_MANAGE_STACK) {
        set_default_thread_stack_size(stack.toInt());
    }
}

switch (Where) {
    # the exception is released when the script ends
    case "main":
        raise();
        break;
    case "pool": {
        ThreadPool pool(1);
        pool.submit(raise);
        pool.stopWait();
        break;
    }
    # two releases on one pool worker: a trusted chain reaches the hard cap, then a user chain caps at the soft cap
    # and names its class; the second release behaves normally because the per-thread round counter and the hard-cap
    # flag are reset to 0 when a release ends at depth 0
    case "reset": {
        ThreadPool pool(1);
        pool.submit(sub () { p.callFunction("raise", "default", "trusted", Count, destroyed, gate); });
        pool.submit(sub () { p.callFunction("raise", "default", "same", Count, destroyed, gate); });
        pool.stopWait();
        break;
    }
    default: {
        Counter c(1);
        # decremented when the thread has ended, after the release of its exceptions
        code end = sub () { c.dec(); };
        background sub () {
            set_thread_resource(end);
            raise();
        }();
        c.waitForZero();
        break;
    }
}
# the process goes on, and an object that is released now runs its destructor
printf("destroyed: %d, in the gate: %d\n", destroyed.getCount(), gate.numInside());
class After {
    destructor() {
        printf("after\n");
    }
}
{
    After a();
}
