# Fork handlers: process-wide locks in a child created with fork()

Copyright (C) 2026 Qore Technologies, s.r.o.

A child process created with `fork()` runs only the thread that called `fork()`. Every lock that another thread
held at that moment stays locked in the child, and every condition variable still counts the waiters of the
parent. Before these handlers, a Qore `fork()` made while another thread started or exited waited forever in the
child: `QoreSignalManager::postFork()` restarts the signal thread, which needs the thread list's lock, and threads
hold that lock when they start and exit.

The library therefore registers its process-wide locks with fork handlers (`include/qore/intern/QoreForkHandlers.h`,
`lib/QoreForkHandlers.cpp`). One set of `pthread_atfork()` handlers runs them for every `fork()` in the process,
whoever calls it: Qore's `fork()`, and native code in modules or the embedding program. `posix_spawn()`, which
`system()` and the backquote operator use, does not run them (glibc, musl and macOS implement it without the fork
handlers).

## How a handler works

Each handler belongs to one rank (the lock order below) and one mode:

| Mode | Before `fork()` | In the parent | In the child |
|---|---|---|---|
| `QFLM_ACQUIRE` | acquires the lock (waits for its holder) | releases it | releases it (it is held by the forking thread); a recursive lock is initialized again |
| `QFLM_TRY` | acquires the lock only if it is free | releases it if acquired | initializes it again; the owner learns from `wasAcquired()` whether the protected data is consistent |
| `QFLM_RESET` | nothing | nothing | initializes it again; the owner repairs or abandons the protected data |

- The prepare handlers run in increasing rank order with the registry lock held; the parent and child handlers run
  in decreasing rank order.
- `ACQUIRE` is for locks whose critical sections are short and never block on another thread: the forking thread
  waits for them, and the data they protect is consistent when the process is copied.
- `TRY` and `RESET` are for locks that can be held for a long time or across operations that wait for other threads
  (module loading, LLVM compilation, running compiled initializers): waiting for them before `fork()` could
  deadlock the parent, which before these handlers could always fork.
- A leaf lock that a handled object owns and that its holders take only briefly, with no lock order of its own (a Program's parse option lock `po_mutex` and the condition of the copies of its external data, the parse option mask locks of the module manager and of each module, the debug lock of the thread list's records of cancellable waits), is initialized again in the child by the handler of its owner, which also drops the state of the parent's other threads (ex: their copies of a Program's external data in progress).
- A `std::shared_mutex` (`QoreForkSharedMutex`) is acquired exclusively before `fork()`, and is created again in the child
  after it has been released: glibc counts the threads that wait to read it in the lock itself and gives the lock to
  them when the writer releases it, so a child that only released it could never take it exclusively again.
- Conditions bound to a lock are initialized again in the child too: their waiters do not exist there, and a glibc
  condition variable with waiters that never return can block a later signal or broadcast.
- A plain mutex (`std::mutex`, a non-recursive `QoreThreadLock`) that the forking thread acquired before `fork()` is
  unlocked in the child, so that ThreadSanitizer sees the release: a lock that it considers held for the rest of the
  child's life makes it report a lock order inversion for every lock that the child takes after it and that was taken
  before it in the parent (qore#6177's leaf lock, which the parent takes under a Program's options lock, showed it).
  The handlers with fork code of their own release such locks in the child too (qore#6817: one that they initialized
  again made TSan report double locks, and races on every access made under the lock afterwards): the thread list's
  lock, the signal manager's mutex and the lock of its thread count, the process-wide thread counters, the condition
  waker's and the external thread reaper's locks, the DBI object registry's, the asynchronous I/O controller
  singleton's, the sandbox watchdog's and the exit hooks' locks, the counters of `QoreForkCounter`
  (`qore_counter_ops::releaseAfterFork()`), and the locks that `qore_fork_prepare_thread_lock()` acquired, which
  `qore_fork_child_thread_lock()` releases.  The striped leaf locks are the exception: they are initialized again in the
  child (TSan builds do not acquire them before `fork()`, so TSan never considers them held; `QFLM_STRIPED`, below).
  Any other lock is initialized again in the child rather than unlocked: a recursive mutex held by the forking thread
  cannot be unlocked there on glibc (its owner is the parent's thread ID), and a lock that the handler did not
  acquire can be held by a thread that does not exist in the child. It is first reset by assigning its static
  initializer, since a held `pthread_rwlock_t` cannot be initialized again on macOS (`EBUSY`); the environment lock
  is only reset that way.

## Lock order

A thread holding a lock of a given rank may only acquire locks of a higher rank (or locks that are not registered).
Locks of the same rank are never held together. The prepare handlers acquire in increasing rank order, so they
cannot deadlock with a thread that keeps to the order.

| Rank | Lock | Mode | May acquire while held |
|---|---|---|---|
| 0 | the handler registry | (held by the handlers) | — |
| 40 | AOT lazy constant initialization lock | RESET | anything (runs compiled initializers) |
| 50 | module manager (`QMM.mutex`) | RESET | anything (held across `dlopen()`) |
| 60 | module locks held across user code or input (`QFR_MODULE_RESET`: linenoise) | RESET | anything |
| 70 | the lock that serializes the writes through weak references to lists and hashes, and the copies made of a list or hash that a weak reference designates (`qore_weak_write_lock()`, `QoreWeakReadGuard`, qore#9641, qore#9670); for one that a registered graph holds, it serializes making the copy and applying the change (qore#9701), and a change that the owner of the container makes in place (`LValueHelper::lockMemberChange()`: a removal by code that no sandbox governs, and the writes of an object's own update) | RESET | nothing: it is one recursive lock for all containers, as a write can copy a second container that it stores, or go on to one, while it holds the lock; a thread holding it takes no lock of a variable or an object and runs no Qore code (the lvalue helper releases it first, after referencing the object that it goes on to, copies the members of an object that `+=` adds with it released, binds the reference elements that it stores with it released, and converts a value whose conversion runs member initializers of a hashdecl or reads an iterator with it released (`QoreBindRetry::setConversion()`); it does not wait with the lock held for a change of a registered variable or object in another thread; the release of an object or a captured variable that is not made by the fast path is made after the lock (`qore_weak_defer_release()`); debug builds assert it in `qore_var_rwlock_ops::wrlockImpl()`/`rdlockImpl()` and `UserVariantBase::evalIntern()`), and it is never acquired before `fork()` |
| 80 | the lock that serializes the deferred initialization of closures (`deferred_closure_init_lock`): a recursive lock held while a closure of a constant expression is initialized; held again in the child as often as the forking thread held it | RESET | anything |
| 90 | the gate of the analyses of IR functions (`ir_analysis`): held shared while a function is prepared for the IR interpreter, with the lock of the function held | ACQUIRE | anything registered below |
| 100 | signal manager (`QSM.mutex`, with `QSM.tcount`) | ACQUIRE | thread list, signal thread counter |
| 110 | the thread counter of the signal manager (`QSM.tcount`): no handler of its own, the handler of the signal manager takes and releases it | with rank 100 | nothing registered |
| 150 | JIT compile lock (`QoreJIT::compile_mutex`) | TRY | JIT caches, JIT queue, type caches, environment |
| 200 | async I/O controller singleton | ACQUIRE | Program cleanup callbacks |
| 210 | the stripes of the locks of the poll operations (`poll_op_stripes`: 64 for the operations with a C++ poll operation and 64 for the others, qore#10143); the deletion of an operation takes the lock of its controller (one per controller, not registered) with one held | ACQUIRE | the locks that the holders of a controller's lock take: thread counters, the exit admission gate, thread list, condition waker and stack lock (it can start the I/O threads), leaf locks; no value that can have a destructor is released with it held |
| 300 | AOT module state | ACQUIRE | condition waker, thread list |
| 310 | plugin registry | ACQUIRE | thread list (cancellation checks), environment |
| 320 | time zone manager (`QTZM`) | ACQUIRE | thread list (cancellation checks) |
| 400 | thread counters (`thread_counter`, `tp_thread_counter`) and the counts of the OS threads of the sandboxes (`sandbox_os_threads`), in whose waits a start checks for cancellation | ACQUIRE | thread list, condition waker (cancellable waits) |
| 450 | module locks whose holders check for cancellation (`QFR_MODULE_CANCELLABLE`: the sshutil registry) | ACQUIRE | thread list, leaf locks |
| 470 | the entries of threads into the quiescent waits of type retirement (`qore_type_wait_entry_lock`, debug builds only; its condition is initialized again in the child) | ACQUIRE | thread list |
| 480 | exit admission gate (`exit_admission->m`, qore#8294): a thread that `exit()` does not count allocates its TID with it held | ACQUIRE | thread list |
| 500 | thread list (`thread_list.lck`) | ACQUIRE | condition waker, stack lock |
| 510 | condition waker (`cond_waker.lck`) | ACQUIRE | — |
| 520 | stack lock (`stack_lck`) | ACQUIRE | — (only `pthread_create()`) |
| 900 | the registry of the tombstones of retired declarations (`QoreTombstoneRegistry`): making a tombstone creates declarations and types | ACQUIRE | leaf locks (complex types, class IDs), the type registries below |
| 940 | the lock of the registry of the data of builtin classes (`DataRegistry::lck` in `lib/QoreClass.cpp`, qore#7702): taken when a class is published (`qore_class_private::markReachable()`), when the data of classes are completed or their abstract methods resolved, and when the abstract methods of a class whose data are not final are read | ACQUIRE | the member additions lock (950), leaf locks, the class data locks, the registry of ancestries (945) |
| 945 | the lock of the registry of the subclasses of classes whose ancestries are not final (`class_ancestry_registry`, `AncestryRegistry::lck` in `lib/QoreClass.cpp`) | ACQUIRE | the class data locks |
| 950 | the lock that serializes the member additions of classes with their publication (`qore_class_private::addMemberApi()`) | ACQUIRE | leaf locks, the type registries |
| 960 | the lock that serializes the first setting of the location of a namespace (`namespace_locations`): the paths of the declarations of the namespace are updated with it held | ACQUIRE | leaf locks and the locks below |
| 970 | the lock that serializes the creation of the per-Program cache of library classes (`program_cache_create`) | ACQUIRE | leaf locks (the registry of the caches, the stripe locks of the records of Programs) |
| 1000 | leaf locks: caches and registries (among them the JIT caches, the AOT pending constants, the AOT regex cache, the registry of the native fast entries of AOT modules, the content hashes of the sources of linked AOT modules, the DBI object registry, the sandbox watchdog's deadline map, the insertion into the value sets of the parse options of Programs (`qore_parse_options_values_mutex`, held only while a value is inserted: a Program's options lock is held across checks and parses and cannot be acquired before `fork()`), the stripe locks of the records of Programs that other threads change at run time (`program_thread_containers`: the containers that record the threads of Programs, the records of a thread's Programs and of its thread-local data, the records of Programs that change at run time and at module load, their breakpoints, and the Programs of debug programs; held only while one of them is changed, under the owner's lock: these locks are per object, and held across waits, user code or other locks, so they cannot be acquired before `fork()`), the set of Programs left allocated at exit (`left_programs`), the registry of the records of the fast entries of threads into Programs (`fast_program_entries`, taken with a Program's lock held while the records are checked; the child keeps only the forking thread's records), the count of thread data of debug builds (`tpd_live_count`), the table of the records of the frames that were running when a debugger attached (`debug_attach_frames`: held only while a record is made, dropped or looked up), the keys of AOT code converted at run time (`aot_keys`), the list of thread cleanup functions (`thread_cleanup_list`), the binary modules loaded with isolated dependencies (`isolated_modules`), the shared certificate stores (`ssl_trust_stores`), the registry of the per-Program caches (`program_caches`), the enforcement levels of sandbox managers and the thread pools that wait for a slot of one (`sandbox_enforcement_level`, `sandbox_slot_waiters`), and the QUIC idle-close test hook of debug builds), and the leaf locks of modules (`QFR_MODULE_LEAF`: the i18n locale data fallbacks, the logger_bin event start time and id sequence, the ml ONNX provider list) | ACQUIRE | environment, the secret key of the keyed hashes (1600), debug output, allocation tracking |
| 1005 | the queue of the JIT's background compiler (`bg_queue_mutex`), taken with the program registry's lock held when a compile is queued for Programs that are still registered (`runWithRegisteredPrograms()`, qore#7814) | ACQUIRE | the type epoch holds (1030) |
| 1010 | the class data locks (`qore_class_data_locks`, which every construction of an object through a copied class handle takes, qore#6732), taken with the complex types lock held when a class is referenced under it (`QoreTypeDeclRefs::addMortalDecls()`, qore#7812) | ACQUIRE | nothing registered |
| 1015 | the registry of the pending classes (`QorePendingClassRegistry`, qore#7703), taken with the complex types lock held when a union or a wildcard type made from the types of a pending class registers its copies of their specs (`qore_pending_class_track_copied_specs()`) | ACQUIRE | nothing registered |
| 1020 | the registry of the generic caches by the types their keys name (`QoreGenericCacheRegistry`), taken with the complex types lock held | ACQUIRE | the locks of the caches (one per object, not registered) |
| 1025 | the stripes of the locks of the caches of generics that belong to one object each (`qore_cache_stripe_lock()`): the cache of the concrete declarations of a generic hashdecl, the specialized IR of a user variant and the extended type counts of an IR type profile, taken with the generic cache registry's lock held; also the other caches of one object named under "One-time initialization" | ACQUIRE | — |
| 1030 | the registry of the epoch holds of type retirement (`QoreTypeEpochHold`), taken with the JIT's background queue lock held | ACQUIRE | — |
| 1040 | the debug registries of the live types and declarations (debug builds only), taken whenever a type or a declaration is created or destroyed; and the debug holds of the retirement and free of declarations (`type_retirement_hold`, debug builds only, taken with no type lock held; its condition is initialized again in the child) | ACQUIRE | — |
| 1050 | the locks of the table of the objects that builtin methods pin while they store values (`registered_store_pins`, `QoreRegisteredStore` in `lib/QoreObject.cpp`), taken after every other lock; a pin is on the stack of its thread, so the child keeps only the pins of the forking thread, and an object that sandboxed code was changing by name is marked as if the change had ended (`registered-store-fork.qtest`) | ACQUIRE | the descriptions of the changes of governed code (1060); for an object that is marked, also a try-lock of the object and the lock of the rules for the private data of builtin classes (`private_data_rule_lock` in `lib/QoreSandboxManager.cpp`), shared, whose holders take no lock |
| 1060 | the descriptions of the changes of governed code that marked objects (`governed_attach_records`), taken when an object is marked or destroyed | ACQUIRE | — |
| 1065 | the registry of the rules for the private data of builtin classes (`private_data_rules`, a `std::shared_mutex`), read when an object is checked or marked | ACQUIRE | — |
| 1070 | the registry of the provenance of call references and closures (`call_reference_provenance`, a `std::shared_mutex`), used when one is created, called or destroyed where a sandbox is involved | ACQUIRE | the registry below |
| 1075 | the tables of what is kept apart from an object, a buffer or a sandbox manager: the classes that vouch for an object (`vouched_objects`), the owners and holders of a buffer (`buffer_tracks`), the serial numbers of the managers (`sandbox_serials`); and the record of the URLs reported in the URL parse mode Warn (`url_parse_warnings`): taken when such a value is created, used or destroyed, which can be under any lock above | ACQUIRE | — |
| 1080 | the registry of the sandbox managers that untrusted code created (`sandbox_untrusted_creators`), taken when a manager is destroyed, which can be under any lock above | ACQUIRE | — |
| 1085 | the registry of the cancel callbacks that are registered at the sandboxes of enclosing calls (`sandbox_enclosing_cancel_callbacks`), taken when a driver starts or ends an operation that an interrupt cancels | ACQUIRE | — |
| 1090 | the process-end callbacks of the modules (`process_end_callbacks`, `qore_register_process_end_callback()`), which every process takes when it ends, also a child; a module can deregister a callback with any lock of its own held, also one at the rank of the leaf locks; no callback is called while it is held | ACQUIRE | — |
| 1095 | the table of the type accounts of the isolation domains (`QoreTypeAccountTable` in `lib/QoreSandboxManager.cpp`), taken when the account of a sandbox with an isolation domain is needed for the first time, by the construction of a Program in the sandbox's code, for example | ACQUIRE | — |
| 1097 | the 64 locks of what poll operations give to other threads (`poll_output`, `QorePollOutputLocker`): held while an output is exchanged or referenced, with the lock of a socket or of an operation held | ACQUIRE | — |
| 1100 | LLVM target initialization (`qore_llvm_initialize_targets()`): held while LLVM registers its targets, once per process | ACQUIRE | — |
| 1500 | environment (`SystemEnvironment`) | ACQUIRE | the secret key of the keyed hashes (1600), debug output, allocation tracking |
| 1550 | the close-on-exec window of the pipes (`qore_cloexec_window` in `lib/QoreFile.cpp`, qore#8595): a POSIX read-write lock held shared only between `pipe()` and the `fcntl()` calls that make the ends close-on-exec where the running system has no `pipe2()` (macOS before 27), exclusively by the prepare handler and by the library's own `posix_spawn()` and `exec()` calls (`QoreCloexecWindowSpawnHelper`, after the environment lock); see "The close-on-exec window of pipes" | ACQUIRE (exclusive) | — |
| 1560 | the registry of the owned descriptors (`owned_descriptors`), taken by the socket functions of the resolvers, also with the environment held | ACQUIRE | — |
| 1600 | the creation of the secret key of the keyed hashes (`hash_process_key`, qore#7750): taken when the key is first needed, under any lock above (an insert into a hash can need it); the random bytes are read before it is taken, so its holder only stores the key | ACQUIRE | — |
| 1610 | the registry of the keyed hash sites of debug builds (`dbg_keyed_hash_sites`, qore#7750): taken when a container with a keyed hash is constructed | ACQUIRE | allocation tracking |
| 1615 | the first use of a condition, a smart lock or a queue in a child (`qore_condition_ops::getRenewLock()`): taken under any lock above when such an object has the generation of another process; its holder initializes the object again and waits for nothing: it only tries the object's own mutex, calls no Qore code and allocates nothing | ACQUIRE | — |
| 1620 | the table of the sites of the smart locks held exclusively, of debug builds (`dbg_smart_lock_sites`, qore#8166): taken at each exclusive grab and release of a smart lock (`Mutex`, an `RWLock`'s write lock, the gates of synchronized code), which the error of a lock deleted while another thread holds it names; it is taken with the smart lock's own lock held, so a prepare handler that waited for it would leave that lock held in the child: the child tries it, keeps the table if it is free (no thread was changing it at the fork), and otherwise creates it again and abandons the table, which stays reachable | RESET | allocation tracking |
| 1640 | the end of the threads of the library in OpenSSL (`openssl_thread_end_lock` in `lib/thread.cpp`); see "The end of a thread in OpenSSL" | ACQUIRE | allocation tracking |
| 1900 | debug output (`printd()`) | ACQUIRE | allocation tracking |
| 1925 | the locks of `stdout` and `stderr` (`std_streams`, `QoreStdStreamLocker`), which belong to the C library, and the locks that take their place in a child that lost a stream; see "The standard streams" | none before `fork()`; a handler of its own in the child | a holder can wait for room in a pipe, and then checks for cancellation (thread list, condition waker): `fork()` never waits for it |
| 1950 | allocation tracking (only with `ENABLE_ALLOC_TRACKING`) | ACQUIRE | — |

The environment lock ranks near the top: its holders only copy variables and change the environment, so it is a
leaf, and every lock that reads the environment while held (there are hundreds of such reads) ranks below it. Code
that creates processes or calls libraries that read the environment holds another lock, which the handlers do not
acquire (see "The environment" below).

The striped leaf lock arrays (the 64 constant value locks, the 64 class data locks, the 64 opaque target shard locks
and the 64 stripe locks of the records of Programs, and the 16 locks of the table of the objects that builtin methods
pin while they store values), the 128 stripe locks of the poll operations and the 64 locks of their outputs are
acquired like other locks, except with
ThreadSanitizer:
its deadlock detector handles at most 128 locks held by one thread, which the stripes alone would exceed, so TSan
builds only initialize them again in the child (`QFLM_STRIPED`). The child handler of the stripes of the records of
Programs releases the locks that the forking thread acquired before `fork()`, and initializes them again in TSan
builds.

### Rules

- A handler runs no code that can use a lock of another handler: in the child, the handlers of lower ranks have not run
  yet, and their locks are still held.  The queues of the subscriptions of a Program whose thread events the child
  closes are released by a handler: this destroys no value, as a queue is emptied when its `Queue` object is destroyed,
  and an object that exists holds a reference to its queue.
- A handler is registered when its object is constructed (static initialization, or the first use of a
  function-local static) and must not be registered while another registered lock is held.
- A mutex has one handler: a second one, under any name, would make each `fork()` wait for itself
  (`test_one_handler` in `examples/test/runner/test_fork_object_mutexes.py`).
- A thread must not call `fork()` while it holds a registered lock that is acquired before `fork()`: it would wait
  for itself. Holding the environment lock across `fork()` (inside an `AtomicEnvironmentSetter`) does not make the
  forking thread wait for itself, but the handlers would then acquire every other lock while it is held, and a
  thread holding one of them while it waits for the environment lock would deadlock with the forking thread, so it
  is not allowed either (an assertion in debug builds; see `SystemEnvironment`). Process creation with `fork()`
  needs no hold, since the handlers hold the lock while the process is copied; `posix_spawn()` runs no handlers, so
  its callers hold a `QoreEnvironmentReadLock` (the environment change lock, which `fork()` does not wait for), and
  then a `QoreCloexecWindowSpawnHelper`, as does `exec()` (see "The close-on-exec window of pipes").
- No lock that the prepare handlers wait for (`ACQUIRE`, the registry, and the locks of modules registered with
  `qore_register_fork_handler()` in that mode) may be held across a call that can wait for the lock of the dynamic
  linker: `dlopen()`, `dlclose()`, and every library function that can call them. On macOS, `fork()` takes that lock
  before it runs the `pthread_atfork()` handlers (see "The dynamic linker" below), so such a hold deadlocks with any
  `fork()` in the process, made by any code.
- No user code runs while a registered `ACQUIRE` lock is held. The thread list lock used to be held while a
  Program's thread initialization code ran (`QoreThreadList::activate()`); that code now runs when the thread enters
  its Program in `op_background_thread()`, without the lock (see program-thread-entry-handlers.md).
- A `RESET` lock that can be held across `fork()` by the forking thread itself must count its holds per thread, so
  that the child can take it again as often (the AOT lazy constant initialization lock runs compiled initializers,
  which can call `fork()`).
- Data that other threads change under a lock that cannot be acquired before `fork()` (a lock of each object of a
  kind, or one held across waits, user code or other locks) and that the child uses must be changed under a leaf
  lock that is acquired before `fork()` as well, held only around the change itself: the stripe locks of the records
  of Programs (`qore_program_private_base::recordLock()`, keyed by the object that owns the data).  The owner's lock
  is then only initialized again in the child.  A lock that is not acquired before `fork()` must be initialized again
  in the child wherever the child can still reach it (a Program, the Program data of a thread, a debug program), and
  a counter of holds that something waits on to reach zero keeps only the forking thread's holds
  (`QoreForkCountedHold`).  Data whose changes are single stores, or ordered so that any prefix of them is
  consistent, needs no stripe (the lock state of a Program's parse options, its sandbox manager).  A lock that the
  child initializes again must not be held across user code (which can call `fork()`): a debug program releases
  the Programs that it removes after its lock.
- A recursive lock must not be created during static initialization: the recursive mutex attributes are only
  initialized by `qore_init()`, and a `QoreRecursiveThreadLock` created before is not recursive. Locks that a handler
  needs before their first use are created in `qore_init()` (`qore_aot_runtime_init_once()`).

### The end of a thread in OpenSSL

OpenSSL keeps data for each thread that uses it (its error queue, its random generators), and a register of these
threads with one process-wide lock. A thread takes the lock when it uses OpenSSL for the first time, and when it ends:
the lock is held while the data are freed, by a thread-local destructor if the thread did not do it itself. A child
copied at that moment has the lock held by a thread that does not exist in it, and every thread that the child starts
waits forever at its first use of OpenSSL, also for a hash (`Object::uniqueHash()`) or a plain socket.

A thread of the library therefore calls `OPENSSL_thread_stop()` itself at its end (`q_end_openssl_thread()`), after its
Qore data have been released, with the lock of rank 1640 held, which `fork()` acquires. It holds the lock only while
OpenSSL frees the data; OpenSSL's own lock serializes the ending threads in any case. The signal thread makes the call
too: Qore's `fork()` waits for its end before the process is copied, but the `fork()` of native code does not. Qore's
`fork()` therefore waits in `QoreSignalManager::preFork()` for a thread that needs this lock: no thread may keep the
lock until `fork()` has reached its handlers.

The native threads in which the library runs none of the code that can use OpenSSL do not make the call: the reapers of
threads, the condition waker, the watchdog of the sandbox limits, the thread that compiles with LLVM, and the thread
that waits for a child process. A thread that did not use OpenSSL has no data there to free.

`examples/test/qore/threads/fork-ending-openssl-thread.qtest` holds an ending thread with OpenSSL's lock held (a debug
hook registers an OpenSSL provider without algorithms, whose function for the end of a thread OpenSSL calls there) until
the lock is waited for, and uses OpenSSL in a new thread of the child. With signal handling the signal thread waits for
it first; the test runs itself again with `-b`, where `fork()` does.

What remains is named under "What is not covered".

### The close-on-exec window of pipes

Where the running system has no `pipe2()` (macOS before 27; qore#8540 fu1 checks it at run time),
`qore_pipe_cloexec()` creates a pipe with `pipe()` and makes its ends close-on-exec with `fcntl()` afterwards. A
program started in between would inherit the ends: a command of `backquote()` that keeps the write end makes the
`backquote()` of another thread wait until it ends (qore#8567, qore#8595). The window between the two calls is
held shared on a POSIX read-write lock of rank 1550 (`qore_cloexec_window`, statically initialized and never
destroyed), and the starts of programs take it exclusively:

- `fork()`, made by any code in the process, through the prepare handler of the lock (`pthread_atfork()`), so that
  the child never has an end that is not close-on-exec yet;
- the library's own `posix_spawn()` calls (`backquote()`, `system()`) and `exec()`, which run no fork handler, with a
  `QoreCloexecWindowSpawnHelper` taken after the environment lock (1500), as the rank order requires.

It cannot deadlock: the shared holder holds it only between `pipe()` and `fcntl()`, takes no other lock, allocates
nothing, raises no exception and waits for nothing, so a forking thread that waits for it with the locks of lower
ranks held is never waited for by its holder; a thread that creates a pipe while it holds a lock of a lower rank (the
thread list, for the wakeup pipe of the systems that have neither eventfd nor kqueue) takes the window after it, in
rank order. The exclusive holders take it last (after the environment lock) and hold it only across the start of
the program. The child initializes it again (the forking thread holds it exclusively there, and no shared holder
exists). `qore/misc/pipe-cloexec.qtest` holds a pipe in its window with a debug hook while another thread calls
`fork()` or starts a program as the library does, and checks that the start waits, that it ends once the pipe is
released, and that the program inherits no end (`dbg_cloexec_window_check()`, with the path of a system without
`pipe2()` forced by `dbg_pipe2_fallback()`).

The other pipes and wakeup descriptors of the library are not in such a window: eventfd on Linux, and kqueues on
macOS (the event notifiers, qore#8568, and the notification of the threads that wait on named pipes, qore#8595),
which no program that the process starts inherits.

### The dynamic linker

On macOS (checked on macOS 26, arm64), `fork()` calls `libSystem_atfork_prepare()`, which takes the lock of the
dynamic linker before it runs the `pthread_atfork()` prepare handlers, and releases it after the parent and child
handlers:

```
libSystem_atfork_prepare:
    bl _dyld_dlopen_atfork_prepare        ; dyld4::RuntimeLocks::takeDlopenLockBeforeFork()
    bl _pthread_atfork_prepare_handlers   ; the handlers registered with pthread_atfork(): the library's
    bl _libSC_info_fork_prepare
    ...
    bl _dyld_atfork_prepare               ; the other locks of the dynamic linker
    bl _malloc_fork_prepare
    ...
```

`dlclose()` takes the same lock (`dyld4::APIs::dlclose()` calls `takeDlopenLockBeforeFork()`), and so does
`dlopen()`; `dlsym()` takes the loaders lock, which `_dyld_atfork_prepare()` takes after the handlers, so it is not
part of this order. Every lock that a prepare handler waits for therefore ranks after the lock of the dynamic linker
on macOS, and must not be held across `dlopen()` or `dlclose()`, including those that libraries make internally.
glibc and musl take their loader locks after the handlers (musl) or only reset them in the child (glibc), but the
rule holds on every platform, since the library's lock order is the same everywhere.

The module manager's lock is held across `dlopen()` and `dlclose()`; it is reset in the child and never acquired
before `fork()`. The other library code that calls `dlopen()` or `dlclose()` holds no registered lock.

### The environment

The process environment is protected by two read-write locks (`lib/SystemEnvironment.cpp`):

| Lock | Held shared | Held exclusively | Before `fork()` | In the child |
|---|---|---|---|---|
| environment lock (rank 1500) | to copy a variable: `SystemEnvironment::get()`, `isSet()`, `valueExists()`, `QoreEnvironmentValue` | to change the environment: `SystemEnvironment::set()`, `unset()`, `AtomicEnvironmentSetter` | acquired exclusively | reset |
| environment change lock (not ranked) | to use the environment with the C library directly: `QoreEnvironmentReadLock` (passing `environ` to `posix_spawn()` or `execvp()`, `popen()`, `system()`, `localtime_r()`, c-ares channel creation and the start of a c-ares lookup, which reads `HOSTALIASES`, OpenSSL's default CA paths, the ENV hash) | to change the environment, before the environment lock | not acquired | reset |

- A change takes the change lock and then the environment lock, both exclusively, so while the forking thread holds
  the environment lock, no other thread is changing the environment, and the child gets a consistent copy.
- The handler does not wait for the holders of the change lock: they run library code that can take a long time and
  can wait for other locks, among them the lock of the dynamic linker that the forking thread holds. c-ares calls
  `dlopen()` and `dlclose()` whenever it creates a channel on macOS (`ares_init_sysconfig_macos()`), and creating a
  channel while holding the environment lock deadlocked `qorus-core` with a thread calling `fork()` (the forking
  thread held the lock of the dynamic linker and the library's other locks, and waited for the environment lock;
  the thread creating the channel held the environment lock and waited in `dlclose()`; every other thread waited for
  one of the forking thread's locks).
- A holder of the change lock can call `fork()`; it cannot change the environment (`EDEADLK`).
- The change lock is always acquired before the environment lock (an assertion in debug builds). A change waits for
  the change lock, so it must not hold a lock that the prepare handlers wait for, nor one that a holder of the
  change lock can wait for: the environment is changed by Qore code (`setenv()`, `unsetenv()`), which runs with no
  such lock held, and by modules, which must keep to the same rule. In particular, a change must not be made in code
  that runs with the lock of the dynamic linker held (static initializers and destructors of a library that is being
  loaded or unloaded), since a holder of the change lock can wait for that lock.
- How this is enforced: the environment lock is only held inside `lib/SystemEnvironment.cpp`, around `getenv()`,
  `setenv()` and `unsetenv()` and the copies of the values, and by `AtomicEnvironmentSetter`, whose holders must only
  read and change the environment; everything else that reads the environment holds the change lock.
  `examples/test/qore/functions/fork_environment_lock_order.qtest` checks the c-ares channel creation with a
  stand-in for the lock of the dynamic linker (`dbg_fork_lock_cycle_arm()` in debug builds): a `pthread_atfork()`
  prepare handler registered after the library's handlers runs before them, as the dynamic linker takes its lock,
  and the channel creation waits for the stand-in in its hold, as c-ares waits in `dlclose()`. The debug hooks detect
  the cycle from the state of both threads (the forking thread, holding the stand-in, is about to wait for a lock
  that the channel creation holds) and make the channel creation fail without calling c-ares (on macOS, c-ares would
  then wait for the real lock of the dynamic linker), so the test fails instead of hanging, on every platform.

### Module locks

Modules register fork handlers for their process-wide locks with the exported `qore_register_fork_handler()`
(`include/qore/QoreForkHandler.h`, documented in the module guide) at a rank of `QoreForkRank`, in their
initialization function, and remove them in their delete function. The rank comes from what the lock's holders do:
the i18n, logger_bin and ml locks only protect containers (leaves); the holders of the sshutil registry lock check
for cancellation, which takes the thread list lock, and nothing is held when it is taken (450, between the thread
counters and the thread list); the linenoise lock is held while a thread waits for terminal input and while user
callbacks run, so it is only reset in the child, which takes it again as often as the forking thread held it
(counted per thread by `LinenoiseLockHelper`), since a callback can call `fork()`.

`pthread_atfork()` in each module would not keep the order: modules register after the library, so their prepare
handlers would run before all of the library's, and their handlers cannot be removed when a module is unloaded on
musl or macOS.

## Type retirement

The freeing of the retired declarations of deleted Programs (`design/derived-type-retirement.md`) keeps its process-wide
state under the locks of ranks 470, 900, 1020, 1030 and 1040 above, all acquired before `fork()`: a thread that enters
a quiescent wait, arms or releases an epoch hold, makes a tombstone, registers a generic cache entry, or creates a type
or a declaration (debug builds) at the moment of `fork()` held one, and the child's first use of it waited forever
(qore#7549: a `Counter::waitForZero()` in a child of `fork-thread-churn.qtest`). The epochs of the parent's other
threads leave the child with their entries in the thread list (`ThreadEntry::abandonAfterFork()`), and the epoch hold
of the work that the JIT's background compile thread was compiling is released by the JIT's child handler
(`QoreTypeEpochHold::abandonAfterFork()`), since that work is never finished in the child; the holds of the queued
work stay with the queue. `examples/test/qore/misc/fork-type-retirement-locks.qtest` holds each lock in another thread
across `fork()` (`dbg_fork_while_type_lock_held()`, debug builds) and forks while a background compile of a specialized
method is in progress.

## Per-object caches of generics

The lock of the cache of the concrete declarations of a generic hashdecl, the lock of the cache of the specialized IR
of a user variant and the lock of the extended type counts of an IR type profile belong to one object each, so a
handler per lock is impossible, and a child of a `fork()` made while another thread held one inherited it held
(qore#7554). They are the stripes of one lock array (`qore_cache_stripe_lock()`, 64 stripes, the one an object's address
selects), acquired like the other striped leaf lock arrays. Two objects can share a stripe, so a critical section
touches only the cache itself and takes no other stripe: a generic hashdecl's loops that call its concrete
declarations (`setNamespace()`, `namespaceDeleted()`) do not take their locks, as a concrete declaration holds no cache.
The process-wide name tables of call frames (`function_call_names`, `native_call_names`), the table of the inlined call
sites of the IR interpreter (`ir_inline_sites`) and the lock of the member additions of classes (`class_member_add`)
have handlers of their own. `examples/test/qore/misc/fork-leaf-locks.qtest` holds each of them, and each stripe, in
another thread across `fork()`.

## Children that exit without exit-time handlers

A child created with `fork()` never calls `exit()` (qore#9941). `exit()` takes the lock of the C library's list of
`atexit()` handlers (`__exit_funcs_lock` in glibc, the same in macOS), which a thread of the parent can hold when the
process is copied: `__cxa_atexit()` takes it for each function-local static object and each library that is loaded.
The lock is private to the C library, so no fork handler can take it before `fork()` or initialize it again in the
child, and a child that calls `exit()` then waits forever.

The handlers and destructors that `exit()` runs are not safe in a child either. Third-party libraries have exit-time
code that assumes the process that loaded them: libnode's libuv joins its thread-pool threads (a hang in the child) and Node's static `SigintWatchdogHelper`
destroys a Mach semaphore that a macOS child does not have (an abort); nats.c's `natsLib_Destructor()` takes a lock
that a parent thread can hold; the Oracle Instant Client frees OpenSSL state under such locks. Modules once had to
request this end for their children with `qore_fork_child_exit_quickly()` (`include/qore/QoreForkHandler.h`); the call
is left without effect for the modules that make it.

- **The test:** `qore_fork_child_exits_quickly()` is true if the fork generation (`qore_fork_generation`, incremented
  first in the child handler of the registry) is not 0, so in every child and in the children of a child. It takes no
  lock and allocates nothing. `exec()` replaces the process memory, so the program that it starts is no child.
- **The streams:** `qore_flush_streams_at_exit()` writes the buffers. glibc initializes the lock of every stream again
  in the child, so `fflush(nullptr)` cannot wait there. musl and macOS do not: only `stdout` and `stderr` are
  written, each after `ftrylockfile()`, and one that is lost (see "The standard streams") is left out. Streams that a
  library opened itself are not written there.
- **The exits:** `qore_fork_child_quick_exit(rc)` flushes the standard I/O streams and calls `_exit(rc)` in a child
  (or if the library cannot be destroyed safely, see its documentation), and returns otherwise.
  - `qore_main_intern()` calls it after `qore_cleanup()`, so programs, threads and module delete functions are torn
    down as in any process (an uncaught exception gives exit status 3 there).
  - `qore_exit_process()` (`exit()`, `GetOpt` errors) calls it where it called `exit(rc)`: in a single-threaded
    process, after stopping the signal thread, the JIT background compiler, the external thread reaper and the
    condition waker. No program is torn down there in any process. With other threads running (or from the signal
    thread, for a `SIGTERM` without a handler), it already ends with `_Exit(rc)`, without flushing.
  - The executables that `qcc` compiles call it after `qore_cleanup()` too: the runtime entry points of their
    generated `main()` (`qore_aot_run_v4()` in `QoreAOTRuntime.cpp`; the older entry points only refuse their
    executables, see design/aot-object-files-and-module-artifacts.md "AOT Module Runtime Identity") and the
    `main()` that `qcc` writes for executables linked from script objects (`qcc-main.cpp`).
  - Embedding programs that return from `main()` call it themselves after `qore_cleanup()`.
- **What is skipped:** every `atexit()` handler and C++ static destructor, of every library and module, including the
  library's own (`qore_jit_shutdown_at_exit()` is not needed: the background compiler is stopped before, and
  `QoreJIT::instance()` does not register it in a child, as `atexit()` could wait there, see below).
  So a leak checker or a coverage tool that reports at exit says nothing about a child. ThreadSanitizer sets the exit
  status in `_exit()` too.
- **What stays:** a child that loads a library or is the first to reach a function-local static object with a
  destructor (of the C++ library or of another library, for example) takes the lock of the `atexit()` handlers in
  `__cxa_atexit()`, and can wait there as before. No code of Qore can prevent this; see "What is not covered". The
  library's own function-local statics are `QoreNeverDestroyedLocal` objects, whose type has no destructor (a
  compile-time assertion), so that no compiler registers a handler at their first use: `qore_cleanup()` uses one
  (`url_parse_warning_record()`) that a child can be the first to reach. An empty destructor is not enough: whether it
  is registered depends on the compiler, its version and its options. `QoreNeverDestroyed`, whose destructor is empty
  and which can be constant-initialized, is for objects at namespace scope and static data members: they are
  initialized when the library is loaded, not at their first use. `examples/test/runner/test_teardown_statics.py`
  checks that no function has one.
  LLVM's `report_fatal_error()` calls `exit(1)` itself: a child in which LLVM finds an error that it cannot handle runs
  the exit-time handlers.

Tests: `examples/test/module-cpp-api/fork-exit/fork-exit.qtest` with the `forkexita` (an `atexit()` handler that
blocks forever in a child) and `forkexitb` (a static destructor that aborts in a child) test modules. The exit-time
code writes a marker to a pipe before it blocks or aborts, so the scenario sees whether it ran without waiting for
time: it must not run in a child, whether or not the module calls `qore_fork_child_exit_quickly()`, and must run in the
parent. The scenario also runs compiled with `qcc` as an AOT executable, and `ForkExitEntryLib.qr` and
`ForkExitEntry.qr` are linked into one executable from script objects, whose children end their main program.

## The standard streams

`stdout` and `stderr` of the C library have a lock each. The library takes it with `QoreStdStreamLocker`
(`lib/QoreForkHandlers.cpp`) for all output that is not named under "What is not covered": the print functions and the
reports of exceptions (`qore_stdio_write()`), warnings, error messages and diagnostic lines, among them the traces of
native compilation (`qore_stderr_write()`, `qore_stderr_vprintf()`), and the flushes of `flush()` and
`File::redirect()` (`qore_stdio_flush()`). A thread can hold such a lock for any time, as it waits for the reader of a
full pipe with it held.

**Nothing happens before `fork()`.** The locks are not taken: `fork()` would wait for the reader of the pipe. They are
not tried and kept either: `fflush(nullptr)` holds the C library's lock of the list of its streams while it waits for the
lock of a stream, and the `fork()` of glibc and of musl takes the lock of the list after the prepare handlers, so the two
threads would wait for each other. A lock that is tried and released at once says nothing about the moment of the copy.

**The child handler** (rank 1925, `std_streams`) runs while the child has one thread, before the handlers of all locks
whose holders print, so that these can print:

| C library | The lock in the child | How the child sees that a thread was using the stream | What it does |
|---|---|---|---|
| musl | inherited; the owner is a thread ID | `ftrylockfile()` fails | the stream is *lost* |
| macOS | inherited | `ftrylockfile()` fails | the stream is *lost* |
| glibc | created again by `fork()` before the child handlers run | the count of `QoreStdStreamLocker` is not 0 | `__fpurge()` empties the buffer; the stream is used as before |

- **glibc:** a free lock proves nothing, as it is always free. The holder can be in `fflush()` with text of the buffer
  that it has not written completely; the buffer of the child has the same text, and the child would write it a second
  time. The library therefore counts, with the lock held, how often `QoreStdStreamLocker` holds it; the count is stored
  before the stream is changed, so a copy of the process that has the change has the count too.
- **A lost stream** is not used any more: each call for it, `fileno()` as well in musl and macOS, waits for the lock.
  The text is written directly to the descriptor (1 or 2, which `File::redirect()` keeps, as it uses `dup2()`), with a
  recursive lock of the library held in place of the stream's, so that the texts of the threads of the child stay whole.
  `flush()` has nothing to write then. The text in the buffer is the parent's, and is never written by the child. The
  stream stays lost for the life of the process and in the processes that it creates with `fork()`, whose child handler
  creates the library's lock again; a program that is started with `exec()` has new streams.
- **`fork()` must not be called with a `QoreStdStreamLocker`** (debug builds assert it). No code of the library does:
  the text is made before the lock is taken, and no Qore code runs with it held.
- **Text in the buffer of a stream that no thread uses** is copied, and both processes write it, as after any `fork()`.
  The library leaves no text in the buffers; only other code that uses stdio does.

Tests: `examples/test/module-cpp-api/fork-exit/fork-streams.qtest`. The behavior on macOS follows from the
documentation of its functions and has not been observed there.

## One-time initialization

A function-local static is initialized under a guard of the C++ runtime (and `std::call_once()` under its once
flag). A child created with `fork()` while another thread was initializing it waits for the guard forever on musl
and macOS, and with libstdc++'s static guards also on glibc. The fork handlers make the window wide for every static
that reads the environment: the environment lock is held exclusively while the process is copied, so a thread that
starts such an initialization then blocks inside the guard.

A `QoreNeverDestroyedLocal` always has such a guard, as its constructor is not `constexpr`, so a child can wait for it
as for any other. An object at namespace scope is a `QoreNeverDestroyed`, which is constant-initialized if its type
allows it. The object of this kind that every child uses when it ends is created when the library is loaded
(`url_parse_warning_record()`).

- Settings read from the environment are `constinit` objects without a guard: `QoreEnvFlag` (whether a variable is
  set) and `QoreLazyValue<T>` (a value computed from the environment), both in `QoreLibIntern.h`. Threads that read
  one for the first time at the same time can all compute it; they all return the value that the first of them
  stored. `constinit` makes the compiler reject one that would need a guard.
- One-time initializations of libraries (c-ares, the layered TLS BIO method, the QUIC TLS backend) and the JIT
  object run in `qore_init()`, before any other thread exists: `qore_network_init_once()`, `QoreJIT::init()`.
- The JIT initializes LLVM under its compile lock instead of a once flag.
- Nothing on the path of a call is a function-local static that needs a guard: the names of frames without a name
  (`qore_rt_closure_call_name`, `qore_rt_unknown_call_name`, `ir_closure_call_name`, `no_call_name`), the empty list of
  body locals (`qore_rt_no_body_locals`) and the node types of the library's own nodes are objects at namespace scope
  (or static data members), initialized when the library is loaded; those that code run at the end of the process can
  use are `QoreNeverDestroyed`.  The sets of parse options that a check compares with are plain local constants: two
  operations on a constant cost no more than the test of a guard.  A static that a call reaches is initialized by the
  first thread that gets there, which can be any thread of the parent at the moment of a `fork()`, and a child makes a
  call at once.  A function-local static stays right where only a thread that is not copied reaches it, and where its
  first use is before any other thread exists.

State that belongs to one process and is told apart when it is used, not in a fork handler, records a
`QoreProcessIdentity`: the process ID with the fork generation. The ID alone is not enough, as a child in a PID
namespace of its own can have the ID of its parent. The process-end callbacks, the network leases of a sandbox
manager and the builder of a `LazySharedValue` or of a key of a `LazySharedMap` use it.

Results that are made once for one object are too many to register each lock (`QoreRetryableOnce.h`):

- `QoreRetryableOnce` (the lowering of a function or of top-level code to IR, the modules that a builtin hashdecl
  names) records in its state the generation of the process whose thread runs the action
  (`qore_fork_get_generation()`). A claim of another generation is one of a thread that does not exist in this
  process, and the next call takes it over and runs the action again. The calls that wait use one lock and condition
  for all flags, which are registered (`retryable_once`).
- `QoreForkSafeMutex` is created again by the first thread of a child that takes it. `wasAbandoned()` then says whether
  a thread of the parent held it.
- Both need an action that makes its result apart and stores it at the end. The IR of a function is stored before its
  flags and its tier, so a child that finds an IR body publishes them again
  (`UserVariantBase::completeIRPublication()`): without the tier, a function without statements would not run.
- The names that an AOT module has resolved while it builds the contexts of its functions
  (`QoreAOTLazyFunctionIR::Resolution`) change in many steps, so a child whose parent was building one starts with none
  and never touches the old ones again.
- The analysis of an IR function for the interpreter changes the function in many steps, so `fork()` waits for the
  analyses that are running instead (`ir_analysis`, rank 90). This cannot be done for the contexts of AOT functions:
  their thread waits for the runtime namespace lock and for a parse of the Program, which can take any time.
- A cache of one object whose lock is held only while the cache is read or changed uses a stripe of
  `qore_cache_stripe_lock()`.

The locks that a thread can take while it prepares a function, a closure or top-level code for its first run:

| Lock | What it protects | In a child |
|---|---|---|
| `ir_lower_once`, `toplevel_ir_once` | the lowering to IR | claim taken over |
| `builtin_module_names_once` | the modules that a builtin hashdecl names | claim taken over |
| `aot_debug_ir_mutex`, `aot_lazy_closure_ir_mutex`, `aot_lazy_function_ir_mutex`, `toplevel_aot_debug_ir_mutex` | the IR and the context that are made from AOT data | created again |
| `QoreAOTDebugMetadata::reader_mutex` | the reader of the retained metadata of an AOT module | created again |
| `QoreAOTDecodedMetadata::section_mutex` | the decompressed sections of the metadata | created again |
| `QoreAOTContext::global_resolution_mutex` | the global variables of a context | created again |
| `QoreAOTLazyFunctionIR::resolution_mutex` | the names resolved for the contexts of a module | created again, with new data |
| `QoreComplexReferenceTypeInfo::ref_lock` | the hard reference type of a reference type | created again |
| `typed_hash_decl_private::path_lock` | the path of a concrete generic hashdecl | created again |
| `typed_hash_decl_private::code_init_members_lock` | the making of the list of a hashdecl's members whose initializers are code; taken when a hash is created | created again |
| `ParseObjectMethodReferenceNode::lck` | the method that a method reference found | created again |
| `interpreter_analysis_mutex` | the analysis for the IR interpreter | `fork()` waits (`ir_analysis`) |
| the path caches of `QoreAOTContext`, `QoreAOTMethodDispatchCache`, the specialized IR of a variant, the type counts of a profile, `QoreCompletionAnalysis`, the paths of types, the statements that top-level code has run | caches of one object | stripe locks |
| the locks of a Program, its thread counts and the runtime lock of its namespaces | the Program and its declarations | initialized again (`qore_program_private::fixupAfterFork()`) |
| the process-wide locks of `lib/Function.cpp`, `lib/QoreJIT.cpp`, `lib/QoreAOTRuntime.cpp` and the type registries | tables and caches | fork handlers (table above) |

## What the child repairs

Besides the locks:

- **Scan completion waits**: the process-wide scan wait mutex and its condition variable (`scan_done_wait()` in
  `lib/RSet.cpp`, rank 1000, `"scan_done_wait"`) are registered before threads start and recreated in the child.
  Registration has no function-local static initialization guard, and the state stays alive during process exit.
  Without it, a child created while a scan of another thread waited on the condition inherited that thread's waiter,
  and glibc's broadcast waits until the waiters of the group it closes have left, so the child's second wake-up of a
  waiting scan waited forever; a child created while another thread held the mutex waited forever for it.  A copied
  object whose r-section a vanished parent thread holds is handled as in "Objects locked by vanished threads" below.
  `examples/test/qore/misc/fork-scan-done-wait.qtest` forks while a scan waits on the condition
  (`dbg_wait_scan_done_waiters()`, debug builds) and while another thread holds the mutex.
- **Hazard waits**: the mutex and condition variable that a scan waits on until a lock-free release that another
  thread published in its hazard slot has finished (`hazard_wait()` in `lib/RSet.cpp`, rank 1000, `"hazard_wait"`)
  are registered and recreated in the same way, for the same reasons: a child created while a scan waited on the
  condition inherited the waiter, and its later broadcasts could wait forever; one created while another thread held
  the mutex waited forever for it.
- **The collector's per-thread state**: the child handlers of these locks (`CollectorForkStdMutex` in
  `lib/RSet.cpp`) also drop what the collector recorded for the threads that do not exist in the child, read up to
  the highest TID that registered a hazard slot.  `"hazard_wait"` clears their hazard slots: a release that one of
  them had published never ends, so a scan of the child that commits a set with the object waited forever for it, and
  a thread of the child that got the TID failed an assertion when it registered its slot (the reference that the
  release did not drop stays counted in the copy of the object, so a set with it is not collected in the child).
  `"scan_done_wait"` resets their scan slots (the scan, the wait for a release, the scan waited for) and the waiter
  counts of all slots: a thread of the child that got the TID of a thread whose scan waited for a release failed an
  assertion when its own scan completed (in a release build, the scans colliding with its scans started over at
  once instead of waiting for them), and one that got the TID of a thread in a scan restored that scan as running
  when its own completed.  The forking thread keeps its own slots: it does not wait in a scan or sit between a
  publication and its clear while it calls `fork()`.  `"scan_waits"` drops their records from the registry of scan
  waits (`qore_scan_wait_snapshot()`).  `examples/test/qore/misc/fork-collector-thread-state.qtest` forks while a scan
  waits for a held lock-free release (`dbg_hold_fast_release()`, `dbg_wait_hazard_waiters()`), while a scan waits for
  another one, and while a scan waits for a release (`dbg_wait_scan_release_waiting()`), checks the state in the child
  (`dbg_collector_thread_state()`), and checks that a foreign thread of the child does not get the TID of one of those
  threads (`dbg_run_in_foreign_thread()` would reuse the last TID given out; see "Thread list").
- **Thread list**: only the forking thread's entry is kept; the entries of the other threads are freed (their
  thread data is not, since Programs can still refer to it), with their cancellation state, wait registrations
  and wakeup descriptors.  If the forking thread has an active wakeup registration, its channel is replaced by one of
  the child's own (see "Wakeup descriptor" in `design/cooperative-cancellation.md`).  The TIDs of the other
  threads are never given out again in the child, nor in the children it creates
  (`QoreThreadList::vanished()`, `qore_tid_vanished()`): the copies of objects can record them as the holders of
  locks (an r-section, a write lock, a scan lock), and a thread of the child with such a TID took such a lock as its
  own (a scan entered an object as if it held its r-section, and a dereference then waited for itself).  So a TID
  recorded as a holder that is vanished always names a thread that does not exist, which the collector checks where it
  finds a lock held (below).  A TID that was free at `fork()` is given out as before; the child loses only the TIDs of
  the threads that were running.
- **Objects locked by vanished threads** (qore#8345): a copied object whose r-section or write lock a vanished thread
  held at `fork()` keeps it held for ever.  A scan of the child that collided with it waited for ever for a release
  that never comes (a dereference or a write lock), or, when the holder was a scan whose slot the child resets, found
  that scan complete and retried at each collision at 100% CPU.  The checks are made only where the lock is found held,
  never on the path of an uncontended lock:
  - `qore_rsection_priv::setConflictIntern()` records a holder that is vanished (`RNotifier::owner_vanished`, out of
    line in `setVanishedConflictIntern()`) instead of registering a notification or recording its scan, and the scan
    fails after rolling back its pass (`RSetHelper::failed()`, `ScanOutcome::Failed`): it commits nothing, waits for
    nothing and does not retry.  The graph is not collectable in the child: the root's set stays untrusted, as the
    callers that change edges mark it (`RObject::edgesAdded()`), and a dereference whose scan failed
    (`qore_object_private::customDeref()`, `ClosureVarValue::deref()`) decides nothing instead of scanning again.
  - `qore_rsection_priv::upgradeReadToRSection()` returns false instead of waiting when a vanished thread holds the
    r-section, and the lockers of the dereferences (`QoreSafeRSectionReadLocker`, `QoreRSectionLocker`) do not take
    the read lock when a vanished thread holds the write lock (`RSectionLock::writeLockedByVanishedThread()`, checked
    only when the write lock is held); a dereference then decides nothing (the object is kept), `RObject::deferScanToPinnedMember()` defers
    nothing, and `RObject::hasInValidSet()` reports no valid set, so its caller scans, and that scan fails.
  - `RSet::canDelete()` keeps a set with a member whose r-section or write lock a vanished thread holds
    (`RSectionLock::heldByVanishedThread()`), checked for each member as its counts are compared: deleting it would
    wait for the locks of that member for ever, and that thread could have been changing the set.  In a process
    without vanished TIDs, every check is one load of a flag that the child handler sets (`qore_tids_vanished`).

  `examples/test/qore/misc/fork-vanished-rsection.qtest` forks while a scan holds an r-section (`dbg_hold_scan()`),
  while a thread holds a write lock (`dbg_hold_object_lock()`) and while a dereference holds an r-section
  (`dbg_hold_deref_rsection()`, debug builds), and checks in the child that scans colliding with them fail after one
  pass (`dbg_rset_scan()` reports `failed`), that releasing the graph decides nothing and collects nothing, that a
  foreign thread does not get the holder's TID, and that the child's own cycles are collected; a TID that was free at
  `fork()` is given out in the child.

- **Counts of vanished threads** (qore#8349): the copy of an object also keeps what vanished threads counted in its
  locks: the scans that held its r-section in shared mode (`rs_shared`, each with a read lock), the threads waiting
  for its r-section (`rsection_waiting`) with their waits on `rsection_cond` and the notifications they registered
  (`list`), and, under `RObject::rlck`, the scans waiting for its scan lock (`rwaiting`), the dereferences waiting for
  dereferences or invalidations (`ref_waiting`, `rref_waiting`) with their waits on `rcond`, and the invalidations in
  progress (`rref_wait`).  An exclusive scan, a dereference deciding the object's fate and a write to the object waited
  for ever for the shared holds; a waiter made the child refuse every scan of the object in shared mode; and a
  broadcast to a condition with vanished waiters, or its destruction, can wait for them for ever (glibc).
  - The child handler of the thread list starts a new generation (`qore_fork_vanished_generation`; unlike the registry's
    `qore_fork_generation`, it is read inline and advances only at a `fork()` that leaves threads behind) when a thread
    other than the forking thread existed, the signal thread included.  `qore_rsection_priv` and `RObject` record the
    generation in which a thread of the process last counted itself in the lock (`fork_gen`, in existing padding, so
    that neither grows: static assertions in `lib/RSection.cpp` (all but MSVC builds) and `lib/RSet.cpp` (64-bit builds)
    check it), and a thread makes that stamp current before it counts itself.  So a stamp from an earlier generation
    means that everything counted was counted by a vanished thread, and the first thread of the child to count itself,
    to wait or to wake the waiters drops it (`qore_rsection_priv::repairForkIntern()`, `RObject::repairForkIntern()`):
    the shared holds and their read locks (shared scans only read the graph), the waiter counts, the notifications
    (without touching them: they are on the vanished threads' stacks) and the invalidations; a condition with vanished
    waiters is initialized again instead of being broadcast to.  The forking thread is in none of these counts, as it is
    not in a scan while it calls `fork()` (asserted in `scan_slots_fork_child()`).  A new lock has no counts, so its
    stamp starts at the current generation: the locks of objects created in a child are never repaired.
  - The checks are made where a thread counts itself or waits, and where the waiters are woken; in a process that has
    forked, `qore_var_rwlock_priv::tryReadFast()` also checks `qore_fork_vanished_generation` (one load of the global
    when never forked) and falls back under `l` once on a stale lock, so that what vanished threads counted is dropped
    before any live child reader is counted (qore#10067, and "Holds and waiters of read-write locks" below); only the
    shared acquisition of an r-section, made for each object that a scan in shared mode enters, and a deferred scan of an
    object in a set (`RObject::checkDeferScan()`) otherwise check on a path without contention (a load of the global and
    one of the stamp).  Every locking and unlocking call that takes `l` repairs a stale lock first
    (`qore_var_rwlock_priv::checkForkIntern()`), and the destructors of both repair a lock with a stale
    stamp in a process that has forked (one load of the global otherwise): an object in no recursive set can be deleted
    with a scan waiting for its scan lock without anything else waking or counting there (`RObject`), and a deletion,
    which takes the write lock, repairs an r-section only while a holder is counted, whereas a waiter that the last
    holder's release woke just before `fork()` is still counted, in `rsection_waiting` and in the condition's own count
    until it has run (`qore_rsection_priv`; this window is inside glibc's wait, and no test can reach it).
  - The scan lock (`RObject::rscan`) of a vanished scan is recognized by its TID (`qore_tid_vanished()`) where a scan
    finds it held, and taken over; the vanished scan's exclusive r-sections still make the scan fail, as above.
  - The stamp of an r-section has 16 bits, which fit in the padding after its base class: after 65536 nested generations
    of `fork()` a stale stamp can be taken as current again, and the counts are then not dropped (accepted).

  `examples/test/qore/misc/fork-vanished-shared-rsection.qtest` forks while a scan holds an r-section in shared mode and
  the scan lock of its root (`dbg_hold_scan()` with `dbg_rset_scan()` in shared mode), while a scan and while a
  dereference wait for that r-section and a scan waits for a notification of its release
  (`dbg_wait_rsection_waiters()`), while a scan waits for a scan lock, while a dereference waits for the dereferences in
  progress (`dbg_wait_object_waiters()`), while a set invalidation is in progress (`dbg_hold_invalidation()`, with a
  real reference from `dbg_object_real_ref()`) and a release of the last real reference waits for it, and while a scan
  waits for the r-section of a closure-bound variable (`dbg_closure_var_handle()`), and checks in the child that scans,
  writes, the release of the last real reference and the collection of the cycle are made, that the counts are dropped
  (`dbg_rsection_state()`), that the notifications of vanished threads are dropped without being signalled
  (`dbg_get_notifications_done()`), and that an object in no cycle and a closure-bound variable are deleted; it also
  checks that the objects that a child creates are not repaired (`dbg_get_fork_repair_count()`), and that a lock
  counted in a child's generation is repaired in the child of that child.  `fork-vanished-rsection.qtest` checks that a
  scan started at the root of a vanished exclusive scan takes over its scan lock and fails.

  Still not handled, as other per-object state of vanished threads in the copies of objects (none of it is reached
  without contention on the object):
  - an object's r-section or write lock held exclusively by a vanished thread: handled as in "Objects locked by
    vanished threads" above, and the graph is not collectable;
  - dereferences in progress (`ref_inprogress`) of vanished threads: a dereference that deletes the object waits for
    ever (the forking thread can be in a dereference of the object, so the count cannot be dropped as a whole, and
    stamping it would cost every dereference in the locking path);
  - `RObject::rlck` or the lock's mutex (`qore_var_rwlock_priv::l`) held by a vanished thread (each for a few
    instructions): anything that takes it waits for ever, as a plain mutex records no holder;
  - the lock bit of `RObject::region_word` set by a vanished thread (held for a few instructions): any change of the
    object's edges spins for ever;
  - a lock held by a signal handler when a `fork()` that did not stop the signal thread was made (one made by native
    code; Qore's `fork()` stops it): the signal thread has TID 0, which the child's signal thread gets again, so the
    holder is not recognized as vanished (its counts are dropped, as above);
  - a write lock of a vanished thread on an lvalue: any other read or write of the object or variable waits for ever,
    as that thread can have left the value half changed.

  The counts that only change what scans do (`scan_awaiting`, `private_scan_tries`, `collect_pending`) make the child
  advance generations, rescan or take the locking path more often than needed, and nothing else.
- **Locks of Qore code** (`Mutex`, `RWLock`, `Gate`, the gates of synchronized code; #9941): what such a lock
  protects can be half changed, so a lock that a vanished thread held is not given up in the child, but a thread that
  would wait for it gets `LOCK-ERROR` at once, with or without a timeout (`VLock::raiseVanished()`).  Only the paths that
  wait look for it (the three `VLock::waitOn()`); taking and releasing a free lock only looks whether the current
  thread is the signal thread (see below).  The holder is known by its
  `VLock`, which stays readable in the child as the data of vanished threads is never deleted: a `VLock` records the
  fork generation of its process, and that of the thread that called `fork()` is carried into the child
  (`VLock::renewAfterFork()`), so its locks stay its own.  The generation also tells the signal threads of two processes
  apart, which both have TID 0.  A vanished reader of an `RWLock` keeps out writers, and shares the lock with readers.
  The threads that waited for a lock, or on a condition with it, are dropped before a thread of the child is counted or
  chosen to be woken (`qore_smart_lock_ops`, `qore_rwlock_intern_ops`), as a wake-up for one of them would be lost.
  Deleting such a lock is not an error in the child (`AbstractSmartLock::destructor()`), and a module that gives each
  process a lock of its own can leave the parent's lock alone.  A `Queue` drops the threads that waited for it in the
  same way (`qore_queue_private::waiting_generation`).

  The object's own mutex (`AbstractSmartLock::asl_lock`, `qore_queue_private::l`), which a thread holds for a few
  instructions, records no holder.  Every use of such an object therefore goes through a guard
  (`qore_smart_lock_guard`, `qore_queue_private::Locker`) that first compares the object's generation with that of the
  process: one comparison, and in a child created with `fork()` the first use of the object makes it one of this process
  (`qore_smart_lock_ops::renew()`, `qore_queue_private::renew()`), under the renew lock (rank 1615) and before any
  thread of the child can hold the object's mutex.  If the mutex can be locked then, no thread was inside, and only the
  waiting threads are dropped.  Otherwise a thread that does not exist here was inside, and holds it for ever:

  - The mutex is made new, and what that thread can have left half changed is given up without being read: the maps of
    waiting threads and readers are constructed again in place, and their old memory stays allocated.
  - A holder of the lock that is another thread than the one inside stays: the thread inside does not change it.  So the
    forking thread keeps its lock, and the lock of a third thread is refused as above.  A lock that nobody held is free.
  - The number of readers of an `RWLock` is known, but not who they are.  If there are any, also if the forking thread
    is one of them, the lock is held for good by a holder that no thread is (`VLock::unknownHolder()`): each use raises
    `LOCK-ERROR`, the `try` methods fail, and neither the end of a thread nor the deletion is an error.  The thread's own
    list of locks still names the lock then, also after the deletion; the cleanup at the end of the thread takes it out
    (`RWLock::cleanupImpl()`).
  - A `Queue` has lost its values, its error and its hooks: every use raises `QUEUE-ERROR`, and `Queue::clearError()`
    makes it an empty queue that can be used.  Its memory stays allocated.

  A `Channel` (`QoreChannel::lck`) is treated as a `Queue`, with the guard `QoreChannel::Locker` and
  `QoreChannel::renew()`.  Without a thread inside, the buffered values, the closed state and the hook stay, and:

  - The value in the slot of an unbuffered channel is that of a sender that does not exist in the child, so the slot is
    empty there; the value is released with the channel, as its destructor can run any code.
  - The waiters that calls of `channel_select()` registered are dropped without being touched, as a vanished thread can
    hold a waiter's own lock.  A call can itself run code that calls `fork()`: the check of a value for a registered
    channel, and the end of the call, release values, whose destructors run.  Such a call registers a new waiter in the
    child before it waits again.

  For the same reason `QoreChannel::runCheckLocked()` and the wait of a `Queue` for room call `enter()` before they take
  the lock again after the check.

  With a thread inside, the channel has no `clearError()` that would open it again: it stays closed, with an error
  (`CHANNEL-ERROR`), and its old memory stays allocated.  `isClosed()` is true, `trySend()` and `tryRecv()` give nothing,
  `close()` and the deletion raise nothing, and a `channel_select()` skips its cases.

  The accounting of the data of streamed responses and messages (`HttpStreamConsumeHook`, `HttpStreamAdvanceBudget`,
  `QueueItemConsumeHook`, `Http1RecvBackpressure`), which such a channel or queue calls when a value is taken, is that
  of the parent's connection, which the parent goes on reading.  Each of these objects notes the fork generation in
  which it was made, and in another process its functions return before they take its mutex
  (`HttpStreamAccountingProcess`), and so before the session is credited with its own lock
  (`Http2Session::creditConsumedStreamData()`, `QuicSession::creditConsumedStreamData()`).  A stream of the child that
  delivers to an inherited queue gets a hook of the child (`qore_queue_private::getItemConsumeHook()`).  The budget of
  the WebSocket messages in progress is kept by the session: an inherited server session makes a new one for the first
  new WebSocket stream of the child, as the old one grants nothing there.  The streams that were in progress at the
  `fork()` get no credit in the child.
  `examples/test/qore/classes/Socket/fork-inherited-websocket.qtest` opens such streams on inherited sessions.

  The generation is written last, so that another thread of the child that finds it current uses a finished object.
  `examples/test/qore/threads/lock-internal-fork.qtest` forks while another thread is inside each kind of object, with
  and without a change in progress (`dbg_call_while_internal_lock_held()`, debug builds).
  `examples/test/qore/threads/channel-fork.qtest` uses inherited channels and a streamed response in a child, whose
  other threads wait at the fork.
- **Condition variables** (`QoreCondition`): the copy of a condition variable that threads waited on counts them, and a
  wake-up in the child could be given to one of them (or its destruction could wait for them); it is initialized again
  at its first use in the child.
- **Holds and waiters of read-write locks** (qore#10067, qore#10075): the copy of a `qore_var_rwlock_priv` keeps the
  read locks of vanished threads (`readers`) and counts the threads that waited for it (`write_waiting`,
  `read_waiting`), which also stay counted in its conditions: the destruction of the lock, and a signal or broadcast to
  one of them, can wait for those threads for ever (glibc).  A writer that waited for the reader of a global variable
  when another thread called `fork()` made the child wait for ever when it deleted the Program.  The lock has the
  generation stamp described above (in existing padding), and the first call that takes `l` in the child, or the
  destructor, drops what the stale stamp covers (`checkForkIntern()`, `repairForkIntern()`).  The waiters are always
  dropped, and their conditions initialized again: the forking thread waits for no lock.  What happens to the holds
  depends on what the lock is for (`QoreRWLockKind`), that is, on whether the forking thread can be one of the holders:

  | Kind | Used for | Read locks | Write lock of a vanished thread |
  |---|---|---|---|
  | `Lvalue` | objects, closure-bound, global and static class variables: no thread calls `fork()` with a read lock held, but it can hold the write lock | dropped | kept |
  | `Public` | `QoreRWLock`: the forking thread can hold it either way | kept | kept |
  | `Internal` | recursive sets (`RSet::rwl`): no thread calls `fork()` with it held | dropped | kept; the owner of the lock asks for it (`writeLockedByVanishedThread()`) |
  | `InternalStriped` | `TreeMapData::rwl`: as `Internal`, and the data is only changed with a stripe lock held as well | dropped | released |

  - A write lock that is kept is never released: only the owner of the lock knows whether its data is consistent.
  - **Recursive sets**: a set whose lock a vanished thread held for writing can be half changed.  It is left as it is:
    nothing invalidates it, removes a member from it or collects with it (`RSet::lockedByVanishedThread()`), so its
    objects stay allocated as those of an object that a vanished thread locked; every other graph is collected.
  - **TreeMap**: a change of the map is made with a stripe of `qore_cache_stripe_lock()` held in addition to the write
    lock.  `fork()` waits for it, so the map is always consistent in the child and the write lock of a vanished thread
    is only released.  `TreeMap::get()` assigns its reference argument after it has released the lock, as the
    assignment can run code that uses the map or calls `fork()`.

  `examples/test/qore/misc/fork-vanished-waiters.qtest` checks each kind with each hold and waiter,
  `fork-vanished-plain-reader.qtest` and `fork-vanished-var-reader.qtest` the read locks of lvalues.
- **Thread counters**: `thread_counter` and `tp_thread_counter` keep only the forking thread's share
  (`qore_thread_counter_share`, `qore_tp_thread_counter_share`: its own run, and the ThreadPool task it runs), so
  that the end of the child's Programs and `qore_cleanup()` do not wait for threads that do not exist.
- **OS threads of sandboxes**: the counts (`QoreOsThreadTable`) start from zero, as no reaper joins the threads of the
  parent in the child, and a start would wait for ever for one that had ended there; a count that was made in another
  process is not given back (`QoreOsThreadCharge::generation`).
- **The caches that library classes keep in each Program** (`setProgramCacheValue()`): `fork()` waits for the threads
  that read or change one, as a change has several steps.
- **Policies of sandboxes**: the locks that serialize the changes of the rules and of the isolation domain are
  `QoreForkSafeMutex` (see "One-time initialization"): a change stores its result last.
- **Programs**: each Program's locks are initialized again (also its parse options mutex and its root namespace's
  `QoreRuntimeNamespaceLock`, preserving a recursive write lock held by the forking thread, along with
  `staticSystemNamespace`'s lock), its thread counts keep only
  the forking thread, and parse ownership held by another thread is released; the count of the calls in progress into
  its debug program keeps only those of the forking thread (`QoreForkCountedHold`), and the count of the copies in
  progress of its external data only the forking thread's copies (`ExtDataCopyFrame`, `getOwnExtDataCopies()`).  The
  locks of the Program data of every thread (the forking thread's, and those of the
  other threads that have data in a Program or are registered with a Program family) are initialized again. The
  records that other threads change at run time are changed under the stripe locks that `fork()` waits for, so the
  child gets them consistent, although the owners' locks are only initialized again: the containers that record a
  Program's threads (the thread counts, the threads admitted during a commit, the deferred releases, the threads' data
  in the Program and the thread-local data registry of a family); the records of a thread's Program data (its Programs
  and its thread-local data in each family); the records of a Program that change at run time and at module load (its
  feature lists; its defines and the expressions parsed at run time; its interned strings and locations and its local
  variables, which lazily loaded AOT code adds, where the locations have no lock of their own: the stripe lock alone
  protects them, so that a lookup that adds one takes a single lock; the list of its user variants; its IR and plugin
  fallback records; its external data and saved objects; the statement IDs and the debug blocks that the debugger
  adds); its breakpoints and their statements and thread IDs; the records of its thread events (`ProgramThreadHub`:
  the background threads with their names and cancel requests, and the subscriptions, where the child drops the
  entries of the other threads and counts the interest in `ACTIVITY` events anew from the subscriptions;
  `thread-hub-fork.qtest`; the queue of a subscription is the user's object with a lock of its own, for which the rule
  for queue objects applies, see "What is not covered").  A record and the references that go with it are one change
  (a thread's entry into a Program and its references to the Program and to the thread's data, a breakpoint and the
  Program's reference to it, a saved object and its reference), and a record leaves its container before what it
  refers to is deleted or released (the data of a thread in a Program being cleared, which runs destructors; the
  breakpoints of a Program; the value of a define), so that neither the child nor another thread finds a record
  without its reference or one that refers to deleted data.  The entry of a thread in a Program being cleared stays,
  without data, while its data is deleted, and leaves the Program right before the references that it records are
  released; the clearing thread gets new data if it enters the Program again while destructors run.
- **Debug programs**: every debug program is registered (with the Program registry's lock) and made consistent once,
  also one attached to no Program: its lock is initialized again, its count of calls in progress keeps only the
  forking thread's, and its Programs are consistent (they and each Program's debug program are changed together
  under its stripe lock).  Both counts of calls into a debug program (the Program's and the debug program's) change
  only through `AutoQoreCounterDec`, which records the hold of the calling thread (`QoreForkCountedHold`, a list on the
  thread's stack, which allocates nothing) when it increments the count, not when it is created: a caller that
  increments it only once it has found a debug program (`getDebugProgram()`) is not counted before.
- **Signal manager**: after a `fork()` other than Qore's (which stops the signal thread before and restarts it
  after), the signal thread does not exist in the child; its state is cleared, and the next signal handler starts a
  new one. Qore's `fork()` in such a child stopped no signal thread, so it starts none either
  (`QoreSignalManager::postFork()`), but it holds back handler changes of other threads like any other
  (`QoreSignalManager::preFork()`). A block set by another thread's Qore `fork()` is lifted. The native code can have
  emptied the signal mask of the child (as Python's `os.fork()` with module `python`), so the thread that sets the
  handler first blocks the signals that the threads of the library have blocked
  (`QoreSignalManager::blockThreadSignals()`): without this, it takes the signal itself, whose default action ends the
  process. Signals that a module manages are left as they are, and if the signal thread cannot be started, the mask is
  put back. Threads that the child started before keep the mask that they inherited.
- **Condition waker, external thread reaper**: their threads do not exist in the child; they are started again
  when they are needed.
- **JIT**: the background compiler's thread does not exist in the child; it is forgotten (its work in progress is
  lost, and that function stays in the tier it is in) and started again with the next background compilation. If
  another thread held the compile lock, the LLVM objects can be inconsistent: the JIT compiles nothing in the child
  (the code runs in the IR tier), and its LLVM objects are not destroyed there.
- **AOT modules**: module initializations and shadow Program populations claimed by other threads are released, as
  if they had failed, so that they are run again instead of waited for (a failed pass leaves only pending entries,
  which the next pass fills); the per-module shadow build locks are initialized again. The lazy constant
  initialization lock is initialized again and held again as often as the forking thread held it; an initializer
  that another thread was running stays marked as running, so a read of its constant reports
  `AOT-PENDING-CONSTANT` instead of running it twice or waiting for it.
- **Async I/O**: the default controller of the parent is abandoned (its I/O threads and workers do not exist, and on
  Linux its descriptors are shared with the parent): it is neither stopped nor freed in the child, and a new default
  controller is created when it is first needed (outside the singleton lock, since its constructor reads the
  environment and creates descriptors). A reference to the parent's controller raises `ASYNC-IO-ERROR` in
  the child.

- **Sockets**: the open sockets of the parent are shared with the child (`qore_socket_private::isInheritedLocked()`
  compares the fork generation of the process that opened the descriptor).  A close in the child closes its
  descriptor only: no `shutdown()`, no TLS `close_notify` alert, no HTTP/2 GOAWAY or QUIC CONNECTION_CLOSE, and the
  file of a UNIX socket stays, as all of these would end the connection or listener of the parent.  The uses of the
  descriptor by the parent's threads (`QoreSharedDescriptor`) are never released in the child: a descriptor with
  such uses is replaced by an inert one, which closes the inherited one and keeps its number, and the first use in
  the child counts its uses anew.  `Socket::shutdown()` keeps its effect on every process.
- **Database connections**: the locks of every `Datasource`, `DatasourcePool` and `SQLStatement` are initialized
  again by the child handler of the DBI object registry, and the connections and statements of the parent are given
  up without calling the drivers, so that the child neither uses nor ends the parent's sessions; see
  `design/dbi-fork.md`.

## The end of a child without a main thread

A child that a thread other than the main thread created has no main thread to end it: it ends when its last thread
that runs Qore code has ended (qore#7613).  `QoreThreadList::releaseIntern()` decides this with the thread list's
lock held, and `QoreThreadList::afterLastRelease()` ends the process once, without the lock.

The threads of the default asynchronous I/O controller have TIDs, but wait for work without end, so they do not count
(qore#10408): in such a child, and only there, they are counted as **service threads**
(`QoreThreadList::addServiceThreads()`), and the child ends when no other thread is left.

- An I/O thread is a service thread from its start to its end.
- A callback worker is one only while it waits without an item to take: `QoreCallDispatchLane` leaves out one waiting
  worker for each queued item (`countServiceWorkersLocked()`, called for each change of the queue and at the begin and
  end of each wait).  The callbacks and tasks that are queued or running when the last other thread ends therefore run
  to their end, as at the end of any other process, and so does a thread that they start.
- A timer that is not due, or an I/O operation that has not ended, does not keep the child alive.  Neither does one that
  an I/O thread has just taken and whose callback is not queued yet: that callback does not run if the last other thread
  ends at this moment.
- Either the release of the last other TID or the change that makes the last other thread a service thread ends the
  child: both are decided under the thread list's lock, so exactly one thread does it, holding no lock of the
  dispatcher.
- The threads of a `ThreadPool` or of a controller that its owner stops are ordinary threads: they keep the child alive
  until they are stopped, as they do in any other process.

`examples/test/qore/threads/fork-child-async-io.qtest` checks the end of children that a background thread, a thread of
a `ThreadPool`, a callback worker and the main thread fork.

## What is not covered

- Per-object locks that a thread of the parent held at the moment of the fork: object r-sections, variable locks,
  the internal lock of a socket, namespaces.  A child that uses an object whose lock was held then waits
  forever, as before.  The locks of the DBI objects are the exception, and a `Mutex`, an `RWLock`, a `Gate` and the
  gates of synchronized code report it (see "What the child repairs").
- The internal mutexes of `Counter`, `Semaphore`, `WaitGroup`, `Future` and `LazySharedValue`, which a
  thread holds for a few instructions: a child that uses such an object waits for ever if a thread of the parent was
  inside it.  `Counter` also counts the threads of the parent that waited for it when it is deleted.
- The internal mutexes of the HTTP/2 and HTTP/3 sessions, which the paths of the sessions' own data take: a child that
  uses a connection of the parent waits for ever if a thread of the parent was inside it.  Taking a value that was
  already delivered does not take them.
- The two mutexes of the waits for a read pass of an HTTP client connection: `HttpClientReadPassWaiters::m`, one for
  each connection, and `HttpClientReadPassWaiter::m`, one for each wait.
- A `fork()` while the wait for the data of an HTTP response (`HttpClientProgressWait`) has released the channel's lock
  for a moment: the wait takes the lock again without `enter()`.  The thread runs no Qore code then, unless it releases
  the last reference to the socket or to the asynchronous I/O controller, which is possible only while another thread
  ends that object at the same moment.
- The values of a `Queue` or `Channel` that another thread was using (see "What the child repairs"): `Queue::size()` and
  `Queue::empty()` take no lock, so before the first other use they give what they gave in the parent, and after it say
  that the queue is empty, without an error.  The library's own events (sockets, files, asynchronous I/O) that are given
  to such a queue are dropped without an error.
- A lock that the signal thread holds, when native code calls the C library's `fork()` in a Qore signal handler and
  starts a new signal thread in the child: both have TID 0 and the same generation, so the child takes the lock for its
  own.  Qore's `fork()` is refused in a signal handler.
- The number of the running threads that a sandbox counts against its thread limit (`SandboxManager::setMaxThreads()`)
  keeps the threads of the parent: a child can reach the limit sooner, with the usual error.
- An OpenSSL provider that is loaded from outside and whose own function for the end of a thread calls `fork()`: it runs
  with the lock of `q_end_openssl_thread()` held, for which that `fork()` would wait.  No such provider is known.
- A wait for something that only a thread of the parent would have done (`Condition::wait()`, `Queue::get()`,
  `Counter::waitForZero()`): it cannot be told apart from a wait for something that is still to come, and lasts for ever
  or until its timeout.
- The data of a Program that changes only while it is parsed or torn down (its namespaces and code, the statement
  index of the debugger): it is not consistent in a child created while another thread parsed or tore down that
  Program.  The teardown of such a Program does not finish in the child, so the Program, and the references that
  the records of its threads hold, stay allocated there; the records themselves are consistent.
- The locks that serialize the C library functions without a reentrant version, on systems that lack one
  (`localtime()`, `gmtime()`, `getpwnam()`, `getgrnam()` and their relatives), and the lock of `qcc`'s collected JSON
  diagnostics.
- The lock of the C library's `atexit()` handlers, when the child itself registers one (`__cxa_atexit()`: the first use
  of a function-local static object with a destructor, or loading a library); the end of a child does not take it.
- The standard streams, when code uses them without `QoreStdStreamLocker`: modules, and the diagnostics of the library
  that are still written with `fprintf()`: those that an environment variable or a debug build enables, the messages
  about invalid settings at startup, and those of the AOT compiler and of the loading of AOT modules. In a child on
  musl and macOS such a call waits forever for a lost stream. On glibc it never waits, but if it was such code that
  used the stream in the parent, the child can write the text in its buffer again.
- OpenSSL's lock of its register of threads, when a thread uses OpenSSL for the first time at the moment of the fork
  (it is held for a few instructions), and when a thread ends that the library did not start or that uses OpenSSL again
  in a thread-local destructor (see "The end of a thread in OpenSSL" for the others).
- Other locks of third-party libraries (OpenSSL, LLVM, PCRE2, c-ares) and of the C++ runtime (the guard of a
  function-local static that another thread was initializing, for the statics that do not read the environment).
- Process-wide locks of modules that do not register fork handlers (the in-tree modules do; see "Module locks").
- On systems without `pipe2()` (macOS before 27), a program that other code starts with `posix_spawn()`, `vfork()` or
  the C library's `system()` while a pipe of the library is in its close-on-exec window: these run no fork handler
  and do not take the window, so such a program can inherit the ends of that pipe (see "The close-on-exec window of
  pipes"). The AOT compiler's link step runs its command with the C library's `system()` as well.
- A child should still execute a command or exit soon after `fork()` in a multithreaded program, as the
  documentation of `fork()` says.
