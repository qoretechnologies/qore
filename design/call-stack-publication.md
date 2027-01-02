# Call stack publication

Every function and method call pushes a location on the calling thread's call stack and pops it again on return.
The stack is a linked list of `QoreStackLocation` objects that live in the C++ frames of the calls that pushed them,
and `ThreadData::current_stack_location` points to the innermost one. The thread reads its own stack for exception
call stacks and caller-sensitive APIs; other threads read it only through `get_all_thread_call_stacks()`
(`QoreThreadList::getAllCallStacks()`), which the debugger (`DebugProgramControl`) uses.

## Cost model

Pushes and pops happen on every call, on every thread; walks of another thread's stack are rare. The protocol keeps
the per-call side as cheap as possible and puts the cost of any synchronization on the walker.

Until 2026 every push and pop took a **process-wide** read lock (`QoreThreadList::stack_lck`, a `QoreRWLock`) so that
a walker could take the write lock and freeze every thread. That was two contended lock operations on one mutex
shared by every thread, on every call. Replacing it measured +7% single-threaded, +19% at 8 threads and +41% at
16 threads on a call-heavy benchmark with no shared data (interleaved A/B, median of 5, 32-core machine).

## The protocol

State, per thread (`ThreadData` in `lib/thread.cpp`):

- `current_stack_location` - `std::atomic<const QoreStackLocation*>`, written only by the owning thread.
- `stack_walked` - `std::atomic_bool`, set by a walker for the duration of a walk.
- `stack_walk_lck` - held by a walker for the whole walk; serializes walks of one stack, and is what the owner waits
  on if it pops during a walk.

**Push** (`publish_pushed_stack_location()`): link the new location to the current one, then store it with release
ordering. No handshake: a walker either starts below the new location or sees it fully linked, and a location a
walker can reach is only freed by a pop.

**Pop** (`publish_popped_stack_location()`): store the restored location, then load `stack_walked`; if a walk is in
progress, take and release `stack_walk_lck`, which returns once the walk has finished. This is one half of a Dekker
handshake.

**Walk** (`QoreThreadList::walkCallStack()`): take `stack_walk_lck`, store `stack_walked`, load
`current_stack_location`, walk, clear `stack_walked`, release the lock. The other half of the handshake.

A full memory barrier must separate the store from the load on both sides. Then either the popping thread sees the
walker's flag and waits for the walk to end, or the walker's load comes after the pop's store and it starts from the
restored location, never reaching the one that is about to be destroyed. Any pop after the walker's store sees the
flag, so no location reachable from the walker's snapshot is destroyed during the walk.

### Asymmetric barrier

Where the operating system supports it, the walker issues the barrier for every thread:
`membarrier(MEMBARRIER_CMD_PRIVATE_EXPEDITED)` on Linux, registered once in `init_stack_walk_barrier()` (called from
`init_qore_threads()` before any other thread exists). A pop then needs only a compiler fence between its release
store and its load of the flag - on x86-64, two plain moves with no locked instruction. The load must still be an
**acquire**: when it reads the value that a finished walk cleared, it is what orders this thread's reuse of the
popped location's memory after that walk's reads of it. A relaxed load (the first version) lets a weakly ordered
processor perform the following stores before the load, while the walk may still be reading; ThreadSanitizer
reported exactly that. Acquire costs nothing extra on x86-64. Where `membarrier` is not
available (other operating systems, old kernels, or a seccomp profile that denies it) pops use sequentially
consistent operations instead. `stack_walk_heavy_barrier` records the choice; it is set once and never changes,
because a pop relying on the walker's barrier while a walk went without one would be unsafe.

The walker's own thread reads its stack directly: it cannot pop a location while it is in `getAllCallStacks()`.

The handshake protects every location reachable from the walker's snapshot only because the stack changes strictly
last-in, first-out: a location is linked to the one that was current when it was pushed, and popping it restores
exactly that one. Debug builds assert this on every restore (`publish_popped_stack_location()`).

## Frames must be complete while they are published

Other threads can read a location from the moment it is pushed until it is popped, so it must be fully constructed
before the push and fully intact until the pop. The helper that pushes and pops a location,
`QoreProgramStackLocationHelper`, therefore has to be the **last data member** of the location's class
(`QoreInternalCallStackLocationHelper`, `QoreIRInlineCallStackLocation`, `QoreJITStackLocation`): members are
constructed in declaration order after the class's vtable is in place, and destroyed in reverse order, so the helper
pushes the location after every member its virtual methods read has been initialized and pops it before any of them
is destroyed. As a base class it pushed the location before the derived class's members were constructed, while
virtual calls still resolved to the abstract `QoreStackLocation` (a walker could hit a pure virtual call or copy a
half-constructed `std::string`), and popped it only after those members had been destroyed. ThreadSanitizer found
both with `examples/test/qore/stack/concurrent-call-stacks.qtest`.

Values a location reports must not be assigned after the push either: `CodeEvaluationHelper` passes the program it
records for a cross-program call to `update_get_runtime_stack_location()` (`frame_pgm`) instead of overwriting `pgm`
afterwards, and `QoreJITStackLocation::getProgram()` chooses between its explicit and saved program when called.

`CodeEvaluationHelper` pushes from `init()`, called in its constructor body, and pops in its destructor body, so it
satisfies the rule without the member helper.

### Frames of native calls

Native code (JIT and AOT) pushes the frame of each call of user code that it makes directly, without a runtime
helper: `QoreNativeCallStackLocation` (`lib/JITRuntime.cpp`), constructed in storage of the caller's native frame by
`qore_rt_push_native_call_frame*()` and destroyed by `qore_rt_pop_native_call_frame()`. Its constructor pushes in its
body, after its members are initialized, and `push_native_call_stack_location()` (`lib/thread.cpp`) writes the values
it reports (the call's location, the caller's statement and program) before it publishes it; its destructor pops in
its body. The caller gets the thread's data once, when it is entered (`qore_rt_get_native_entry_slots()`), so a push
and a pop make no thread-local lookup.

The frame's location is the location of the call. The frame saves the caller's runtime location, which the callee
changes, and restores it when it is popped, so a line after a call that returned reports the caller's location. A
call that AOT code runs inline (a summary of the callee's body) pushes the frame too, with
`qore_rt_push_native_inline_call_frame_aot()`, which makes the location of the callee's body, held by the callee's
image, the runtime location until the pop; a summary proven not to raise an exception has no frame, as nothing can
see it.

The temporary arguments that the caller gives to the call (their cleanup slots) are released before the frame is
popped, as the AST interpreter releases the parameters that took them over in the callee's frame (qore#5882), also
when the call raised an exception: then a boxed value of the call is released first, as the AST interpreter releases
the value of a return that an exception follows before the parameters (qore#6039), and the call's value is NOTHING
(`qore_rt_clear_given_arg_cleanups_value()`, qore#9689).  So a destructor of an argument sees the callee's frame in
every execution mode and in AOT code (qore#9978):
- a fast call into another module releases the arguments in `endAotInlineCallFrame()` too, while the callee's
  Program is still entered, as the runtime path of such a call (`qore_rt_call_direct_aot_impl()`) releases them in
  the callee; a call that cannot enter the callee's Program releases them on its path in
  `emitLeaveCrossModuleCall()` (lib/QoreIRToLLVM.cpp)
- a function that calls itself: `qore_rt_call_self_recursive_aot_impl()` (lib/JITRuntime.cpp) keeps the frame until
  it has uninstantiated the parameters, which hold the arguments
- a call of a function that only returns one of its arguments is not replaced with that argument when another
  argument is a temporary that can hold an object (`qore_aot_forwarded_call_releases_object_arg()`,
  lib/QoreAOT.cpp): the call is made, so the destructor of that argument runs in its frame

AOT code keeps its runtime location as JIT code does: it stores the address of a constant `QoreProgramLocation` of its
image when the line changes (and at the start of every block), so every thread's stack, its own current line
included, can be read at any time; an exception takes its location and its call stack from them as they are.

### Known limitation: external module frames

`QoreExternalRuntimeStackLocationHelper` (public API, subclassed by binary modules such as jni and python) pushes
the location in its own constructor and pops it in its destructor, i.e. before the module's derived class is
constructed and after it has been destroyed. A walk that reaches such a frame in either window reads a partially
constructed or destroyed object. Fixing it needs an API addition that lets the module push after its constructor has
run and pop before its destructor runs (the class is part of the binary ABI, so the base class cannot simply stop
pushing), plus the corresponding change in each module.

For the same reason, no virtual function or data member may be added to `QoreStackLocation` or to any public class
derived from it (`QoreExternalStackLocation` and its subclasses): a module compiled against the previous header
would have no vtable slot or member at the new position, and the library calling or reading it would crash.

## What a walk observes

A walk reads the stack as it is at the walker's load of `current_stack_location`, and a thread that pops a location
during the walk waits until the walk has finished, with the restored location already published.  With the heavy
barrier, the walker's flag store and its load are separated by the `membarrier()` system call, which takes far longer
than a short call: every thread that keeps calling reaches its next pop in that time, sees the flag and waits, so the
walk observes each such thread just after a pop, never inside a short leaf frame.  Without the heavy barrier (macOS,
or `membarrier` unavailable) the load follows the store at once, and a walk samples a running thread at a random
point.  Both are correct snapshots; a frame is published for the whole of its call either way.  A concurrent reader
therefore cannot count on observing a leaf frame.

Tests that must observe a frame use `dbg_read_stacks_at_frame()` (DEBUG builds only, `QDOM_DEBUG_HOOK`): the first
other thread that publishes a location with one of the requested call names (and, optionally, called by a frame with
one of the requested names) parks right after publishing it, and the caller of the function reads every thread's stack
while it is parked; the result reports which kind of call published the frame (`native`: a native call that publishes
its frame itself, `push_native_call_stack_location()`; `ordinary`: any other).  The check is made in
`publish_pushed_stack_location()` in `lib/thread.cpp` behind one relaxed load of a flag, in DEBUG builds only.  It is
not made for the location of an external module (`update_get_runtime_external_stack_location()`, see the known
limitation above), whose virtual methods cannot be called when it is pushed.

Two optional callbacks make a frame that is published only once observable without polling: `on_armed` runs once the
hook is armed, before the caller waits, and can let the thread go on (a `Counter` that the thread waits for): the
first matching location that a thread other than the caller publishes after the hook is armed is parked, so a location
that the thread publishes only once is read for certain if no other thread publishes a matching one first; `on_parked`
runs with the result while the thread is still parked, and can act on the thread in the frame (cancel it, so that it
sees the request at its first cancellation check point in the frame).  The callbacks run without the hook's lock; one
that raises an exception ends the call with it, and a thread parked goes on.  The timeout starts only after `on_armed`
returns, so `on_armed` must not wait for the thread that it lets go on (it may park in the meantime); `on_parked` runs
while that thread may hold locks, so it must not wait for that thread or for a lock that it may hold.
`concurrent-call-stacks.qtest` checks them.

## Thread teardown

A walker holds the thread list lock (`QoreThreadList::lck`) while it walks, and that is what keeps each listed
thread's `ThreadData` in place. `QoreThreadList::deleteData()` and its variants therefore take the thread out of the
list under `lck` before deleting its data; they used to delete it first, which left `getAllCallStacks()` a window in
which it read freed memory.

The frame tells the Program that compiled its code (`QoreInternalStackLocation::getCodeProgram()`), which decides who
sees the call sites in it (see below).  AOT-compiled code has no block at runtime, so its frames hold the Program of
the callee's variant instead (`QoreFrameCode` in lib/JITRuntime.cpp).  For a function of the unit that calls it (the
compiler names only those frames, `emitPushAotInlineCallFrame()`) and for a closure that the calling function makes
itself (`defineAOTClosureNativeDispatch()`) they hold `QoreFrameCode::sameAsCaller()`: the owner is the one of the
calling code's frame.  Both are kept in the member of the block, as compiled code allocates the frame with the size
that it was compiled with.  A call of a function or closure of another module pushes the frame before it enters that
module's Program, so the running Program does not tell the owner.  A frame whose code owner is not known gives none, and
its call sites are redacted for restricted code.  Test:
examples/test/qore/classes/SandboxManager/exception-origin-compiled.qtest.

## What restricted code sees of call stacks

Code with a restricted view of the process gets the locations in code that it does not see redacted, with every frame
kept, in all of its routes to call-site locations: `get_all_thread_call_stacks()` for its own thread (qore#9219),
`get_thread_call_stack()`, `get_parent_caller_location()` and the `ExceptionInfo` hashes that it receives, with their
chained exceptions (qore#9255).  The rule is `QoreCallStackLocationView` (`include/qore/intern/QoreThreadList.h`,
`lib/thread.cpp`), which all of them share.

- **Who is restricted**: the predicate of the thread APIs (`qore_get_thread_visibility_intern()`: sandboxed code, code
  acting for a tenant, code restricted with `PO_NO_THREAD_INFO` and the library code acting for it), extended to code
  restricted with `PO_NO_EXTERNAL_INFO` (`qore_extend_call_stack_visibility()`), whose scope is the borrower of a lent
  Program or the nearest non-module Program.  A view is computed per call of the API or per exception hash made.
- **What it sees**: its scope Program and the Programs of its sandbox tenant.  Module Programs and the host are not
  seen.
- **A frame's location is kept** only if both the Program recorded for the call site (`getProgram()`) and the
  Program of the code that has the call site (the compiled code owner of the next outer frame) are seen; otherwise it
  is `<builtin>:-1` (`file`, `line`, `endline`, `offset`; no `source`, no `statementid`), keeping the function name and
  call type, with `programid` only if the Program of the frame's own code is seen.  The second Program is what
  redacts the call sites in host code that calls back into the restricted Program (`Program::callFunction()`, a call
  reference); its cost is that a call site in top-level code that the host runs (`Program::run()`) is redacted too, as
  top-level code has no frame of its own.

Exceptions record the Programs at their creation, as the stack is gone when they are caught: `QoreExceptionBase`
keeps a `QoreRuntimeLocationPids` per call stack entry (`frame_pids`) and one for its own location (`loc_pids`), set
where the entries are made (`init()`, `rethrow()`, `addStackInfo()`, which adds foreign-language frames without
Programs, and `makeFromInfo()` for `set_exception_chain()`, which attributes every location of the chain given to the
code that gives it).  The receiving code's view is applied when the hash is made
(`QoreException::makeExceptionObject()`, the one place that every execution mode, the thread pool and
`ExceptionSink::getExceptionInfo()` use), so the host catching an exception of restricted code gets every location.

The view is that of the thread, so trusted code that handles an exception while restricted code is on the call stack
gets `<builtin>:-1` as well.  Trusted code that must know where an exception was raised calls a capability of
`SandboxManager::createExceptionOriginCall()` in its catch block (`ExceptionOriginCallReference`,
`lib/CallReferenceNode.cpp`).  It gives its fixed callback the exception as
`QoreException::makeExceptionObjectForOrigin()` makes it:

- **The view of trusted code** (`QoreCallStackLocationView::TrustedCode`) keeps the locations whose Programs are
  not restricted (`qore_program_code_is_restricted_or_untrusted()`) and redacts all others, whatever runs on the
  thread; the file name of a source is the choice of who parses it, so the Program decides and not the name.  A
  Program that is gone is not seen.
- **Exceptions made from a hash** (`QoreExceptionBase::from_info`, set by `makeFromInfo()`, kept by copies and by
  the note for those that `QoreException::copyBounded()` leaves out) have no location in this view, as theirs is only
  what the hash says.
- **Limits and copies when an exception chain is set**: as for every builtin function, the call copies each hash and
  list of the value that a weak reference designates, or did before, and the way down to it, before the function runs
  (`QoreBuiltinArgs`, `qore_weak_read_args()`, qore#9670).  The copies are made in one hold of the lock of the changes
  through such references, so the function reads the whole chain as it was at one time.  They include the levels above
  the limit, which the function refuses only then, and the lists and hashes in `arg`, which do not change after the
  call.  So `qore_set_exception_chain()` and `makeFromInfo()` read the value as it is and take no references or copies
  for that; the arguments of the call hold it.  A weak reference in the value to a hash or a list of the same value
  designates the copy after the call's copies.  No other thread has that reference before the function returns, and the
  exception keeps none of these hashes and lists but the entries of the call stacks: the store of an entry in the
  exception's own list copies one that is designated (`qore_store_needs_scan()`), and any other costs one reference.
  At most `QORE_MAX_EXCEPTIONS` levels are read.  `err`, `desc` and `arg` only get a reference, as with `throw`.
- **The error that a constant keeps** (`ConstantInitFailure`) has the location of the constant if the error has none.
  That location is a real one, also if the error was made from a hash.  This view shows it only if the Program that
  declares the constant is seen as well (`entered_pid`), and never if the error was raised in code of another Program
  that was entered; the view of restricted code does not test that Program.
- **Only the Programs decide** (`qore_exception_location_for_view()`): the code that raised the exception (`loc_pids`)
  and each non-`CT_RETHROW` call stack entry up to the one whose location an exception without its own takes must be
  seen, also an entry whose source is named `<builtin>`.  `CT_RETHROW` entries are passed over without checking
  whether the view sees them (also in the view of trusted code), because a `rethrow` does not raise the error, and its
  own entry stays in the call stack where the view hides its place.
- **Code without a frame of its own**: builtin code can run or parse the source of another Program than that of its
  call site (`Program::run()`, `Program::parse()`, an initializer).  The innermost frame is then that of the builtin
  code, whose Programs are those of the call site, while the location is in the other Program's source.
  `qore_get_runtime_location_pids()` records that Program as well (`QoreRuntimeLocationPids::entered_pid`), for the
  location of an exception, a rethrow and an exception of a parse, and this view must see it.  The view of restricted
  code does not ask for it, as the Program can be gone when its exception is caught.
- **The values** (`err`, `desc`, `arg`) are those of the catch block without any object or code value
  (`qore_without_restricted_code()`), so that the callback cannot run restricted code by reading, converting or
  releasing one, also one that an object of trusted code holds.
- **Who may call it**: only the code of the Program that created it, while it is not restricted, for an exception that
  this Program handles on the thread (`QoreException::handler_pgm`).  The other capabilities refuse it as their
  callback.

Tests: examples/test/qore/classes/SandboxManager/exception-origin-call.qtest.
An exception that is handed to code later, on another thread or while other code runs, is converted with the view of
the code that registered to receive it, captured when it registered (`QoreReceiverLocationView`,
`QoreException::makeExceptionObjectForReceiver()`): the driver exception of an SQL mutation observer event (captured by
`setMutationObserver()`; the observer runs while the code that runs the SQL does) and the `error` and `cleanup_error` of
a Program's thread events (captured by `subscribeThreadEvents()`; the event is made by the ending thread), and the
`ex` of the result of an `AsyncIoController` operation for the submitter's receivers: the result queue (also the one
that a synchronous `exec()` waits on, whose caller raises the error again in the submitting thread) and the C++
completion of a C++ operation (captured by `AsyncIoControllerPriv::submit()` as `AsyncIoReceiverView`, kept in the
submission, the cached operation (`PollInfo::receiver_view`) and the worker item of each step, and applied by
`async_io_exception_hash()` to the exceptions of the steps on a callback worker or the I/O thread, of the state checks
and of the refusals of a submission: a step runs in the Program of the operation's object, which can be the host's or
a module's, not the submitter's; qore#9181).  The `onComplete()` of the operation's object is not the submitter's
receiver: the exception is kept with the result (`AsyncIoHeldException`, a copy of the exception and its chain, shared
by `AsyncIoExceptionRef` through `PollResult`, the `ContinuePollResult` command, `DeferredDelivery` and the
`DT_ON_COMPLETE` work item) and converted by `async_io_result_for_op()` on the callback worker that runs
`onComplete()`, in the Program of the object's code with the submitter's sandbox and caller restrictions applied, as
for the steps (the caller restrictions decide only for module code, see below); the result queue keeps the submitter's
conversion.  The caller restrictions count only for module code there: the code of a Program that is not a module's
decides on its own options (`qore_get_caller_domain_restrictions()`, `runtime_no_external_info()`), so the
`onComplete()` of an operation of the host that code restricted from external information submitted (without a sandbox)
gets the exception with its full text and every location, as the host's own catch blocks in its steps and in
`onComplete()` do, while a sandbox of the submitter applies to it.  The copy can hold the last references to the values
of the exception (an object argument with a destructor), so it is released explicitly
(`AsyncIoHeldException::release()`; the destructor asserts that it was) where the operation's other references are:
by the callback worker in the cleanup of its item, in the Program and before the thread's local data is cleared, and
off the I/O thread (`AsyncIoDeferredRelease::op_ex`, `AsyncIoControllerPriv::releaseHeldException()`, with the
submitter's sandbox context kept with the copy) when the I/O thread drops it (a deleted operation, a step result for an
operation that is gone, an abandoned command).  One case differs: a work item that the dispatcher discards because it
is stopping, because the item's Program is being torn down, or because it is module cleanup work that no worker can
start: `QoreCallDispatcher::enqueue()` releases it on the
calling thread (`releaseWorkItem()`), which can be the I/O thread, with the item's other references.  A copy that
cannot be made gives `onComplete()` an allocation error (fails closed).  No copy is made while no Program has had a
restriction and no sandbox exists, as every receiver then gets the same.  The same operation can be submitted again
while its step runs on a worker, and the result of the step is then the new submission's: the worker keeps the copy for
an operation without `onComplete()` too, with the view that it converted the exception for, and the I/O thread converts
it again if the view of the operation's submitter is another one now (`async_io_step_exception_for()`).  If the step
failed before the first restriction of the process appeared, there is no copy, and a restricted new submitter and the
operation's `onComplete()` get an `ASYNC-IO-ERROR` without the step's text.  A worker that cannot enter the Program of
the operation's object (its thread entry handler raised an exception) converts the exception for a receiver that sees
nothing, as the call of `onComplete()` enters the Program again and can succeed.
A submitter that sees every location and is not restricted from external information keeps no view, and its exceptions
are converted with every location (`makeExceptionObjectFor(false)`); while no Program has had a restriction and no
sandbox exists, the capture makes no lookup.  As a thread's events go to every subscription,
`ProgramThreadHub::makeEventError()` converts the exception once for each view of the subscriptions while the thread
still has it; a subscription made
after that gets it with no location of any code and the host's paths scrubbed from the text of trusted code (fails
closed).  The error callback of a `ThreadPool` already runs in the Program of the code that receives the exception
(the pool's owner), so its conversion uses its view; `exception-receiver-location-view.qtest` covers all four routes,
and `classes/AsyncIoController/aio-receiver-host-path-scrub.qtest` each receiver of an operation's exception.
An entry count that does not match the call stack fails closed (every entry redacted).  The location of an exception
raised in builtin code is that of the builtin frame's call site, as `qore_get_runtime_location_pids()` gives it.  The
debugger (`makeExceptionObjectFor()`) sees everything.

The receiver's view also records whether the receiver is library code (`QoreReceiverLocationView::library`,
`qore_running_code_is_library()` when it registered): for a receiver restricted from external information, the text of
the exceptions of trusted code is scrubbed of the host's paths (qore#9181) unless the receiver is library code, which
is decided for the receiver and not for the thread that converts the exception (`makeExceptionObjectImpl()`'s
`rv`).  The paths that are the receiver's own, which are kept, are decided for the receiver too: its temporary
directory (`QoreReceiverLocationView::own_tmp`) and the file-system policy that governs it
(`QoreReceiverLocationView::policy`, a reference to its policy manager) are captured when it registers, not looked up
on the converting thread, which runs the host's code (qore#9181); a later `Program::setTempDir()` therefore does not
change the own paths of a registration that was made before it.  Views that differ in them are converted apart
(`operator==`); `classes/AsyncIoController/aio-receiver-own-paths.qtest` covers each route.
Whether a text is the host's is decided for each exception of a chain when it is raised
(`QoreException::host_origin`): the async I/O thread runs no Program, and while `QoreAsyncIoLibraryTextScope` is active
there (the whole of `AsyncIoControllerPriv::ioThread()`), `qore_running_code_is_trusted()` is false without a current
Program, so the exceptions that the C++ code of the library raises for an operation (a C++ step, a refusal) are not
the host's, as the errors that it gives to a `Promise` are not; an error that a store gives again (a `Queue` that
trusted code errored) keeps the origin that the store recorded.  A C++ operation whose steps run on a callback worker
(`SocketPollOperationBase::needsWorkerDispatch()`) raises its errors there, in the Program of the operation's object,
where they are the host's for a host object and are scrubbed for a receiver restricted from external information: an
over-scrubbing of the library's own text, not a leak.

`get_caller_program_id()` is not changed: it gives the Program IDs that its callers check for ownership, and no
location.

A module that keeps a location and gives it to Qore code later uses the public pair
`qore_get_parent_caller_location_pids()` / `qore_get_location_for_caller()` (`include/qore/qore_thread.h`, with the
public `QoreCallStackFramePids`): the first records the frame's Programs with its location, the second applies the
view of the code that reads it.  The `Logger` module (`modules/logger_bin`) does so for the location of a logging
event: `LoggerEvent::getLocationInfo()` and the `%F`, `%L` and `%M` fields of `LoggerLayoutPattern` give it as the
reading code (an appender, a layout) would get it from the call stack, so a restricted appender on a host's logger
does not get the host's locations; a location that Qore code gives to the `LoggerEvent` constructor is its own
choice and given as it is.  Code restricted from external information gets the file name of a location that it sees,
as in its call stack (qore#7507).

A module that formats a location for Qore code while other code runs on the thread captures the view of that code when
it registers, with `qore_location_receiver_view_capture()`, and gives the location with
`qore_get_location_for_receiver()` (`_QORE_HAS_CALLER_LOCATION_VIEWS`).  The builtin formatting of an appender's layout
(`LoggerAppenderWithLayout`) runs in the thread of the code that logs: the appender captures the view of the code that
sets its layout, as it decides the host's values of `%h`, `%P` and `%E` for that code (qore#7586), and the location
fields of a `LoggerLayoutPattern` that the appender's formatting formats itself give the location with that view, for
the appender that gets the result: the appender passes it down to `QoreLoggerLayoutPattern::resolveField()`.  A copy of
an appender gives a location only as both the code that set the layout of the original and the code that makes the copy
see it (`qore_location_receiver_view_combine()`).  Qore code
that runs in the formatting (a layout's `format()`, a `LoggerEventParameter` that `%m` formats, code that calls
`LoggerLayoutPattern::format()` itself, a `serializeImpl()` override that calls the builtin one) reads the location
for the appender (`qore_get_location_for_caller_and_receiver()`, `_QORE_HAS_CALLER_AND_RECEIVER_LOCATION_VIEW`,
qore#9613): code restricted by a sandbox or a tenant that was entered since the formatting began (the formatting's
`QoreCallerCodeMark`, `QoreCallerCodeMark::sandboxedCodeEntered()`) gets it only as both it and the code that set the
layout see it, so the appender's view never widens its view (sandboxed code in the formatting of a host's appender
gets its own view); other code, also code restricted only by its parse options (`PO_NO_EXTERNAL_INFO`,
`PO_NO_THREAD_INFO`) and the host's builtin pattern that a host's layout calls for sandboxed code that logged, gets it
as the appender sees it, so a host layout that formats for a restricted appender gives that appender only what it
sees.  A method of an object or a call reference that has the provenance of sandboxed code counts as that code (fails
closed): an event that the host's code logged while sandboxed code was on the stack has it, so a host's Qore layout
that calls `getLocationInfo()` of such an event gets the location as the sandboxed code sees it as well.  The message
of an event, which a `LoggerEventParameter` renders once for the first code that reads it (an appender's formatting, a
filter, any caller of `getMessage()`), is given as it is to the later readers, also to sandboxed code that is on the
stack below the formatting or gets the event afterwards.  So while it renders (`QoreLoggerMessageRenderHelper`), the
whole stack counts instead of the formatting's mark: a location that it reads is given as both the appender and the
whole stack see it (no mark), and a public format call in it gets no host's values if sandboxed code restricted from
external information is anywhere on the stack (`QoreCallerCodeMark::stackMayReadExternalInfo()`; the host's code that
sandboxed code called does not answer for itself there), also for a host's parameter (fails closed); the file names
of the locations lose their directories as well if such code is on the stack.  An object or a call reference that such
code created counts by its provenance, also a `Logger` that the host logs through; an object of a host's class
records the restrictions of its class's code (the host's).  The whole-stack decision counts the
Programs whose code is on the stack as the mark does (the Program that compiled the code of each frame, not the
Program that a method of an object of a host's class runs in), and also the Programs whose code called into another
Program (such as top-level code, which has no frame) and a sandboxed caller that a parse or a module load hid.  An
appender's formatting in the rendering (an event that a parameter logs) decides for itself again: what a host's
appender formats there is the host's, also if a host's parameter returns it.  What a host's parameter reads
still depends on the code that reads the message first when no sandboxed code is on the stack then.  The
appender's view is thread-local for the scope of the formatting (`QoreLoggerAppenderFormatHelper`), and
`QoreLoggerAppender::post()` clears it for an appender that the formatting logs to, which processes the event for
itself.  The same helper sets the appender's decision on the host's values of `%h`, `%P` and `%E` for its own
formatting.  The helper also holds a `QoreCallerCodeMark` (qore#9613; also for the locations, above); if the appender
may format them, the public format methods of a layout that Qore code calls in the formatting decide for the code
entered since the mark (`QoreCallerCodeMark::mayReadExternalInfo()`: the Programs of the code of the call-stack frames
above the mark's frame, the code compiled in another Program, the provenance frames and the thread's sandbox contexts
applied since, and lent Program calls made since), not for the code that logged, which the appender has decided for:
the host's layouts, also those of a user module (whose code `qore_caller_may_read_external_info()` would resolve to
the restricted code that logged), get them, while sandboxed code restricted from external information that runs in the
formatting gets none of them, also through module code that it calls; code restricted only by its parse options gets
them there, except through a lent Program call, which answers as its borrower would (qore#7678).  If the appender
may not format them, no public format call in its formatting gets them.  An event made again from another event
keeps the Programs of its location only through `LoggerEvent::copyWithMessage()` (as
`MaskingLoggerWrapper::logEvent()` does); one made with the constructor from the location that `getLocationInfo()`
gave has a location that every reader gets as it is.  `qore_get_parent_caller_location()`, without the Programs, is for
module-internal uses that give Qore code no location (ex: `QC_AsyncIoController.qpp`'s cleanup-hold description).

A debug build of the library records where Qore code took a smart lock (`Mutex`, `RWLock`; `lib/AbstractSmartLock.cpp`)
with the Programs of that frame, and the `LOCK-ERROR` raised when another thread deletes the lock while it is held
names that location (`taken at <file>:<line>`) only to a deleting thread whose view sees it, as it would see that
frame in a call stack (the file name only for code restricted from external information); restricted code that
deletes a lock that host code holds gets the error without it.

## Regression coverage

- `examples/test/qore/stack/concurrent-call-stacks.qtest` - a parked thread's stack read from another thread, all
  stacks read while threads call functions and while threads are created and exit, and stacks read while a calling
  thread is parked in a frame that it has just published (`dbg_read_stacks_at_frame()`).
- `examples/test/qore/stack/get-call-stack.qtest` - a thread's own stack.
- `examples/test/ir/throw-arg-release-frame/throw-arg-release-frame.qtest` - the stack that the destructor of a
  temporary argument of a call that raised an exception sees, and the release of the value of the call before the
  arguments, in every execution mode and in AOT executables (qore#9689).
- `examples/test/ir/aot-arg-release-frame/aot-arg-release-frame.qtest` - the stack that the destructor of a temporary
  argument sees in a call of a function of another compiled module, in a function that calls itself and in a call of
  a function that only returns one of its arguments, in every execution mode and in AOT executables (qore#9978).
- `examples/test/qore/security/thread-call-stack-redaction-sandbox.qtest` - what sandboxed, tenant and
  `PO_NO_EXTERNAL_INFO` code sees of its own stack and of the exceptions that it catches, in every execution mode.
- `examples/test/qore/security/get-all-thread-call-stacks-sandbox.qtest` - `get_all_thread_call_stacks()` for
  restricted callers.
- `modules/logger_bin/test/logger-location-redaction.qtest` - the locations of logging events that restricted
  appenders get, and the host's appenders.
- `modules/logger_bin/test/logger-location-view-follows-code.qtest` - the locations that Qore code reads while an
  appender's layout formats (restricted layouts and message parameters in a host's appender, host code in a restricted
  appender's formatting, nested, re-entrant and queued formatting, an exception in the formatting, a restricted
  `resolveField()` override, the host's values of `%h`, `%P` and `%E` with the host's layouts of a user module
  (`logger-host-info-modules/`) and with restricted code that calls a host's pattern directly and through module
  code), in sandboxed, tenant and sandboxed `PO_NO_EXTERNAL_INFO` Programs, and the appender's view and the host's
  values for Programs restricted only by `PO_NO_EXTERNAL_INFO` or `PO_NO_THREAD_INFO`.
- `examples/test/qore/threads/lock-deleted-while-held.qtest` - the lock site that a `LOCK-ERROR` names to the host and
  to restricted code that deletes the lock.
- `examples/test/qore/threads/exception-receiver-location-view.qtest` - the exceptions that restricted code receives
  through the error callback of its `ThreadPool`, its SQL mutation observer, its subscription to the thread events of a
  host Program and the completion of its `AsyncIoController` operation, and those that the host receives.

The protocol was validated with ThreadSanitizer (a `-fsanitize=thread` build of the `libqore` and `qore` targets,
run on a module-free script doing the same as `concurrent-call-stacks.qtest`) in both barrier modes. The fallback
mode can be forced without a build option by making `membarrier` fail, e.g.
`strace -f -e trace=membarrier -e inject=membarrier:error=ENOSYS qore ...`; the syscall must be in the traced set
(`-e trace=none` silently disables the injection).
