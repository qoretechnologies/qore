# Debugger data breakpoints (qore#5565)

A data breakpoint ("watch") stops the thread that changes a watched value.  This file describes the mechanism in
libqore: the registry, the detection at the debugger events, the marking of the threads that write watched global
variables and objects, the reporting of writers that cannot be stopped, and the API; and the protocol of
`DebugProgramControl` with its clients (DAP, qdbg, qdbg-mcp).

## Principle: detect at the debugger events, not in the stores

A watched value is compared with a snapshot at the debugger events of a thread:
`ThreadLocalProgramData::dbgStep()`, `dbgSyntheticBlockStep()` (the entry of a block in debug IR and native code, such
as the body of a loop), `dbgFunctionExit()` and `dbgException()` (lib/QoreProgram.cpp).  Every event that can call
the debugger compares first: the debugger's callback ends with the resynchronization of the snapshots (see "Stop
delivery"), which would take a change that was not compared as the new snapshot without reporting it.  These events
run in every execution mode while a debugger is attached and never without one: a call that starts while a debugger
is attached runs in the AST interpreter or as debug IR, and native frames that were already running give step events
through `qore_rt_dbg_step()`.  No store path of any mode (the AST lvalue operators, the IR store opcodes and slot
caches, JIT registers, the `qore_rt_store_global*` helpers) has a hook, so the lowering, the IR and AOT formats, the
qcc format fingerprint and the `qore_rt_*` ABI are unchanged.

A change is reported at the next event of the thread after the statement that made it: before the next statement,
at the exit of the function (a change made by its last statement), or before the exception event of an exception.
The stop never happens inside a store, which holds the lvalue locks.

## Cost

- No debugger: +0.  The events do not run.
- A write of a global variable that is not watched: +0.  The watched flag is a bit of `Var::write_flags`, which also
  holds the finalized flag; `Var::hasWriteFlags()`, which every write of a global variable runs
  (`Var::getLValueIntern()`), tests the byte once, as the old `bool finalized` was tested, and only when a bit is set
  does `getLValueIntern()` continue in the out-of-line, cold `Var::getLValueFlagged()`, which raises the exception of
  a finalized variable or notes the write and sets the lvalue.  It is a tail call that keeps nothing live in
  `getLValueIntern()`: had the write continued there after a call, `getLValueIntern()` would save a callee-saved
  register in its prologue on every path (+2 instructions per write).  For the same reason
  `get_no_narrow_lvalue_type()`, which both functions call, is inlined explicitly.  tools/hot-inlining.txt checks
  that `hasWriteFlags()` and `get_no_narrow_lvalue_type()` stay inline in `getLValueIntern()`.  The byte is not
  atomic, as the old flag was not: a write tests it with the variable's lock held, and `Var::setWatched()` changes it
  with the variable's write lock held; an atomic load would cost an address computation and a test more on aarch64.
  A `thread_local` variable, whose writes take no lock, never gets the flag (it could not be changed safely while
  other threads write their values): each thread compares its value at its events (see "Which thread compares"), so
  its writes run the instructions that they ran before data breakpoints in every execution mode, watched or not.
  `Var::removeIntern()` (`delete`/`remove` of a global variable), which tests no flag otherwise, tests the watched
  bit (one load and branch): the only exception to +0.
- A write of a member of an object that is not watched: +0.  The watched bit (`WG_WATCHED`) is folded into
  `qore_object_private::write_gate`, the byte that was the `shared_object` flag, beside `WG_SHARED` and
  `WG_PROCESS_CONSTANT` and the registration bits `WG_REGISTERED` and `WG_REGISTERED_PENDING`
  (include/qore/intern/QoreObjectIntern.h).  `checkSharedChange()`, which every member write runs, tests
  `WG_MEMBER_WRITE` (the shared, watched and registration bits) with one test, as it tested the flag;
  `setValueIntern()` tests `WG_PROCESS_CONSTANT | WG_MEMBER_WRITE` with one test, as it tested `process_constant`
  (which stays the flag that is read elsewhere; `qore_object_mark_process_constant()` sets both).  A write of a
  watched member of a shared or registered object is noted first and then decided by the rules of a shared or
  registered object; the end of a watch clears only `WG_WATCHED`.  What host code stores in a registered object is
  marked by a walk between the note and the store, with no lock held (`setValueIntern()`, the merges); code that the
  walk runs (a destructor of a value whose last reference it released) can have a debugger event that compares the
  noted watches before the store, so the write is noted again for the writing thread after the walk
  (`noteWatchedWriteAfterWalk()`; the record for the other Programs is made once, from the first note).  The write
  of an lvalue walks with the object's lock held, where no code runs.  A change of governed code of a registered
  object whose contents are still to be read does not read it (qore#8153): it is checked with the object's lock held,
  and noted once.  Only when a bit is set do they continue in the
  cold paths, which note the write (`qore_data_watch_note_object_write_pre()`) and arrange its record for the other
  Programs after the member is stored.  `takeMember()` with the C++ API makes the same test before it continues in the
  path that arranges the record.
  The callgrind rows and a micro benchmark of an unwatched member write check this.
- A debugger with no watch: one relaxed load per event (`QoreDataWatchRegistry::active()`).
- With watches: at each event of a thread that wrote a watched global variable, or that owns watches of local
  variables, one comparison per such watch; with a watch of a `thread_local` variable, at each event of every
  thread of the Program, one comparison per such watch, under the registry's lock as for the watches of members.
- The deletion of a thread's data in a Program (`ThreadLocalProgramData::del()`, at the end of the thread) calls
  `dbgDropDataWatches()` out of line, which loads the count of the local watches and of the `thread_local` watches.

## Registry

`QoreDataWatchRegistry` (include/qore/intern/QoreDataBreakpoint.h, lib/QoreDataBreakpoint.cpp) is a member of
`qore_program_private` (`data_watches`).  It holds the watches by ID under a leaf mutex, and `count`, the number of
watches that are enabled and in scope, which gates the events.  No value is read, copied or compared while the mutex
is held: a thread copies what it needs (with references) under the mutex, compares without it, and applies the
results under it again.  A result is applied only if the watch's snapshot generation (`gen`) is unchanged; otherwise
another thread replaced the snapshot meanwhile, and the comparison is made again against the new one (a bounded
number of rounds).

The IDs come from the counter of the `Breakpoint` IDs (`qore_breakpoint_ops::allocateBreakpointId()`), so that a
client can delete either kind by ID.

## Targets

A target is a variable and a path of hash keys (strings) and list indices (integers >= 0) into its value.

- **Global variable.**  Looked up by name (`runtimeFindGlobalVar()`), and resolved to the variable that holds the
  value (`Var::getStorage()`: an imported variable refers to the variable of another Program).  The watch holds a
  reference to that `Var`.  The process-information variables withheld from the debugger are refused.
- **`thread_local` variable** (`DW_THREAD_LOCAL`, kind `"thread_local"`).  Looked up and resolved as a global
  variable; the watch holds a reference to the `Var`, which keeps the values of the threads from being released by
  the deletion of the variable (an imported variable keeps them the same way).  See "`thread_local` variables" below.
- **Local variable.**  Looked up in a frame of the current thread, counted as for `get_local_vars()`
  (`ProgramThreadCountContextHelper::getContextFrame()`); the frame must be a frame of the Program.  The anchor is
  the thread's `ThreadLocalProgramData`, the position of the slot (block and index on the thread's stack of local
  variables), the declaration (`LocalVar*`) and the depth of the frame (the frame count of the stack in the frame).
  When an entry below the top of the stack is removed, those above it move down, and
  `ThreadLocalVariableData::uninstantiateBelowTop()` moves the positions of their watches with them
  (`QoreDataWatchRegistry::localEntryRemoved()`); a search for the declaration would not do, as a frame can hold
  several entries of one variable.
  The variables that AOT native code keeps in its own storage are refused.
- **Closure-bound variable.**  A local variable whose slot holds a `ClosureVarValue` (a variable that a closure
  uses) is found as a local variable, and is watched as the `ClosureVarValue`, of which the watch holds a reference.
  It is compared by the threads whose stack of closure variables holds it (`ThreadClosureVariableStack::hasCvv()`):
  its frame, and the closures that hold it, in any thread; the watch ends (`end_reason` `"closure"`) when only the
  watches of the variable (each holds a reference, also one that ended) and the comparison hold the
  `ClosureVarValue`.
- **Member of an object.**  A path through an object (a key of the path where the value is an object) is anchored at
  the innermost object of the path: the watch holds the object (with a weak reference, `tRef()`), the member name
  and the rest of the path, and compares the member's value (`qore_object_private::getMemberValueForDataWatch()`,
  under the object's read lock, with no user code).  `checkMemberForDataWatch()` refuses objects with a member write
  gate or accessor members, deleted objects and private:internal members that are not in the object's data, and
  applies the rules of the debugger's reads of members through reflection (`NormalMember::getValue()`): for code to
  which the language's member access applies (`QoreReflectionCaller::appliesMemberAccess()`: restricted code, code
  whose parse options restrict a functional domain), the object's Program must be readable
  (`QoreReflectionCaller::checkProgramAccess()`), and a member that is not public must be one that the language lets
  the code use (`checkClassElementAccess()`), of an object that the code owns (`qore_check_caller_owns_object()`);
  other code may watch any member, as it may read any member through reflection.  So `checkDataBreakpoint()`, which
  returns the value, reads no member that reflection refuses.  The first watch of an object sets its `WG_WATCHED` bit
  (counted over all Programs in `dw_watched_objs`; a check, which adds no watch, does not set it); the watch ends
  (`end_reason` `"object"`) when a comparison or an event finds the object invalid (`QoreObject::isValid()`), which
  every event of the Program checks while it has a watch of a member or a closure-bound variable (`shared_count`),
  enabled or not: `QoreDataWatchRegistry::active()`, the gate of the events, counts them.

The path is applied to the value at each comparison.  Hashes and lists are copy-on-write values with no identity, so
the watch follows the variable: after `h2 = h; h.a = 1`, a watch of `h.a` stops and nothing is reported for `h2`.  A
path that reaches no element (an index after the end of a list, a key of a value that is not a hash, a member of an
object) gives no value; the members of objects are never read, so no user code runs.

## Snapshot and comparison

- The snapshot is a copy (`dw_snap_copy()`): hashes and lists are copied recursively, keeping their types, and an
  object is replaced by a weak reference.  A copy, not a reference: a reference would make the next write of the
  container copy it, which changes the identity that weak references to the container see; a weak reference keeps an
  object's identity without extending its life.
- The comparison (`dw_snap_equal()`) is a hard comparison: same type and value; hashes (with the same type, any key
  order) and lists element by element; an object by identity (with the weak reference of the snapshot).  It is exact,
  of the whole value.  Therefore a watched value can have at most `QORE_DATA_BREAKPOINT_MAX_ELEMENTS` (100000)
  elements and keys in all, or the watch's `max_elements`: `DataWatchCount` counts them recursively as the snapshot
  is copied, and abandons the copy past the limit.  A larger value is refused when the watch is added; a change to a
  larger value is reported once (with the old value as the last snapshot), and then the watch ends (`end_reason`
  `"size"`).  Enabling a watch whose value is larger is refused (the snapshot of a global variable, a closure-bound
  variable or a member is taken then), and a snapshot that the thread of a local variable takes at its next event
  that finds a larger value ends the watch.  `DataBreakpointInfo::elements`
  gives the count of the last snapshot.
- A hit is reported only when the value changed (`data_watch_reports()`): a write of the same value does not stop.
- The comparison reads the value with the accessors of the variables view (`Var::eval()`, which takes and releases
  the variable's read lock and returns a reference, or the slot's `eval()` in the thread of the local variable), so
  that no lvalue lock is held while the value is copied or compared.  A thread that writes the variable meanwhile
  copies the container that the comparison references (copy-on-write) and is not blocked; as with the variables view
  (`get_global_vars()`), that copy changes the identity of the container for weak references to it.
- A NaN that stays a NaN is no change, although a NaN is unequal to itself.  The snapshot's own weak references to
  objects are told apart from weak references that the value holds.

The old value given to the debugger is the snapshot: the value at the previous stop for the watch, or when it was
added or enabled.  An object in it is a weak reference, which gives the object while it exists and no value once it
was destroyed.

## Which thread compares

- **Global variables.**  A write of a watched variable (`Var::getLValueFlagged()`, `Var::removeIntern()`) calls
  `qore_data_watch_note_write()`, which records the variable in a `thread_local` set of the writing thread (eight
  entries with the Program whose code wrote them; a write that it cannot hold sets the thread's mark of overflow in
  that Program, `ThreadLocalProgramData::dbg_writes_overflow`, which makes the thread compare all the watches of
  global variables and members of the Program at its next event of the Program; the entries of the other Programs are
  kept until their own events, and each mark is freed with the thread's data in its Program).  An entry of a
  Program whose next event the thread never has (a Program deleted or no longer debugged while another Program watches
  the anchor) stays in the set while the anchor is watched; a set full of such entries makes the thread compare all
  the watches of global variables and members of each Program at each of its events, which costs time and can report
  the change of another thread as a stop of this one, but loses no change.  A mark is lost when a Program's teardown
  deletes the thread's data in it and code of the Program then runs in the thread again.  It runs while
  the variable's lock is held: it never allocates, never fails and never calls the debugger.  At the thread's next
  event, `QoreDataWatchRegistry::check()` takes the set and compares only the watches of those variables.  So the
  thread that made the change stops, not another thread that happens to step first.  A read through an lvalue (an
  element lookup) can also note the variable; it only causes a comparison, which finds no change.
- **Local variables.**  Only the thread of the variable compares them, at each of its events; its
  `ThreadLocalProgramData::dbg_data_watches` counts its watches that are in scope, enabled or not, so that the other
  threads skip them without locking the registry, and so that a frame exit ends a disabled watch too.
- **Members of objects.**  As global variables: a write of a member of an object with `WG_WATCHED` set notes the
  object in the same set.  The check of the write gate runs before the object's lock (`checkSharedChange()`, whose
  fast path is unchanged), so its cold path notes the object in the set at once
  (`qore_data_watch_note_object_write_pre()`): the thread's next event comes after the store, also when the release
  of the replaced value runs a destructor with events, whose first event stops.  The record of the write for the other
  Programs (`DataWatchPendingNote`, see below) is made only once the value is stored, so that the comparison that it
  starts finds the new value, as the note of a global variable runs under the variable's lock, which `Var::eval()`
  waits for: an lvalue's write registers it in its `AutoVLock`, whose destructor makes it after the lock is released
  (`qore_data_watch_publish_object_write()`), after the release of the replaced values; a merge does the same with its
  lock; the removal of a member with the C++ API (`takeMember()`) makes it when the function returns, and
  `setValueIntern()` after its store.  The removal of members by an lvalue that holds the object's own lock (the object
  is a member of itself), which releases that lock first (`LValueHelper::finishForCallback()`, which keeps the
  lvalue's records) and then takes the members one at a time (`takeMemberForLValue()`), registers the removals in the
  lvalue's `AutoVLock` as well, which makes one record after all of them.  A write refused by the shared-object rule
  and the deletion of the object note the write and make the record at once; a write refused by the sandboxed write
  rule (`checkSandboxedMemberWrite()`) is not noted there, as its check also runs before the stores of a merge (the
  check of the members that can bind references, and a merge that the refusal of a later member ends part-way), whose
  own note makes the record after them.  With no memory to keep the record in the `AutoVLock`, it is made at once,
  before the store: a
  comparison that it starts can find the old value, and the change is reported with the record that the writing thread
  makes at its next event (see below), or, for a writer that cannot be stopped, only with a later write.  A
  write whose gate test ran before the watch set the bit, and that stores the value after the snapshot was taken, is
  not noted: its change is found at the next write of the object or with the next comparison of the watch for another
  reason (the gate is not tested again under the object's lock, which would cost every member write).
- **Writers that cannot be stopped** (decision 3): every write of a watched anchor is also recorded by `dw_note()`
  in a process-wide lock-free ring of 64 records (`dw_foreign_ring`: anchor, Program and TID, published by its
  sequence number, `dw_foreign_seq`).  A thread with no debugger event (a thread of a Program that is not debugged
  writing an imported variable or a member of a shared object, a C++ thread, code that sets the value with the API),
  or at the events of a Program with no watch (whose events compare nothing), records it with no Program; a thread at
  the events of a Program with watches records it with that Program when the anchor enters its set, and records it
  again at its next event (which compares the set), so that the other Programs also compare the value of the later
  writes that the set did not record; it does so only while a registry other than its own has watches of global
  variables or members (`dw_others_watch()`: the process-wide count `dw_watching_registries` and the registry's own
  state, `QoreDataWatchRegistry::anchor_state`, a flag and a generation that counts its changes, both changed with the
  watched flags; the count is raised before the flag is set and lowered after it is cleared, and the state is loaded
  before and after the count, so the registry is left out of the count only when both loads give the same state with
  the flag set; otherwise the record is made, which no other Program may need), so that the writes of the Program that
  a debugger debugs alone add no records, which could make the ring overflow.  A watch counts from when it is added
  until it is removed or the Program's watches are cleared (its references to the variable or object are released
  then), also after it ended: a Program with ended watches of members that are not removed is counted, and the writes
  of the other Programs with watches add records for it.  The test is made when the write is noted, while the thread
  runs the code of its Program, also for a record that is made after the store, which reads nothing of the Program
  then (the lvalue can have left the Program of a reference that it was reached through, which can be deleted then); a
  Program that adds its first such watch between the test and the store gets the record when the thread records its
  writes again at its next event of the writing Program, if the thread has one (it does not when it ends first, the
  debugger is detached, or the Program's watches are removed or disabled first; then the change is seen only with a
  later write).  A write that the set cannot hold is recorded with the writer's Program whether or
  not another Program watches, as it is not recorded again.  A record stores the address of its Program, compared
  only: a record of a deleted Program whose address a new Program got is taken by that Program as its own, and left to
  a thread that never compares it.  Each registry keeps the last sequence number it processed
  (`foreign_seen`); an event of
  any debugged thread of the Program compares the watches of the anchors recorded by other Programs' code or with no
  Program (all watches of global variables and members if more records than the ring keeps were missed), and reports
  their changes without stopping: `QoreDebugProgram::onDataBreakpointForeignChange()` with hits whose `foreign` is
  true and whose `writer_tid` is the writer's TID.  A record of its own Program is left to the writing thread, which
  compares it at its next event and stops; so a thread that runs the code of a Program writes as a foreign writer for
  every other Program that watches the anchor, also one that it runs the code of next.  A slot can be taken again by
  the writer 64 records later: the fields are stored with release ordering after the sequence number is taken, and the
  reader loads them with acquire ordering and then the sequence number of the ring again, so a record read while it
  was overwritten is treated as an overflow.
- **`thread_local` variables.**  Every thread of the Program compares its own value at each of its events, with its
  own snapshot; nothing is noted in the stores (see below).
- **Overflow.**  A registry that missed more records than the ring keeps compares all its watches of global variables
  and members as foreign changes at that event: a change that a thread of the Program made and that it has not compared
  yet at its own next event can then be reported as a foreign change by another thread of the Program, which does not
  stop, and the writing thread does not stop for it.

## Scope of a local variable, an object and a closure-bound variable

A watch ends (it is "expired": `DataBreakpointInfo::active` is `False`, it never stops again and cannot be enabled;
`end_reason` gives why, and `last_value` the last snapshot, which `DebugProgramControl` sends in its `removed` event)
when the object of a member is deleted (`"object"`), when only the watch holds a closure-bound variable
(`"closure"`), when the value grows beyond its maximum (`"size"`), and, for a local variable (`"scope"`), when:
- its frame exits: `dbgFunctionExit()` expires the watches of the thread whose frame depth is at least the frame
  count of the stack, as the frame boundary of the function is still on the stack then
  (`QoreDataWatchRegistry::frameExit()`);
- a comparison finds that the slot is no longer on the stack, that it holds another declaration, or that the frame
  count is below the depth of the frame;
- the thread's data in the Program is deleted (`ThreadLocalProgramData::del()` calls `dropThread()`), so the
  registry never keeps the address of freed thread data.

The thread tells the debugger which watches ended at a frame exit or a comparison
(`ThreadLocalProgramData::dbgDataBreakpointsExpired()` → `QoreDebugProgram::onDataBreakpointExpired()`, Qore
`DebugProgram::onDataBreakpointExpired()`), with no lock held and without stopping; the exceptions of the callback are
ignored, as the debugged code does not stop there.  `frameExit()` and `check()` return the IDs of the watches that
ended then (`expire()` returns true only for a watch that ends now), so a watch is reported once.  A watch that ends in
`dropThread()` is not reported: the thread's data is being deleted, and the debugger is not called there; a client
finds it with `active` false (`DebugProgramControl` removes such watches when it lists them).

A slot of a block-scoped variable whose block has exited (`block_cleared`) is not compared until the block is entered
again.  The last change of a local variable before its scope ends is not seen, as no event runs between the change
and the release of the slot; a hook at the end of each scope would cost on every block exit.

## `thread_local` variables

A `thread_local` variable has a value of its own in each thread (`ThreadData::tlvmap`, by the serial of the
variable), which only that thread changes: a reference to the variable, a closure that uses it and the code of
another Program that imports it all reach the value of the thread that runs them.

**Model: every thread.**  A watch observes the value of every thread of the Program, not that of one thread selected
in the debugger.  The events of the protocol already carry the thread (the stop is a stop of a thread, and every
client shows its TID), so a hit needs nothing more; a watch of one thread would have to be given a thread, which
`program/<id>/databreakpoint//create` and the API have no thread for, and which would leave unseen the threads that
start after the watch was added.  So:
- each thread compares its own value with its own snapshot (`Watch::tl_snaps`, by the thread's
  `ThreadLocalProgramData`) at each of its events, and a thread whose value changed stops, with the old value of its
  own snapshot; the threads do not see each other's values, and no lock is taken in the stores;
- no change of a `thread_local` value is foreign: a thread's value is changed only by the thread, so a change that it
  made in the code of another Program that imports the variable (debugged or not), with the API, or in code that is
  not debugged, is found at its next event of the watching Program, where it stops, once the thread has a snapshot
  (see below); a change in another thread is a change of that thread's own value, and only stops that thread;
- the value is read with `Var::evalThreadValueIfAny()` (`find_thread_local_lvalue()`), which gives no value to a
  thread that has none, without giving it one: a thread that has none reads no value, which is the value that it would
  get (a new value of a thread is never assigned);
- a thread takes its first snapshot at its first event of the Program after the watch was added or enabled (or when a
  debugger callback that it ran returns: `dbgDataBreakpointsResync()`), without a comparison, as a local variable's
  thread does when its watch is enabled from another thread; so a change made between the addition or enabling of the
  watch and that event is not seen: in the same statement for a thread that runs the code of the Program, and for
  any time for a thread that is blocked or runs other code (of another Program, also one that imports the variable,
  or code that is not debugged) until its next event of the Program;
- a watch added in a thread that runs the code of the Program (`findThreadVarDataIfEntered()`: a debugger callback of
  a stopped thread, `thread/databreakpoint/create`) takes the snapshot of the value of that thread then, checks its
  number of elements, and anchors a path through an object at the member of the object in that value, as for a global
  variable; added in another thread (the thread of a debug server: `program/<id>/databreakpoint//create`), the
  runtime reads no value and gives no value to that thread (but `DebugProgramControl`'s check of the target reads
  the variable with `ProgramControl::getGlobalVariable()`, which, as any read, gives the server's thread a value of
  its own, empty, so that check finds no path to check), the path is kept as it is, applied to the value of each
  thread at its comparisons (where an object on it gives no value), and `elements` is 0 until a thread takes a
  snapshot;
- `DataBreakpointInfo::last_value`, `elements` and `tid` are those of the last snapshot taken in any thread (the
  `removed` event of a watch that ends for its size gives the old value of the thread whose value grew), and
  `threads` gives the number of threads with a snapshot; enabling the watch again makes every thread take a new
  snapshot at its next event; a value with more elements than the watch allows ends the watch for all threads (a
  thread whose first snapshot finds such a value ends it without a stop, and the last value stays that of the last
  snapshot of another thread, as for a local variable whose thread takes its snapshot when it is enabled).

**End of a thread.**  A thread's snapshots are dropped when its data in the Program is deleted
(`ThreadLocalProgramData::del()` → `dbgDropDataWatches()` → `QoreDataWatchRegistry::dropThread()`, which erases the
entries of the thread in all `thread_local` watches), so no watch keeps the address of freed data, which the data of a
thread that starts later can take.  `dbgDropDataWatches()` does so when the registry has a `thread_local` watch
(`tl_count`, which counts them from when they are added until they are removed, ended or not; it is raised under the
registry's lock before a thread can see the watch and add an entry of its own, and the entries of a watch are freed
with it).  The snapshots of a watch never refer to the value of the thread: they are copies.  The values of a thread
are released before its data is deleted, by the thread (`ThreadData::releaseThreadLocalVars()`), and their
destructors can run events; while the thread releases them (`thread_local_vars_finalizing()`, also between the tasks
of a pool worker that clears its values: `clear_all_program_thread_local_data()`), the thread compares no
`thread_local` watch, as the release is not a change that the code made: a thread that ends does not stop for it, and
a pool worker's next event after the release reports the change of its value from the value of its last task (its
snapshot stays).  The variable itself outlives the watch: the watch holds a reference to it, and the watches of a
Program are removed when it leaves its debugger, before its teardown clears its variables
(`qore_program_private::waitForTerminationAndClear()`), so the reference does not change when the values of the
threads are released (`Var::clearLocal()` releases them all when no other Program imports the variable: it counts
the importers, `Var::tl_importers`, not the references, so the reference of a watch added while the Program leaves
its debugger, which `addDataBreakpoint()` then removes, does not keep the values of the threads past the Program).

**Execution modes.**  Nothing is lowered differently: the comparison runs at the debugger events, which run in every
mode while a debugger is attached (the AST and IR interpreters, JIT and tiered code, AOT code through
`qore_rt_dbg_step()`), and reads the value that the stores of every mode write (`QoreLValue` of the thread, through
`qore_rt_store_thread_local*()` in native code).  The writes of `thread_local` variables are not changed.

## Stop delivery

`ThreadLocalProgramData::dbgDataBreakpoints()` runs at an event when the gate is open and the thread is neither stopped
nor detached.  If `check()` returns hits, it stops the thread as `dbgStep()` does (the run state is
`DBG_RS_STOPPED` during the callback, and a guard restores the previous one if the callback ends with a C++
exception), calls `qore_program_private::onDataBreakpoint()` → `qore_debug_program_private::onDataBreakpoint()` →
`QoreDebugProgram::onDataBreakpoint()`, and applies the run state that the callback returns.  Several watches that
changed before one event give one stop with all the hits.  The step or breakpoint stop of the same statement follows
it, according to that run state; a detach requested by the callback skips the rest of the event.

An error of the comparison (an allocation error, `STACK-LIMIT-EXCEEDED` for deeply nested containers) is raised to
the code at the event, after an exception that the event already has.

## Thread safety and lifetime

- The watched flag of a `Var` is counted over the watches of all Programs (an imported variable can be watched by
  several), in a global map (`dw_watched_vars`, whose lock has a fork handler): the first watch sets it and the last
  one clears it, with the variable's write lock held.  It stays set while a watch exists, also when the watch is
  disabled.
- The registry's lock is made usable again in a child process created with `fork()`
  (`QoreDataWatchRegistry::fixupAfterFork()`, as the other leaf locks of the Program).
- A thread's set of written variables is shared by the Programs: an event compares the variables that the thread
  wrote at the events of its Program, and keeps those that it wrote at the events of another Program for that
  Program's events.
- With a watch of a member or a closure-bound variable, every event of every thread of the Program takes the
  registry's lock and walks the watches (and, for a watch of a closure-bound variable, the thread's stack of closure
  variables), as does every event of a Program with watches while a foreign record is pending.  This costs only with a
  debugger and such a watch, and is a point of contention for the Program's threads.
- A watch can be added, enabled, disabled and removed while the threads of the Program run.  Enabling a watch of a
  global variable takes the snapshot then; a watch of a local variable is enabled with no snapshot, which its thread
  takes at its next event (no other thread reads the local variables of a thread).  A write that races with an enable
  can be missed or reported once.
- A Program has one debugger, the one that was added last, and each watch belongs to the attachment of the
  debugger that added it (`Watch::owner`, `qore_program_private::dbg_attachment`: a number for each attachment, so that
  a debugger that is attached again starts anew).  The watches of a debugger are cleared when the Program leaves
  it (`qore_debug_program_private::removeProgram()` and `removeAllPrograms()`), which also happens when the Program is
  deleted, and when another debugger replaces it (`addProgram()`); the registry's destructor clears all.  A debugger
  that was replaced therefore never clears the watches of the one that replaced it, whichever of them leaves first.
  `addDataBreakpoint()` checks after adding a watch that the debugger still debugs the Program, and removes the watch
  otherwise, so that a watch never outlives its debugger; a debugger that was replaced has no access to the watches.

## API

- C++ (include/qore/QoreDebugProgram.h, `QORE_HAS_DEBUG_PROGRAM_DATA_BREAKPOINTS`):
  `QoreDebugProgram::addDataBreakpoint()`, `removeDataBreakpoint()`, `setDataBreakpointEnabled()`,
  `getDataBreakpoints()`, and the virtuals `onDataBreakpoint()` and `onDataBreakpointExpired()`, appended after
  `onWarning()` (the latter is the last virtual of the class), whose defaults do nothing.
- Qore (lib/QC_DebugProgram.qpp): the `DebugProgram` methods `addDataBreakpoint()`, `removeDataBreakpoint()`,
  `setDataBreakpointEnabled()`, `getDataBreakpoints()` and the non-abstract `onDataBreakpoint()` and
  `onDataBreakpointExpired()`; the hashdecls `DataBreakpointTarget`, `DataBreakpointHit` and
  `DataBreakpointInfo`.  The methods are in the `DEBUGGER` domain of
  the class, so the builtin domain table of the qcc format fingerprint is unchanged.
- Only the `write` access type is supported: reads have no common point to detect them and leave no trace to compare;
  `read` and `readWrite` raise `DATA-BREAKPOINT-ERROR`.

## Decisions of the design's open questions

Each one is in one place:
- granularity, the next event after the change: the events call `QoreDataWatchRegistry::check()`;
- change only, not any write: `data_watch_reports()`;
- writers with no debugger event are not stopped; their changes are reported without a stop at the next event of
  any debugged thread: `dw_note()` and `dw_note_foreign()`, and the foreign records in
  `QoreDataWatchRegistry::check()`;
- the last change of a local variable before its scope ends is not seen: `QoreDataWatchRegistry::frameExit()`; the
  `removed` event carries the last snapshot (`DataBreakpointInfo::last_value`);
- exact comparisons of whole containers, with at most 100000 elements and keys or `max_elements`: `dw_snap_equal()`
  and `DataWatchCount`;
- the members of objects use the `WG_WATCHED` bit of `qore_object_private::write_gate`;
- write access only: `dw_check_access()`.

## Protocol (DebugProgramControl) and clients

`DebugProgramControl` keeps the data breakpoints in the registry of the debugged Program and its own metadata in
`dataBkpts` (by ID: the Program, the description of the target, the frame of a local variable as the client gave it);
all clients share them.  The targets use the `root` (`{"local": name}` or `{"global": name}`) and `path` of
`thread/variable/get`.

- Commands (qlib/DebugProgramControl.qm, see the `dc_data_breakpoints` section of its docs):
  `thread/databreakpoint/create` and `thread/databreakpoint/info` run in the stopped thread (`handleInterrupt()`), as
  a local variable is looked up in a frame of the current thread: the frame is the client's frame plus `frameOffset`,
  counted from `handleInterrupt()`, and `createDataBreakpoint()`/`getDataBreakpointCheck()` add one for each method they
  are called through, so they must be called directly from `handleInterrupt()`.
  `program/<id>/databreakpoint//create` adds a global variable at any time; `program/[<id>]/databreakpoint/...`
  `list`, `delete`, `enable` and `disable` work with the ID alone (`findDataBreakpointProgram()`).
- `info` checks a target with `DebugProgram::checkDataBreakpoint()`, which makes all checks of the runtime
  (thread-local and AOT-native variables, frames, objects, the number of elements) without adding a data breakpoint,
  and gives the kind and the number of elements, which the description shows (`"h (3 elements)"`);
  `DebugProgramControl` refuses access types other than `write` and a list index given to an object.
- Conditions and hit conditions are kept in `dataBkpts` (`condition`, `hitCondition`, `hits`): the `create` commands
  take `condition`, `hitCondition` and `maxElements`, and `program/[<id>]/databreakpoint/<id>/condition|hitcondition/
  get|set` change them.  The thread that found the change evaluates them (`checkDataBreakpointHit()`) with the local
  variables of its frame, as `checkBreakpoint()` does for breakpoints; a hit that does not meet them is dropped, and
  a stop with no hit left resumes.  An error of a condition keeps the hit and is sent as a console output.
- Events: `DebugEventCmd::DataBreakpoint` with `event` (`DebugDataBreakpointChange`: `create`, `delete`, `enabled`,
  `disabled`, `options`, `changed`, `removed`) and `info`; `removed` carries `reason` (by `end_reason`) and `last`;
  `changed` (a change by a writer that cannot be stopped, from `onDataBreakpointForeignChange()`, filtered by the
  conditions) carries `old`, `new`, `foreign`, `tid` (the thread of the event) and `writertid`.
  `onDataBreakpointExpired()` removes the ended watches from the registry and broadcasts `removed`;
  `listDataBreakpoints()` does the same for watches that ended without a callback (`dropThread()`).
- Stops: `onDataBreakpoint()` calls `handleInterrupt()` with `func` `"data"` (`DebugDataBreakpointFunc`) and the hits
  in `hits`: `id`, `description`, and `old`/`new`, each `{type, text, value?}`, where `value` is serialized only for a
  value that is not an object and has at most `DataBreakpointSerializeMax` elements and keys in all.
- qdbg (qlib/DebugCmdLine.qm): `watch <path>` (the command's fallback inserts `create`, or `list` without arguments),
  `watch list [all]`, `watch delete|enable|disable <id>`, `watch condition|hitcondition <id> [value]`,
  `watch max <n> <path>`; a local variable of the current frame when the current
  thread is paused (`thread/databreakpoint/create`), otherwise a global variable (`program/<id>/databreakpoint//create`).
  The events and the stop are formatted by `formatEvent()`/`formatInterrupt()` (`formatDataBreakpointHit()`).
- VS Code (qlib/VscDebugAdapter.qm): `supportsDataBreakpoints`; `dataBreakpointInfo` maps a `variablesReference` and
  `name` (a local of a frame below `VarRefBase`, the globals scope, or a child of a structured value, whose key is
  recorded by `vsc_variables` in `childKeys` or read from the debugger), or a path with a `frameId`, to a target, checks
  it with `thread/databreakpoint/info`, and returns a `dataId` that is the JSON of the target, with the thread, frame
  and stop (`stopId`, set at each stop by `setStoppedThread()`) of a local variable; `canPersist` is false.
  `setDataBreakpoints` keeps the data breakpoints of `dataId`s that were set before, creates the others (a local
  variable only at the stop of its `dataId`, as its frame number is only valid there), deletes those not in the
  request, and does not verify `read`/`readWrite` access types and invalid or foreign `dataId`s.  `condition` and
  `hitCondition` are passed to `create`, and set again for a kept data breakpoint when they changed.  A stop
  gives the reason `"data breakpoint"`, `hitBreakpointIds` of the client's data breakpoints and the old and new values
  in `text`; a `removed` or foreign `delete` event gives a `breakpoint` event (`changed`, not verified), and a
  `changed` event of a data breakpoint of the client an `output` event.
- qdbg-mcp (qlib/DebugMcpServer): `qore_debug_set_data_breakpoint` (`variable`, `thread`, `frame`, `access`,
  `condition`, `hit_condition`, `max_elements`) calls the
  commands directly (`DebugMcpSession::setDataBreakpoint()`), so that a frame can be given without selecting it;
  `qore_debug_delete_breakpoint` deletes a data breakpoint with `watch delete` when the ID is one
  (`isDataBreakpoint()`).  A stop has the reason `"data breakpoint"` and `dataBreakpoints` with the old and new
  values; the events of data breakpoints give `dataBreakpoint`, `change` and `variable`, a `removed` event also
  `reason` and `last`, and a `changed` event `old`, `new`, `foreign` and `writerTid`.

## Tests

examples/test/qore/debug/data-breakpoints/data-breakpoints.qtest (also `onDataBreakpointExpired()` at a frame exit and
for a slot that another variable takes); the protocol and the clients in
examples/test/qlib/DebugProgramControl/DebugProgramControl.qtest, examples/test/qlib/DebugCmdLine/DebugCmdLine.qtest,
examples/test/qlib/VscDebugAdapter/VscDebugAdapter.qtest and examples/test/qlib/DebugMcpServer/DebugMcpServer.qtest; the comparison with no lock held is checked with a
gate of debug builds (`dbg_arm_data_breakpoint_gate()`, `dbg_wait_data_breakpoint_gate()`,
`dbg_release_data_breakpoint_gate()`), which stops a comparison after it has read the value, while another thread
writes the variable.

