/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreForkHandlers.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QOREFORKHANDLERS_H
#define _QORE_INTERN_QOREFORKHANDLERS_H

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include <sys/types.h>
#include <unistd.h>

/** @file QoreForkHandlers.h
    The process-wide locks of the library and the fork handlers that make them usable in a child process created
    with fork(); see design/fork-handlers.md.

    A child process created with fork() runs only the thread that called fork().  A lock that another thread held
    at that moment stays held in the child forever, so the first time the child needs it, it waits forever (the
    signal thread that QoreSignalManager::postFork() starts in the child needs the thread list, for example).  The
    library therefore registers each of its process-wide locks with a fork handler, and one set of pthread_atfork()
    handlers runs them for every fork() in the process, whoever calls it:
    - before fork(), in increasing rank order (the lock order below), each handler of a lock with short critical
      sections acquires the lock, so that no other thread holds it, and the data it protects is consistent, when
      the process is copied
    - after fork(), in the parent, in decreasing rank order, each handler releases what it acquired
    - after fork(), in the child, in decreasing rank order, each handler releases the lock that it acquired (a
      recursive lock and the striped leaf locks are re-initialized), so that ThreadSanitizer sees the release
      (qore#6817), and re-initializes the conditions
      bound to it, for the only thread that is left; a lock that the parent's other threads may hold
      for a long time or across blocking operations (module loading, parsing, initialization of compiled code) is
      not acquired before fork(), since the forking thread could wait for it forever, but it is re-initialized in
      the child like the others

    Lock order: a thread that holds a lock of a given rank may only acquire locks of a HIGHER rank (or locks that are
    not registered); the handlers acquire the locks in increasing rank order, so they cannot deadlock with a thread
    that keeps to this order.  Locks of the same rank are never held together.

    A thread must not call fork() while holding a registered lock that is acquired before fork() (it would wait for
    itself), nor while holding the environment lock (see SystemEnvironment).

    Modules register fork handlers for their own process-wide locks with qore_register_fork_handler() (see
    QoreForkHandler.h), at the ranks of QoreForkRank.
*/

//! the ranks of the process-wide locks: the order in which the fork handlers acquire them
/** See the file documentation and design/fork-handlers.md for the rules; the values are spaced so that a lock can be
    inserted between two others.  The comments name what each lock may acquire while it is held (always a lock of a
    higher rank).
*/
enum QoreForkLockRank : int {
    //! the registry of the fork handlers itself
    QFLR_REGISTRY = 0,
    //! the AOT lazy constant initialization lock: runs compiled initializers, which can take any lock; reset only
    //! (never acquired)
    QFLR_AOT_LAZY_CONSTANT = 40,
    //! the module manager (QMM): held across dlopen() and module registration; reset only (never acquired)
    QFLR_MODULE_MANAGER = 50,
    //! module locks held while user code runs or while a thread waits for input (QFR_MODULE_RESET): reset only
    QFLR_MODULE_RESET = 60,
    //! the lock that serializes the writes through weak references to lists and hashes and the copies of these (see
    //! qore_weak_write_lock()): held by a lvalue helper while it changes the container, with the lock of the lvalue
    //! that holds the weak reference held; no Qore code runs meanwhile; reset only (never acquired)
    QFLR_WEAK_WRITE = 70,
    //! the lock that serializes the deferred initialization of closures: held while a closure is initialized, which can
    //! take any lock; reset only (never acquired)
    QFLR_DEFERRED_CLOSURE_INIT = 80,
    //! the gate of the interpreter's analysis of IR functions (see ensureInterpreterLocalAnalysis()): held shared while
    //! a function is analyzed, which runs no Qore code and can take any lock below, but none above; no lock above is
    //! acquired before fork(), so that a fork() that waits for the analyses with its handlers' locks cannot deadlock
    QFLR_IR_ANALYSIS = 90,
    //! the signal manager (QSM.mutex): starting the signal thread takes the thread list and the signal thread counter
    QFLR_SIGNAL_MANAGER = 100,
    //! the signal manager's thread counter (QSM.tcount)
    QFLR_SIGNAL_THREAD_COUNTER = 110,
    //! the JIT compiler's compile lock: held across LLVM compilation; only tried before fork()
    QFLR_JIT_COMPILE = 150,
    //! the async I/O controller singleton lock: creating the controller takes the controller's own locks and the
    //! Program cleanup callback lock
    QFLR_ASYNC_IO_SINGLETON = 200,
    //! the stripes of the locks of the poll operations (see AsyncIoControllerPriv::attachOp() and registerQoreOp()):
    //! the deletion of an operation takes the lock of its controller with one held, whose holders can take the locks
    //! below
    QFLR_POLL_OP_STRIPES = 210,
    //! the AOT module state lock: its cancellable waits take the condition waker lock and the thread list
    QFLR_AOT_MODULE_STATE = 300,
    //! the plugin registry: checks for cancellation (thread list) while held
    QFLR_PLUGIN_REGISTRY = 310,
    //! the time zone manager's zone map (QTZM): loading a zone checks for cancellation (thread list)
    QFLR_TIME_ZONES = 320,
    //! the process-wide thread counters (thread_counter, tp_thread_counter) and the counts of the OS threads of the
    //! sandboxes: waits check for cancellation
    QFLR_THREAD_COUNTERS = 400,
    //! module locks whose holders check for cancellation (QFR_MODULE_CANCELLABLE): take the thread list
    QFLR_MODULE_CANCELLABLE = 450,
    //! the lock of the entries of threads into the quiescent waits of type retirement (debug builds only; see
    //! QoreTypeQuiescentWaitHelper): its holders count an entry, or read the counts of threads in the thread list
    QFLR_TYPE_WAIT_ENTRY = 470,
    //! the exit admission gate (qore#8294): a thread that exit() does not count allocates its TID with it held, which
    //! takes the thread list
    QFLR_EXIT_ADMISSION = 480,
    //! the thread list (thread_list.lck): taken when threads start and exit; takes the condition waker lock and the
    //! stack lock
    QFLR_THREAD_LIST = 500,
    //! the condition waker's wait registry (cond_waker.lck)
    QFLR_COND_WAKER = 510,
    //! the thread stack lock (stack_lck): held only while a thread is created and its stack size set
    QFLR_STACK = 520,
    //! the registry of the tombstones of retired declarations: making a tombstone creates declarations and types,
    //! which takes leaf locks (the complex types, the class IDs, the debug registries of types and declarations)
    QFLR_TYPE_TOMBSTONES = 900,
    //! the lock of the registry of the data of builtin classes (DataRegistry::lck, qore#7702): taken when a class is
    //! published (qore_class_private::markReachable()), when the data of classes are completed, when abstract methods
    //! are resolved and when the map of abstract methods of a class whose data are not final is read; its holders take
    //! the lock of the member additions (QFLR_CLASS_MEMBER_ADD), the class data locks and leaf locks, and the lock of
    //! the registry of ancestries (QFLR_CLASS_ANCESTRY_REGISTRY)
    QFLR_CLASS_DATA_REGISTRY = 940,
    //! the lock of the registry of the subclasses of classes whose ancestries are not final (AncestryRegistry::lck,
    //! qore#7614): its holders take the class data locks and no other lock
    QFLR_CLASS_ANCESTRY_REGISTRY = 945,
    //! the lock that serializes the member additions of classes with their publication (qore_class_private::
    //! addMemberApi()): its holders add the member, which creates types and takes leaf locks
    QFLR_CLASS_MEMBER_ADD = 950,
    //! the lock that serializes the first setting of the location of a namespace: its holders update the declarations
    //! of the namespace, which takes leaf locks and the locks below
    QFLR_NAMESPACE_LOCATION = 960,
    //! the lock that serializes the creation of the per-Program cache of library classes: its holders read and set
    //! external data of the Program and register the cache, which takes leaf locks
    QFLR_PROGRAM_CACHE_CREATE = 970,
    //! leaf locks: caches and registries whose critical sections take no other registered lock (but the ones below),
    //! also the leaf locks of modules (QFR_MODULE_LEAF)
    QFLR_LEAF = 1000,
    //! the queue of the JIT's background compiler (bg_queue_mutex): taken with the program registry's lock (a leaf lock)
    //! held, as a compile is queued for Programs that are still registered (runWithRegisteredPrograms()); its holders
    //! take the type epoch holds (qore#7814)
    QFLR_JIT_BG_QUEUE = 1005,
    //! the class data locks (qore_class_data_locks): taken with the complex types lock (a leaf lock) held, when a
    //! class is referenced under it (QoreTypeDeclRefs::addMortalDecls() -> qore_class_private::refClass()); their
    //! holders take no other registered lock (qore#7812: at the leaf rank, a fork() took them before the complex
    //! types lock while a thread that held that lock waited for one of them)
    QFLR_CLASS_DATA = 1010,
    //! the registry of the pending classes (qore#7703): taken with the complex types lock held, when a union or a
    //! wildcard type made from the types of a pending class registers its copies of their specs
    //! (qore_pending_class_track_copied_specs()); its holders take no other registered lock
    QFLR_PENDING_CLASSES = 1015,
    //! the registry of the generic caches by the types their keys name: taken with the complex types lock held, its
    //! holders take only the locks of the caches themselves (not registered)
    QFLR_GENERIC_CACHE_REGISTRY = 1020,
    //! the stripes of the locks of the caches of generics that belong to one object each (the cache of the concrete
    //! declarations of a generic hashdecl, the specialized IR of a user variant, the extended type counts of an IR type
    //! profile; see qore_cache_stripe_lock()): taken with the generic cache registry's lock held; also of the changes of
    //! a TreeMap and of the other caches of one object listed in design/fork-handlers.md; their holders take no other
    //! registered lock, and only the lock of the reference counts of an object besides (RObject::rlck, not registered)
    QFLR_CACHE_STRIPES = 1025,
    //! the registry of the armed epoch holds of type retirement (QoreTypeEpochHold): taken with the JIT's background
    //! queue lock held; its holders take no other lock
    QFLR_TYPE_EPOCH_HOLDS = 1030,
    //! the debug registries of the live types and declarations (debug builds only): taken whenever a type or a
    //! declaration is created or destroyed, also with the locks above held; their holders take no other lock
    QFLR_TYPE_DEBUG_REGISTRIES = 1040,
    //! the locks of the entries of the table of the objects that builtin methods pin while they store values (see
    //! QoreRegisteredStore): taken after every other registered lock; their holders take only the lock below and, for
    //! an object that is marked, a try-lock of the object and the lock of the rules for the private data of builtin
    //! classes (private_data_rule_lock, shared), whose holders take no lock
    QFLR_REGISTERED_STORE_PINS = 1050,
    //! the descriptions of the changes of governed code that marked objects (qore_object_mark_governed_attach()): taken
    //! when an object is marked, also with the lock of an entry of the pin table held, and when an object is
    //! destroyed; its holders take no other lock
    QFLR_GOVERNED_ATTACH_RECORDS = 1060,
    //! the registry of the rules for the private data of builtin classes (private_data_rule_lock): read when an object
    //! is checked or marked, also with the lock of an entry of the pin table held; its holders take no other lock
    QFLR_PRIVATE_DATA_RULES = 1065,
    //! the registry of the provenance of call references and closures: taken when one is created, called or destroyed
    //! where a sandbox is involved; its holders can release a record of the restrictions of the creating code
    QFLR_CALL_REFERENCE_PROVENANCE = 1070,
    //! the tables of what is known of an object, a buffer or a sandbox manager and kept apart from it (the classes that
    //! vouch for an object, the owners and holders of a buffer, the serial numbers of the managers), and the record of
    //! the URLs reported in the URL parse mode Warn: taken when such a value is created, used or destroyed, which can
    //! be under any lock above; their holders take no other lock
    QFLR_SIDE_TABLES = 1075,
    //! the registry of the sandbox managers that untrusted code created: taken when a manager is destroyed, which can
    //! be under any lock above; its holders take no other lock
    QFLR_SANDBOX_CREATORS = 1080,
    //! the registry of the cancel callbacks registered at the sandboxes that enclose the governing one: taken when a
    //! driver starts or ends an operation that an interrupt cancels; its holders take no other lock
    QFLR_SANDBOX_ENCLOSING_CANCEL = 1085,
    //! the process-end callbacks of the modules (qore_register_process_end_callback()): a module can deregister one
    //! with any lock of its own held, also one at the rank of the leaf locks; no callback is called while it is held,
    //! and its holders take no other lock
    QFLR_PROCESS_END_CALLBACKS = 1090,
    //! the table of the type accounts of the isolation domains: taken when the account of a sandbox with an isolation
    //! domain is needed for the first time; its holders take no other lock
    QFLR_TYPE_ACCOUNTS = 1095,
    //! the locks of what poll operations give to other threads (see QorePollOutputLocker): taken with the lock of a
    //! socket or of an operation held; their holders take no other lock
    QFLR_POLL_OUTPUT = 1097,
    //! the LLVM target initialization lock (see qore_llvm_initialize_targets()): held while LLVM registers its
    //! targets, which takes no registered lock; it ranks after the leaf locks so that their holders may compile
    QFLR_LLVM_TARGET_INIT = 1100,
    //! the process environment (SystemEnvironment): its holders take no other registered lock (but the ones below)
    QFLR_ENVIRONMENT = 1500,
    //! the close-on-exec window of the pipes (qore#8595): held shared only between pipe() and the fcntl() calls that
    //! make the ends close-on-exec where the system has no pipe2() (macOS before 27), with no allocation, exception
    //! or other lock; held exclusively by fork() (this handler) and by the library's own posix_spawn() and exec()
    //! calls, which take the environment lock first.  Its shared holders wait for nothing, so a fork() that waits for
    //! it with the locks above held cannot deadlock
    QFLR_CLOEXEC_WINDOW = 1550,
    //! the registry of the owned descriptors: taken by the resolvers' socket functions, also with the environment held;
    //! its holders can close a descriptor and take no other lock
    QFLR_OWNED_DESCRIPTORS = 1560,
    //! the creation of the secret key of the keyed hashes (qore#7750): taken when the key is first needed, which can
    //! be under any lock above (an insert into a hash can need it); its holder only stores the key
    QFLR_HASH_PROCESS_KEY = 1600,
    //! the registry of the keyed hash sites of debug builds (qore#7750): taken when a container with a keyed hash is
    //! constructed, also with the locks above held; its holder only records the site
    QFLR_KEYED_HASH_SITES = 1610,
    //! the first uses of conditions, smart locks and queues in a child process (qore#9941): taken by the first use of
    //! such an object, which can be under any lock above; its holder waits for nothing: it initializes the object again,
    //! and only tries the object's own lock
    QFLR_CONDITION_RENEW = 1615,
    //! the table of the sites of the smart locks that are held exclusively, of debug builds (qore#8166): taken at each
    //! exclusive grab and release of a smart lock, also with the locks above held; its holder only records or removes
    //! a site.  Not acquired before fork() (QFLM_RESET), as it is taken with the smart lock's own lock held: the child
    //! keeps the table if the lock is free, else creates the lock again and abandons the table
    QFLR_SMART_LOCK_SITES = 1620,
    //! the end of the threads of the library in OpenSSL (openssl_thread_end_lock in lib/thread.cpp): held while OpenSSL
    //! frees what it keeps for the ending thread, which it does with a process-wide lock of its own held; its holder
    //! takes no other registered lock but the allocation tracking locks (and that of a debug hook, which ranks
    //! directly after it)
    QFLR_OPENSSL_THREAD_END = 1640,
    //! the debug output lock (printd())
    QFLR_DEBUG_OUTPUT = 1900,
    //! the locks of stdout and stderr (see QoreStdStreamLocker), which belong to the C library and are held while text
    //! is written, which can wait for the reader of a pipe without bound: never acquired before fork().  The child
    //! handler finds the streams that another thread was using; it runs before those of the locks above, so that they
    //! can write diagnostics
    QFLR_STD_STREAMS = 1925,
    //! the allocation tracking locks (only with ENABLE_ALLOC_TRACKING), which malloc() and free() take
    QFLR_ALLOC_TRACKING = 1950,
};

// defined when libqore is built with ThreadSanitizer: GCC defines __SANITIZE_THREAD__, clang 21 has only the feature
// test, so code that depends on ThreadSanitizer tests this macro
#if defined(__SANITIZE_THREAD__)
#define QORE_FORK_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define QORE_FORK_TSAN 1
#endif
#endif

//! the mode of the striped leaf lock arrays (a lock per stripe, 64 stripes each)
/** They are acquired before fork(), except with ThreadSanitizer: its deadlock detector handles at most 128 locks
    held by one thread, which the stripes alone would exceed, so TSan builds only re-initialize them in the child
*/
#ifdef QORE_FORK_TSAN
#define QFLM_STRIPED QFLM_RESET
#else
#define QFLM_STRIPED QFLM_ACQUIRE
#endif

//! returns the lock that protects the cache of generics of the object given, one of a striped array that the fork
//! handlers acquire before fork() (qore#7554)
/** The caches of generics belong to one object each (a generic hashdecl, a user variant, an IR type profile), too
    many to be acquired one by one before fork(), and their locks are held only around a read or a change of the cache
    itself.  An object therefore uses the stripe its address selects, so that a child of fork() never inherits one of
    them held by a thread that does not exist in it, and sees every cache consistent.  Two objects can share a stripe,
    so the holder of a stripe must not take the stripe of another object (or the same stripe again): the critical
    sections touch only the cache itself.

    The changes of a TreeMap are made with the stripe of the map held, in addition to the map's own lock (qore#10075).
*/
DLLLOCAL std::mutex& qore_cache_stripe_lock(const void* obj);

#ifdef DEBUG
//! returns the lock of the stripe \a i of qore_cache_stripe_lock(), or nullptr if there is no such stripe
DLLLOCAL std::mutex* qore_cache_stripe_dbg_lock(size_t i);
#endif

//! the type of the lock of the changes through weak references (qore_weak_write_lock()): a recursive mutex whose lock()
//! tries a bounded number of times before the thread sleeps
/** The lock is held for a change or a copy of one container, mostly for less time than it takes to put a thread to
    sleep and to wake it.
*/
class QoreWeakWriteLock {
public:
    DLLLOCAL void lock();

    DLLLOCAL bool try_lock() {
        return m.try_lock();
    }

    DLLLOCAL void unlock() {
        m.unlock();
    }

private:
    std::recursive_mutex m;
};

//! returns the lock that serializes the changes of lists and hashes that are made through weak references to them
//! (qore#9641) and the copies of such containers (QoreWeakReadGuard, qore#9670); the fork handlers only re-initialize
//! it in the child
/** The container has no lock of its own, and the locks of the lvalues that hold the weak references differ, so two
    threads changing the container through two weak references would otherwise change it at once.  There is one lock for
    all containers: a change can store a copy of another container that a weak reference designates, or go on to one,
    while it holds the lock, so that two threads could wait for each other with a lock for each container.  The lock is
    recursive for the same reason.  Containers that no weak reference designates never use it.  See
    LValueHelper::lockWeakWrite().

    A change of a container of a registered graph is made in a copy, without the lock, which is only held while the
    copy is made and while the change is applied to the container (qore#9670, qore#9701).  The owner of such a container
    takes the lock as well for a change that it makes in place (LValueHelper::lockMemberChange()).
*/
DLLLOCAL QoreWeakWriteLock& qore_weak_write_lock();

#ifdef DEBUG
//! true if the calling thread holds the lock of the changes through weak references of a lvalue helper
/** Debug builds assert that no lock of a variable or an object is taken while it is held: the order of the locks is
    that of the variable or object lock first, the weak-write lock after it (see qore_weak_write_lock())
*/
DLLLOCAL bool qore_thread_holds_weak_write() noexcept;
#endif

//! returns the TID of the calling thread, or -1 for a thread unknown to Qore; for the fork handlers
DLLLOCAL int qore_fork_get_tid();

//! returns the number of fork() calls that created this process from the process that loaded the library
/** An object that belongs to the process it was created in (its threads, descriptors and waiters) records this when
    it is created; if it differs later, the object is used in a child process created with fork(), where its threads
    do not exist
*/
DLLLOCAL unsigned qore_fork_get_generation();

//! tells a process from its ancestors and from the processes that it creates with fork()
/** The process ID alone does not: a child in a PID namespace of its own can have the ID of its parent.  The fork
    generation alone does not tell a child that was created without the fork handlers.  A child that was created without
    the fork handlers and has the ID of its parent is not told apart.
*/
struct QoreProcessIdentity {
    //! the process ID; 0 is no process
    pid_t pid = 0;
    //! see qore_fork_get_generation()
    unsigned generation = 0;

    //! returns the identity of the calling process
    DLLLOCAL static QoreProcessIdentity current() {
        return {static_cast<pid_t>(getpid()), qore_fork_get_generation()};
    }

    DLLLOCAL bool operator==(const QoreProcessIdentity& other) const {
        return pid == other.pid && generation == other.generation;
    }

    DLLLOCAL bool operator!=(const QoreProcessIdentity& other) const {
        return !(*this == other);
    }
};

struct QoreStdStreamState;

//! holds the lock of a stream of the C library, so that the text written is not mixed with other output to the stream
/** The output of programs, the reports of exceptions and the messages of the library go through this class; see "The
    standard streams" in design/fork-handlers.md for the diagnostics that do not.

    A thread can hold the lock of a stream for any time (it waits for the reader of a pipe), so fork() does not wait for
    it, and a child process created with fork() can inherit the lock held by a thread that does not exist there.  glibc
    initializes the locks of streams again in the child; musl and macOS do not.  There, the child handler
    (QFLR_STD_STREAMS) marks such a stream as lost: it is not used any more in the child nor in the processes that the
    child creates with fork(), and its text is written directly to the descriptor, with a lock of the library's own held
    in place of the stream's.  The text that was in the buffer of the stream belongs to the parent, which writes it; a
    child that finds the stream in use never does.

    The lock can be taken recursively.  A thread must not call fork() while it has an object of this class.
*/
class QoreStdStreamLocker {
public:
    //! takes the lock of the stream
    DLLLOCAL explicit QoreStdStreamLocker(FILE* fp) noexcept;

    //! releases the lock
    DLLLOCAL ~QoreStdStreamLocker();

    QoreStdStreamLocker(const QoreStdStreamLocker&) = delete;
    QoreStdStreamLocker& operator=(const QoreStdStreamLocker&) = delete;

    //! returns true if no function of the C library may be called for the stream: see getDescriptor()
    DLLLOCAL bool isLost() const {
        return lost;
    }

    //! returns the descriptor of a lost stream
    /** the number of the standard descriptor, as fileno() takes the lock of the stream in musl and macOS
    */
    DLLLOCAL int getDescriptor() const;

    //! writes to the descriptor of a lost stream; like fwrite(), it does not wait for room in a nonblocking descriptor
    DLLLOCAL void writeLost(const char* buf, size_t len) const noexcept;

private:
    FILE* fp;
    //! the state of stdout or stderr, nullptr for any other stream
    QoreStdStreamState* state;
    bool lost = false;
};

//! writes the buffer of the stream given, as fflush() does; does nothing for a stream that is lost in this process
/** see QoreStdStreamLocker
*/
DLLLOCAL void qore_stdio_flush(FILE* fp) noexcept;

//! writes the buffers of the output streams of the C library before a process ends with _exit()
/** In a child process created with fork(), a thread of the parent can have held the lock of a stream when the process
    was copied.  glibc initializes these locks again in the child; musl and macOS do not, so that only stdout and
    stderr are written there, each only if it is not lost (see QoreStdStreamLocker) and its lock is free: the function
    never waits for such a lock (qore#9941)
*/
DLLLOCAL void qore_flush_streams_at_exit();

//! returns true if the process must end without running exit-time handlers because a JIT compile still runs in LLVM
/** Called by qore_fork_child_quick_exit() at the end of the process; see QoreJIT::exitQuickly()
*/
DLLLOCAL bool qore_jit_exit_quickly();

//! a process-wide resource that is prepared before fork() and fixed up in the parent and the child after it
/** Constructing the object registers it; destroying it unregisters it.  The handlers run with the registry lock
    held and must not throw, allocate memory in the child, or call anything that takes another registered lock.
*/
class QoreForkHandler {
public:
    //! registers the handler
    /** @param rank the lock order rank
        @param name the name of the resource (for debugging)
    */
    DLLLOCAL QoreForkHandler(int rank, const char* name);

    //! unregisters the handler
    DLLLOCAL virtual ~QoreForkHandler();

    //! called before fork(), in increasing rank order
    DLLLOCAL virtual void prepare() noexcept = 0;

    //! called after fork() in the parent, in decreasing rank order
    DLLLOCAL virtual void parent() noexcept = 0;

    //! called after fork() in the child, in decreasing rank order
    DLLLOCAL virtual void child() noexcept = 0;

    //! returns the rank
    DLLLOCAL int getRank() const {
        return rank;
    }

    //! returns the name
    DLLLOCAL const char* getName() const {
        return name;
    }

    QoreForkHandler(const QoreForkHandler&) = delete;
    QoreForkHandler& operator=(const QoreForkHandler&) = delete;

private:
    int rank;
    const char* name;
};

//! how the fork handlers treat a lock
enum QoreForkLockMode {
    //! the lock is acquired before fork(): its critical sections are short and do not block
    QFLM_ACQUIRE,
    //! the lock is only re-initialized in the child: it can be held for a long time or across blocking operations,
    //! so the data it protects can be inconsistent in the child if another thread held it (the owner of the data
    //! repairs or abandons it)
    QFLM_RESET,
    //! the lock is acquired before fork() only if it is free (it can be held for a long time); in the child it is
    //! re-initialized, and its owner learns whether it was acquired (see wasAcquired()), so that it can stop using
    //! the data the lock protects if another thread held it
    QFLM_TRY,
};

//! the fork handler for a QoreThreadLock (or a QoreRecursiveThreadLock) and the conditions bound to it
class QoreForkThreadLock : public QoreForkHandler {
public:
    //! registers the lock
    /** @param l the lock
        @param rank the lock order rank
        @param name the name of the lock
        @param mode how the lock is treated
        @param recursive true if the lock is a QoreRecursiveThreadLock
        @param conds the conditions used with the lock
        @param attr the attributes of a lock that only its owner can release (an error-checking one), which was created
        with them: like a recursive lock, it is initialized again in the child.  Not for a lock with QFLM_ACQUIRE
        where the C library is musl; see complex_type_lock_attr()
    */
    DLLLOCAL QoreForkThreadLock(QoreThreadLock& l, int rank, const char* name, QoreForkLockMode mode = QFLM_ACQUIRE,
            bool recursive = false, std::initializer_list<QoreCondition*> conds = {},
            const pthread_mutexattr_t* attr = nullptr)
            : QoreForkHandler(rank, name), l(l), mode(mode), recursive(recursive), conds(conds), attr(attr) {
    }

    DLLLOCAL void prepare() noexcept override;
    DLLLOCAL void parent() noexcept override;
    DLLLOCAL void child() noexcept override;

    //! returns true if the lock was acquired before fork()
    /** valid in the child, also in the child handlers of lower ranks, which run after this one
    */
    DLLLOCAL bool wasAcquired() const {
        return acquired;
    }

private:
    QoreThreadLock& l;
    QoreForkLockMode mode;
    bool recursive;
    std::vector<QoreCondition*> conds;
    const pthread_mutexattr_t* attr;
    //! true if prepare() acquired the lock; only accessed by the forking thread with the registry lock held
    bool acquired = false;
};

#ifdef DEBUG
//! a test hook called by the prepare handler, in the forking thread, before each handler is prepared
/** The hook is called with the handler's name and the registry lock held; see the fork unit tests in ql_debug.cpp
*/
DLLLOCAL extern std::atomic<void (*)(const char* name)> qore_fork_prepare_hook;

//! a test hook called when a fork prepare handler tries to lock a std::mutex or std::shared_mutex and finds it
//! contended
/** The hook runs in the forking thread with the registry lock and all fork locks taken so far held, so it must not
    take any fork-registered lock; see the fork unit tests in ql_debug.cpp
*/
DLLLOCAL extern std::atomic<void (*)(const void* m) noexcept> qore_fork_contended_hook;

//! returns the registered handler with the given name, or nullptr; for tests
DLLLOCAL QoreForkHandler* qore_fork_find_handler(const char* name);
#endif

//! the fork handler for a QoreRWLock
class QoreForkRWLock : public QoreForkHandler {
public:
    //! registers the lock
    DLLLOCAL QoreForkRWLock(QoreRWLock& l, int rank, const char* name, QoreForkLockMode mode = QFLM_ACQUIRE)
            : QoreForkHandler(rank, name), l(l), mode(mode) {
    }

    DLLLOCAL void prepare() noexcept override;
    DLLLOCAL void parent() noexcept override;
    DLLLOCAL void child() noexcept override;

private:
    QoreRWLock& l;
    QoreForkLockMode mode;
};

//! the fork handler for a std::mutex and the condition variables bound to it
class QoreForkStdMutex : public QoreForkHandler {
public:
    //! registers the mutex
    DLLLOCAL QoreForkStdMutex(std::mutex& m, int rank, const char* name, QoreForkLockMode mode = QFLM_ACQUIRE,
            std::initializer_list<std::condition_variable*> conds = {})
            : QoreForkHandler(rank, name), m(m), mode(mode), conds(conds) {
    }

    DLLLOCAL void prepare() noexcept override;
    DLLLOCAL void parent() noexcept override;
    DLLLOCAL void child() noexcept override;

    //! returns true if the mutex was acquired before fork()
    /** valid in the child, also in the child handlers of lower ranks, which run after this one
    */
    DLLLOCAL bool wasAcquired() const {
        return acquired;
    }

#ifdef DEBUG
    //! returns the mutex, for the debug hook that holds it in another thread across fork()
    DLLLOCAL std::mutex& dbgMutex() {
        return m;
    }
#endif

private:
    std::mutex& m;
    QoreForkLockMode mode;
    std::vector<std::condition_variable*> conds;
    //! true if prepare() acquired the mutex; only accessed by the forking thread with the registry lock held
    bool acquired = false;
};

//! the fork handler for a std::shared_mutex whose holders never block
class QoreForkSharedMutex : public QoreForkHandler {
public:
    //! registers the lock, which is acquired exclusively before fork()
    DLLLOCAL QoreForkSharedMutex(std::shared_mutex& m, int rank, const char* name) : QoreForkHandler(rank, name), m(m) {
    }

    DLLLOCAL void prepare() noexcept override;
    DLLLOCAL void parent() noexcept override;
    DLLLOCAL void child() noexcept override;

private:
    std::shared_mutex& m;
};

//! the fork handler for a QoreCounter with static storage duration
/** The count is kept; the waiters are gone in the child
*/
class QoreForkCounter : public QoreForkHandler {
public:
    //! registers the counter
    DLLLOCAL QoreForkCounter(QoreCounter& c, int rank, const char* name) : QoreForkHandler(rank, name), c(c) {
    }

    DLLLOCAL void prepare() noexcept override;
    DLLLOCAL void parent() noexcept override;
    DLLLOCAL void child() noexcept override;

private:
    QoreCounter& c;
};

#endif
