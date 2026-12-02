# Debugger data breakpoints (qore#5565)

A data breakpoint ("watch") stops the thread that changes a watched value.  This file describes the mechanism in
libqore: the registry, the detection at the debugger events, the marking of the threads that write watched global
variables, and the API; and the protocol of `DebugProgramControl` with its clients (DAP, qdbg, qdbg-mcp).  Object
members are not covered yet (see "Not implemented" at the end).

## Principle: detect at the debugger events, not in the stores

A watched value is compared with a snapshot at the debugger events of a thread:
`ThreadLocalProgramData::dbgStep()`, `dbgFunctionExit()` and `dbgException()` (lib/QoreProgram.cpp).  These events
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
  A `thread_local` variable, whose writes take no lock, is never watched.
  `Var::removeIntern()` (`delete`/`remove` of a global variable), which tests no flag otherwise, tests the watched
  bit (one load and branch): the only exception to +0.
- A debugger with no watch: one relaxed load per event (`QoreDataWatchRegistry::active()`).
- With watches: at each event of a thread that wrote a watched global variable, or that owns watches of local
  variables, one comparison per such watch.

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
  reference to that `Var`.  `thread_local` variables and the process-information variables withheld from the
  debugger are refused.
- **Local variable.**  Looked up in a frame of the current thread, counted as for `get_local_vars()`
  (`ProgramThreadCountContextHelper::getContextFrame()`); the frame must be a frame of the Program.  The anchor is
  the thread's `ThreadLocalProgramData`, the position of the slot (block and index on the thread's stack of local
  variables), the declaration (`LocalVar*`) and the depth of the frame (the frame count of the stack in the frame).
  Closure-bound variables and the variables that AOT native code keeps in its own storage are refused.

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
  of the whole value, with no limit on the size of containers.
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
  entries, then an overflow flag that makes the thread compare all the watches of global variables).  It runs while
  the variable's lock is held: it never allocates, never fails and never calls the debugger.  At the thread's next
  event, `QoreDataWatchRegistry::check()` takes the set and compares only the watches of those variables.  So the
  thread that made the change stops, not another thread that happens to step first.  A read through an lvalue (an
  element lookup) can also note the variable; it only causes a comparison, which finds no change.
- **Local variables.**  Only the thread of the variable compares them, at each of its events; its
  `ThreadLocalProgramData::dbg_data_watches` counts its watches that are in scope, enabled or not, so that the other
  threads skip them without locking the registry, and so that a frame exit ends a disabled watch too.
- **Writers with no debugger event of the Program** (a thread of another Program writing an imported variable, a C++
  thread, code that sets the variable with the API) are not stopped and not reported: the change is reported by the
  next comparison of the watch in a thread of the Program, which happens when such a thread writes the variable.

## Scope of a local variable

The watch of a local variable ends (it is "expired": `DataBreakpointInfo::active` is `False`, it never stops again
and cannot be enabled) when:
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
- A thread's set of written variables is shared by the Programs: an event compares the variables that its Program
  watches and keeps the others, which another Program watches, for that Program's events.
- A watch can be added, enabled, disabled and removed while the threads of the Program run.  Enabling a watch of a
  global variable takes the snapshot then; a watch of a local variable is enabled with no snapshot, which its thread
  takes at its next event (no other thread reads the local variables of a thread).  A write that races with an enable
  can be missed or reported once.
- The watches of a Program are cleared when the Program leaves its debugger
  (`qore_debug_program_private::removeProgram()` and `removeAllPrograms()`), which also happens when it is deleted,
  and in the registry's destructor.  `addDataBreakpoint()` checks after adding a watch that the Program is still a
  debug target of the debugger, and removes the watch otherwise, so that a watch never outlives the debugger.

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
- writers with no debugger event are not stopped and not reported: `qore_data_watch_note_write()` notes the writing
  thread only;
- the last change of a local variable before its scope ends is not seen: `QoreDataWatchRegistry::frameExit()`;
- exact comparisons of whole containers: `dw_snap_equal()`;
- write access only: `dw_check_access()`.

## Protocol (DebugProgramControl) and clients

`DebugProgramControl` keeps the data breakpoints in the registry of the debugged Program and its own metadata in
`dataBkpts` (by ID: the Program, the description of the target, the frame of a local variable as the client gave it);
all clients share them.  The targets use the `root` (`{"local": name}` or `{"global": name}`) and `path` of
`thread/variable/get`.

- Commands (qlib/DebugProgramControl.qm, see the `dc_data_breakpoints` section of its docs):
  `thread/databreakpoint/create` and `thread/databreakpoint/info` run in the stopped thread (`handleInterrupt()`), as
  a local variable is looked up in a frame of the current thread: the frame is the client's frame plus `frameOffset`,
  counted from `handleInterrupt()`, and `createDataBreakpoint()`/`checkDataBreakpoint()` add one for each method they
  are called through, so they must be called directly from `handleInterrupt()`.
  `program/<id>/databreakpoint//create` adds a global variable at any time; `program/[<id>]/databreakpoint/...`
  `list`, `delete`, `enable` and `disable` work with the ID alone (`findDataBreakpointProgram()`).
- `info` checks a target by adding and removing a data breakpoint at once, without an event, so that the runtime makes
  all of its checks (thread-local, closure-bound and AOT-native variables, frames); `DebugProgramControl` refuses a
  path through an object itself (the runtime would accept it and never stop) and access types other than `write`.
- Events: `DebugEventCmd::DataBreakpoint` with `event` (`DebugDataBreakpointChange`: `create`, `delete`, `enabled`,
  `disabled`, `removed`) and `info`; `removed` carries `reason`.  `onDataBreakpointExpired()` removes the ended
  watches from the registry and broadcasts `removed`; `listDataBreakpoints()` does the same for watches that ended
  without a callback (`dropThread()`).
- Stops: `onDataBreakpoint()` calls `handleInterrupt()` with `func` `"data"` (`DebugDataBreakpointFunc`) and the hits
  in `hits`: `id`, `description`, and `old`/`new`, each `{type, text, value?}`, where `value` is serialized only for a
  value that is not an object and has at most `DataBreakpointSerializeMax` elements and keys in all.
- qdbg (qlib/DebugCmdLine.qm): `watch <path>` (the command's fallback inserts `create`, or `list` without arguments),
  `watch list [all]`, `watch delete|enable|disable <id>`; a local variable of the current frame when the current
  thread is paused (`thread/databreakpoint/create`), otherwise a global variable (`program/<id>/databreakpoint//create`).
  The events and the stop are formatted by `formatEvent()`/`formatInterrupt()` (`formatDataBreakpointHit()`).
- VS Code (qlib/VscDebugAdapter.qm): `supportsDataBreakpoints`; `dataBreakpointInfo` maps a `variablesReference` and
  `name` (a local of a frame below `VarRefBase`, the globals scope, or a child of a structured value, whose key is
  recorded by `vsc_variables` in `childKeys` or read from the debugger), or a path with a `frameId`, to a target, checks
  it with `thread/databreakpoint/info`, and returns a `dataId` that is the JSON of the target, with the thread, frame
  and stop (`stopId`, set at each stop by `setStoppedThread()`) of a local variable; `canPersist` is false.
  `setDataBreakpoints` keeps the data breakpoints of `dataId`s that were set before, creates the others (a local
  variable only at the stop of its `dataId`, as its frame number is only valid there), deletes those not in the
  request, and does not verify `read`/`readWrite` access types, conditions and invalid or foreign `dataId`s.  A stop
  gives the reason `"data breakpoint"`, `hitBreakpointIds` of the client's data breakpoints and the old and new values
  in `text`; a `removed` or foreign `delete` event gives a `breakpoint` event (`changed`, not verified).
- qdbg-mcp (qlib/DebugMcpServer): `qore_debug_set_data_breakpoint` (`variable`, `thread`, `frame`, `access`) calls the
  commands directly (`DebugMcpSession::setDataBreakpoint()`), so that a frame can be given without selecting it;
  `qore_debug_delete_breakpoint` deletes a data breakpoint with `watch delete` when the ID is one
  (`isDataBreakpoint()`).  A stop has the reason `"data breakpoint"` and `dataBreakpoints` with the old and new
  values; the events of data breakpoints give `dataBreakpoint`, `change` and `variable`.

## Tests

examples/test/qore/debug/data-breakpoints/data-breakpoints.qtest (also `onDataBreakpointExpired()` at a frame exit and
for a slot that another variable takes); the protocol and the clients in
examples/test/qlib/DebugProgramControl/DebugProgramControl.qtest, examples/test/qlib/DebugCmdLine/DebugCmdLine.qtest,
examples/test/qlib/VscDebugAdapter/VscDebugAdapter.qtest and examples/test/qlib/DebugMcpServer/DebugMcpServer.qtest; the comparison with no lock held is checked with a
gate of debug builds (`dbg_arm_data_breakpoint_gate()`, `dbg_wait_data_breakpoint_gate()`,
`dbg_release_data_breakpoint_gate()`), which stops a comparison after it has read the value, while another thread
writes the variable.

## Not implemented

- Object members (a `WATCHED` bit in the object's write gate), closure-bound variables, `thread_local` variables
  (they need a snapshot per thread), conditions and hit counts, and the reporting of writers with no debugger event.
