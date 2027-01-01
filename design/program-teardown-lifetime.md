# Program teardown and shared-class lifetime

How a `Program` that is deleted keeps the code and data of its classes valid for the other Programs and threads
that use them, and where the teardown can still wait for ever.  The code is in `lib/QoreProgram.cpp`
(`qore_program_private::waitForTerminationAndClear()`), `include/qore/intern/QoreClassIntern.h`,
`lib/QoreClass.cpp`, `lib/thread.cpp` and `lib/QoreJIT.cpp`.

## Teardown sequence

`waitForTerminationAndClear()`:

1. waits, under `plock`, for every thread in the Program to leave it (`waitForAllThreadsToTerminateIntern()`);
2. runs the cleanup callback (`qore_call_program_cleanup_callback()`, which cancels the Program's asynchronous I/O)
   outside `plock` and before `ptid` is set: the callback delivers results through dispatcher threads that enter
   the Program, and `incThreadCount()` refuses every thread but the tearing-down one once `ptid` is set;
3. sets `ptid` under `plock` and waits again for every thread in the Program to leave it: threads can enter it
   while the callback runs (the dispatcher threads, a thread calling a call reference into the Program, a method of
   a class of the Program called from a Program sharing the class); no thread but this one can enter it afterwards,
   except a thread that is in it, whose nested calls into it the teardown waits for as well
   (`qore_program_private::canEnterIntern()`);
4. deletes the objects of its own classes that its constants hold and that something else holds too (#6791), then
   the objects that only its constants hold (qore#8590), while all of its data is there; this comes after the cleanup
   callback and after `ptid` is set, so only this thread runs then;
5. deletes the data: thread resources, the exec-class object, saved objects, opaque targets, local and global
   variables, then the constants, the namespaces (which release the values of the static class variables, see
   below), the code.

A destructor that runs in step 5 can add declarations to the Program by loading a module, so no iterator over the
variables or the namespaces is held while a value is released: `GlobalVariableList::clearAll()` and the namespaces kept
with `retained_ns` are visited by index, and `QoreNamespaceList::clearData()` uses `QoreTeardownIteration`, which starts
again when the map has changed (the classes are in a `std::map`, whose iterators stay valid).  At most
`QORE_MAX_TEARDOWN_ADDITIONS` declarations added meanwhile are visited, so that the teardown ends (qore#9792,
`examples/test/qore/misc/release-at-teardown/ProgramTeardownAdditions.qtest`).

The application registry and the module options are process-wide and outlive the script's Program.  When the process
ends with a Program (`endsProcess()`), its teardown therefore calls `qore_release_stored_objects()` after the variables,
whose destructors can read these stores, and before the constants, which the destructors run by it can read: each value
that is or can hold an object is taken out under the store's lock and released without it, and the other values stay
until `qore_cleanup()` deletes them; a list or hash without an object in it, at any depth, stays (`needs_scan()`).
`~QoreProgramHelper()` ends the process for this purpose: it runs the exit hooks and waits for all threads of the
library, so a host that ends one helper while it still uses another Program loses the objects in both stores.
`qore_cleanup()` calls it too, before the user modules are deleted, for objects stored later and for hosts that embed
the library (qore#9830, `examples/test/qore/misc/release-at-teardown/ExitStoredObjects.qtest`).

If a foreign thread is still in the Program, `waitForTerminationAndClear()` returns after step 1 (`leave`) and
deletes nothing, so that the data that the thread uses stays valid: the destructors of the objects that the
constants hold do not run then either (before qore#8590, the constants were cleared before that return).

The constants outlive every destructor run by the release of the variables: the code refers to a constant whose
value is made at run time (`RuntimeConstantRefNode`, which holds the `ConstantEntry`), and a destructor that read
such a constant after the constants were cleared read a freed entry (qore#8590,
`examples/test/qore/vars/constant-teardown-destructors.qtest`).  The constants are released after the variables, but
the objects that they hold are destroyed when they were before qore#8590, before the variables, as far as that can be
told:
- the objects of the Program's own classes that the constants hold and that something else holds too are deleted
  first (#6791; `collectOwnedConstantObjects()` visits the constants' lists and hashes, and
  `deleteOwnedConstantObjects()` deletes them; `module-teardown.qtest` checks the order).  This rule deletes such an
  object also while a variable still holds it, directly or through a list (before and after qore#8590);
- then the objects that only the constants hold, which releasing the constants first destroyed: their destructors see
  the values of the global and static class variables and can assign them (`deleteConstantOnlyObjects()`).
  `QoreConstantOnlyObjectFinder` visits the constants' values as a graph (their lists, hashes, closures and the
  closures' captured variables, and the objects in them) and counts, for each node, the references that the
  constants and the visited nodes hold to it; a node with more references is held from outside (by a variable, a
  thread, an object's member), and so is every node that it holds.  An object that nothing outside holds that way is
  held only by the constants.  The reference count of an object alone cannot tell it: a list, hash, closure or
  captured variable that holds it can be held by a variable too (`teardown.q` has an object in a constant's list held
  by a global, the receiver of a constant's closure held by a class static variable, and a captured variable that a
  constant's closure shares with a closure held by a global, whose destructors run after a top-level local reads
  them).  The receiver of a closure is not visited, as the closure holds it with a weak reference.  The members of
  the objects are not visited either: an object that only such an object holds besides the constants is found after
  that object has been deleted, so the deletion is repeated until no object is found (`teardown.q`'s
  `PairOuter`).  The destructors that a deletion runs can store an object found with it elsewhere, such as in a
  variable, before it is deleted: an object whose reference count has risen since it was found is not deleted, and
  the next search looks at it again (`teardown.q`'s `HandA`).  The constants and the containers that they hold do
  not change meanwhile: a constant is not an lvalue, and an lvalue that takes a copy of a constant's list or hash
  shares it, so that a write to it copies it first; the count is therefore exact for an object that only they hold.
  A captured variable of a constant's closure can change, and a destructor can move an object out of it into a
  variable, which leaves the object's count as it was.  An object that a captured variable holds, directly or through
  other nodes, is therefore deleted only while no destructor has run since the search (`teardown.q`'s `Mover`;
  qore#8792): the thread counts the destructors that it starts (`qore_thread_destructor_runs()`), and deleting an
  object runs no other code, so a search deletes all such objects whose deletions run no destructor, and the
  teardown takes as many searches as the deletions that run one (`constant-teardown-scaling.qtest`).  An object
  being destroyed is not found, so that the searches end.  A pseudo-method call reference (`\l.size()`) holds its
  list or hash, and is visited (`teardown.q`'s `SizeRef`; qore#8792).  An object that only the constants hold through
  a holder that the finder does not visit (an opaque value, or a reference to an lvalue) is destroyed when the
  constants are released, after the variables; a method call reference (`\o.m()`) holds its object only weakly.  The
  objects that a search finds are deleted in the order of their first visit.  The destructor of a variable's object
  that reads an object that only a constant holds finds it deleted (`OBJECT-ALREADY-DELETED`), where it could
  crash the process before qore#8590.
The deleted objects stay in the constants until the constants are released.  `del()` keeps the same order for a
Program that never ran `waitForTerminationAndClear()`.

Releasing the constants runs the destructors of the objects whose last reference they hold: those that something else
held until the variables were released, and those that the finder above does not see.  Such a destructor can read a
constant as well, also one released before it, so the entries of the constants are deleted only after all of their
values are released (`ConstantReleaseList`, which `ConstantList::clear()` moves the values and the entries to): a
constant released before reads as no value (`ConstantEntry::released`; no initializer runs for it, such as the first
read of a lazily initialized AOT constant), never as a freed entry; so does a path into the value of a released
constant (a key, member or element of it, `RuntimeConstantPathRefNode` in AOT code).  Code compiled ahead of time
resolves a reference to a constant by name when the code first runs, where the other execution modes hold the entry
from the parse: the release list keeps the entries of the cleared lists by name until it deletes them, and the Program's
teardown makes it the Program's `const_release_list`, which `qore_aot_resolve_constant_path_value()` searches for a
name that the namespaces and classes no longer have; a reference that first runs then finds the same entry as the
other modes, with the same result (`FirstReader` in `constant-teardown-destructors/teardown.q`).  The Program calls
`releaseValues()` before clearing thread data but keeps the entries and the index until it has cleared both the
family's data and the Program's own thread data.  A destructor run by that cleanup can still read a shared constant
such as `stderr`, while a released constant still reads as no value (`ThreadReader` and `WarmReader`, #9826).
An entry shared with another Program keeps a reference from the release list while it can be found, as the other
Program can release it at any time.  The namespaces deleted with `QoreNamespace::clear()` and `purgeAll()` release their
constants in the same way, but no Program searches their release list.

A thread that deletes a Program it runs code in does not wait for itself: `deferDerefIfRunning()` keeps the
reference, and the thread runs the teardown when it leaves the Program's code (`decThreadCount()`).
`waitForAllThreadsToTerminateIntern()` discounts all of the calling thread's entries (`tidmap[tid]`), so a
teardown that runs while the thread is still in the Program (nested in its code) does not wait for itself.

A thread's Program context (`td->current_pgm`, `td->tlpd`, the Program of its `RuntimeConfig`) and its runtime
location are valid only while the thread holds the Program's thread count.  A thread started with the `background`
operator has its Program as its context from its registration and holds its count until `BGThreadParams::del()`;
`op_background_thread()` calls `leave_background_thread_program()` before that, as
`ProgramThreadCountContextHelper::restoreContext()` restores the outer Program context before it releases the count
(the runtime location, which the scoped location helpers restore for a nested context, is reset with it), so the
thread's teardown (`end_thread_data()`, which runs the destructors of its thread-local data) runs in no Program of its
own, as a thread started with `q_run_thread()` does, while the Program can be deleted (qore#6629).  Every other
thread end that frees thread data (`q_run_thread()` and its users, foreign and reserved foreign threads, the signal
thread, the main thread) has no Program context then either, as only a `background` thread is registered with one;
so a destructor that such a teardown runs enters its class's Program with a counted entry, which the Program's
deletion waits for or refuses once `ptid` is set, and runs no code of a deleted Program (qore#7012; a fork child
abandons the other threads' data without running it).  The values of the exceptions of the thread's code, of its
resource handlers and of the exit handler are destroyed before that, while the thread still holds its Program's count
(qore#9699).

From step 3 on, the release of the Program's values has a bound of its own (`QoreReleaseBound` with
`RB_PROGRAM_DELETION`, the deleting thread's current bound until the deletion returns; a nested deletion has its own,
and the bounds below it count its stores too):
the loops that release values the code can store again (`clearProgramThreadData()`, `freeFamilyThreadData()`,
`purge_pgm_thread_resources()`) release them in passes of it, and the code of a Program that stores new values in too
many passes is refused (see `design/release-loop-bounds.md`).

The governed code that the deletion of a Program that a sandbox governs runs shares one budget of each limit of the
Program's sandboxes, its own and its creator's (`QoreProgramDeletionBudgetScope`, qore#9751):
- the budgets are started when the release of the values starts, captured (`QoreSandboxBudgetStack::captureOwner()`)
  and left at once; the scope is the thread's innermost deletion (`ThreadData::deletion_budget`) until the deletion
  returns;
- each entry into a Program that one of these sandboxes governs (`enterSandboxBudgets()`) attaches the budgets of the
  innermost deletion that a sandbox of the entered Program has (`attachFor()`, `QoreSandboxBudgetStack::selectFor()`),
  before the entry's own budgets would be started, so that none is started for these sandboxes; they are left with
  the entry;
- the code of other Programs that the deletion runs runs without them: the destructor of an object of the deleting
  code that the Program held runs to its end; the governed code that host code calls is under the deletion's budgets
  again;
- the destructors of an object with sandbox provenance run in two parts (`QoreObjectDestructorBudgets`, created in
  `qore_class_private::execDestructor()` right after the provenance helper, and entered for each class that has a
  destructor or whose default destructor releases its private data, `hasDestructorPart()`, also in
  `BCSMList::execDestructors()`):
  - the sandbox part, for the classes that a sandbox governs (`qore_class_private::isGovernedCode()`), runs under the
    budgets that the provenance started, or in a deletion of a Program of the object's sandbox under the deletion's
    budgets, which replace them (the helper's budgets are left and the deletion's attached with the helper as their
    owner): one budget, so that the end of the time by the sandbox's code is one end for the object and the deletion,
    also for a CPU limit, whose two budgets would otherwise expire one after the other;
  - the host part, for all other classes (host and builtin classes, with the release of the private data of a builtin
    class without a destructor of its own), runs under budgets that are started when its first class is entered and
    attached again for each later one: one extra limit for the object;
  - at each change, the part that ends is left and the other attached with what is left of it (the CPU time counts
    only while attached; the wall time runs on); the provenance helper leaves what is attached at the end;
  - nothing is done for an object without provenance, for a helper whose context was already in effect (the outer
    call's budget covers the destructors, as any code there), or in a trusted build; a list that cannot be allocated
    leaves the budgets as they are (the host part then shares the sandbox part's budget, which fails safe);
  - so one object's destructors have at most two limits, whatever its hierarchy, in a deletion and outside;
- the wall time counts from the start of the release; the CPU time is measured only while a governed entry has the
  budget attached;
- a budget that cannot be recorded (`QoreSandboxBudgetStack::lose()` in `enter()`) is captured as the budget of a call
  whose limits cannot be enforced, so each governed entry of the deletion raises `SANDBOX-ERROR`; a list that cannot be
  allocated leaves each entry budgets of its own, as without a deletion;
- a deletion that runs within a call of the sandbox (a budget of the manager is on the thread's stack) starts nothing:
  it is a part of that call; inside a trusted build each entry has budgets of its own.

When a budget is used up, the governed code that runs raises `SANDBOX-TIMEOUT` at its next check point; the deletion
reports it once: the destructor of a class of a Program that one of the deletion's sandboxes governs, which the deletion
would run afterwards, is skipped without an exception (`QoreDestructorCancelHelper` with the class,
`qore_class_private::deletionTimeOver()`: the deleted Program is found by its pointer, as no reference can be taken to
it any more, another Program by its sandboxes; an expired budget of the thread's frames counts too, which is the budget
of a call of the sandbox in which a deletion runs, as such a deletion has none of its own:
`QoreSandboxBudgetStack::frameExpiredFor()`). A report that a host destructor does not handle, from code of the sandbox
that it calls after that, is a report of the deletion as well. The native destructor of a builtin class is never skipped
(the helper gets no class for it), the destructors of the classes of other Programs are not (a host base class of a
governed class runs after the governed class's destructor was skipped, `execBaseClassDestructor()`), and the members of
every object are released by `qore_object_private::cleanup()` whether a destructor ran or not. No step of the deletion
checks the exception sink, so every value is still released and nothing is left (qore#9751).

A budget of a deletion can also be used up before it expires (`QoreSandboxCallBudget::setUsedUp()`): code of the
sandbox that a host part runs is under two budgets of the same sandbox, the deletion's and the host part's, and either
can expire first. When that code ends and the other budget expired while it ran, the deletion's budget is marked
(`QoreProgramDeletionBudgetScope::governedEnd()`, `QoreSandboxBudgetStack::markUsedUp()`), so that no later destructor
of the sandbox runs and the deletion reports the end of its time once:
- the mark belongs to the budget, not to the deletion: a deletion can have budgets of several sandboxes, and only the
  one whose manager is that of the expired budget is marked; a deletion that shares the budget sees the mark, also one
  that starts later (`QoreSandboxBudgetStack::overFor()`);
- it is set at the end of an object's sandbox part, only if a destructor ran in it (`destructorRuns()`), and at the end
  of an entry into a governed Program, only if the other budget had not expired when the entry attached the deletion's
  (`noteExpiredBefore()`): the time that host code uses up in the host part uses up nothing of the deletion's;
- code that runs under a marked budget is not stopped by the mark: short code of the sandbox that a host destructor
  calls later runs to its end;
- only the deletion reads it: a thread that continues a call under the same budget is not affected.

The deletion has budgets for the sandboxes of the deleted Program only. An object created by code of another sandbox
that the Program holds (the sandbox of a Program that its code created, with a shorter limit, for example) has a budget
of its own, as outside of a deletion, and each such object can report the end of its own time once.

The limits of the host parts belong to each object, not to the deletion; the passes in which their code stores new
values are counted as for any other code (`design/release-loop-bounds.md`). Cleanup that must always be done belongs in
an object that the host's code creates.

The debug build calls `qore_program_private_base::dbg_teardown_hook` after step 2 (it can wait) and in step 3
after `ptid` is set (under `plock`; it must not wait).  `dbg_hold_program_teardown()`,
`dbg_wait_program_teardown_held()` and `dbg_continue_program_teardown()` use it to enter a Program from another
thread exactly between steps 2 and 3 (`examples/test/qore/classes/Program/program-teardown-entry.qtest`).

## The namespaces keep the Program allocated

The `QoreProgram` object is freed with its last dependency reference (`qore_program_private::depDeref()`).  Its root
namespace points to it (`qore_root_ns_private::pgm`), and every declaration in the namespace tree finds its Program
through it (`TypedHashDecl::getProgram()`, `getProgramDepRef()`, `QoreEnumDecl::getProgram()`,
`QoreNamespace::getProgram()`).  The namespaces are destroyed only by `qore_program_private::del()`, when the Program
is cleared.  So the namespace tree holds a dependency reference of its own: the constructor takes it once `RootNS`
exists, and `del()` releases it right after it has deleted `RootNS` (qore#8902).  A caller of `del()` always holds
another dependency reference there (a reference to the Program, which keeps its own dependency reference, or that
dependency reference itself while `clear()` runs), so this release never frees the Program in the middle of `del()`.
`~qore_program_private()` asserts that `RootNS` is gone.

`QoreProgram::deref()` without an exception sink releases the last reference without clearing the Program: it runs
none of the Program's code (it is called with locks held and from threads that must not wait for the Program's
threads, such as the release of a temporary reference) and so cannot raise an exception.  Such a Program keeps its
namespaces, and they keep it allocated: it is never destroyed, as a Program whose code (user variants, classes) holds
dependency references is not.  Without the namespaces' reference, a Program with no such code (nothing parsed, only
declarations, or parsed in a thread that has ended, whose record of the Program held the last dependency reference, see
`ThreadProgramData::saveProgram()`) would be freed while its namespaces still point to it.
`examples/test/qore/classes/Program/program-deref-no-sink.qtest` runs the embedding test that checks this.

## Code of a class called from another Program

A Program that inherits a public class runs the class's code in the Program that defines it (its source Program,
`qore_class_private::spgm`), which can be deleted at the same time in another thread.  Every call into the code
of a class from a thread that is not already in the source Program takes a reference to it
(`QoreSourceProgramHolder`, `qore_class_private::getSourceProgramForCall()`, `getReferencedSourceProgram()`
under `gate.asl_lock`) and enters it (`incThreadCount()`), so the teardown waits for the call (step 1 or 3) or the
call raises `PROGRAM-ERROR` ("the Program accessed has already been deleted").  The reference is released after
the thread has left the Program.  A thread that is already in the source Program (`td->current_pgm == spgm`) uses
it without a reference, as its own entry keeps the Program from being deleted.  The paths are the regular method
calls (`qore_get_method_pgm_context()`), the native code's method calls (`qore_rt_method_execution_program()` in
`lib/JITRuntime.cpp`, which uses `qore_get_method_pgm_context()`), the method lookup of dynamic method calls
(`qore_class_private::getMethodForEval()`), the IR interpreter's inlined method calls and `CodeContextHelperBase`
(thread.cpp).  A source Program whose last reference has been released is being deleted: the reference cannot be
taken, and the call raises `PROGRAM-ERROR` (`QoreSourceProgramHolder::sourceDeleted()`), as entering a Program whose
teardown has started does, unless the calling thread is the one deleting it: its exit hooks, its cleanup callback and
the destructors run while its data is deleted call into its classes, directly or through other Programs, after its
last reference has been released (a Program container released by `load_user_module_with_program()`, for example),
and the Program stays allocated until that deletion returns.  The record covers all of
`waitForTerminationAndClear()`.  The
thread records the Programs whose data it deletes in a thread-local list (`qore_program_torn_down_by_current_thread()`,
which compares addresses only).  A method that does not switch Programs runs in the caller's; the native code never falls back to the
Program of the variant, which is the deleted source Program.

The debug build calls `qore_class_private::dbg_source_program_taken` once a call has taken the source Program and
before it enters it; `dbg_hold_source_program_call()`, `dbg_wait_source_program_call_held()` and
`dbg_continue_source_program_call()` delete the Program, and the Program whose copy of the class held its last
reference, at that point.

## Static class variables

The values of the static variables of a class are released by the Program that defines the class when it is
deleted, even when other Programs share them (`QoreClassList::clear()` passes the Program to the entry whose
class is the original, `qore_class_private::clear()`/`releaseVarValues()`; a namespace without a Program releases
them too).  Each released variable records the ID of the Program that released it (`QoreVarInfo::setOwnerReleased()`;
the ID, as the address of the deleted Program can be reused) before its value is released under its lock; a read
or write from another Program afterwards raises `PROGRAM-ERROR`, as a method call does
(`QoreVarInfo::checkOwnerReleased()`, called by `getLValue()` and `getReferencedValue()` before the initializer runs
and again under the variable's lock, so an access racing with the release raises the same error).  The accessors
that cannot raise exceptions (`getRuntimeReferencedValue()`, `getAsBigInt()` and the others, and the C++ API's
`QoreExternalStaticMember::getValue()`) return no value then.  Code of the defining Program (a destructor run while
the values are released) sees `NOTHING`.  The variables themselves are deleted by the last Program sharing them
(`data_refs`).

## Background JIT compiles

A background compile lowers the IR of the Programs whose code it compiles (the root function and its folded-in
callees) in the compiler thread.  `QoreJIT::enqueueBgCompile()` accepts the work only when the Program of every
IR function is known (`QoreIRFunction::pgm` and `pgm_id`, or the Program of its variant and the ID recorded with it,
`UserVariantBase::pgm_id`, for IR built by AOT code), still has a reference, and does not wait for its compiles (`qore_program_private::bg_compile_closed`, set by
`QoreJIT::waitForBgCompileQueue(QoreProgram*)` under the queue lock before the Program's data is deleted).  The
drain comes before the first of the Program's data is deleted: in
`qore_program_private::waitForTerminationAndClear()` once its threads have ended, without `plock` (a compile does not
take it; the threads that enter the Program meanwhile are waited for again before any data is deleted), and
again at the start of `del()`, which then normally finds nothing to wait for.  The lowering reads the Program's data,
such as its constants and global variables, so they are deleted only after the drain
(`constant-teardown-bg-compile.qtest` stops a compile at the start of its lowering, deletes the Program, and checks
that its constant and global variable are alive while the teardown waits).
`qore_program_private::runWithRegisteredPrograms()` looks the Programs up by ID (`QoreIRFunction::pgm_id`) in
`programid_to_program_map` under its read lock, so a Program is told from a later one at the same address.  The
Programs found are stored in the work (`BgCompileWork::pgms`) and decide which work the deletion of a Program
cancels or waits for.  Refused work leaves the function in its tier for good (`jit_compile_state` 2), as it would be
refused again; only work refused because the compiler stops can be submitted again.  `dbg_close_program_bg_compile()`, `dbg_get_bg_compile_refused_count()` and
`dbg_program_registered_with_id()` test it.

### The phases of a compile, and detaching it

The deletion of a Program cancels its queued work, and waits for the work in progress only while that work reads
Program data.  The compile thread takes the compile lock before it claims work from the queue, so a teardown never
waits for another thread's synchronous compile: work that waits for the lock is still queued, where it is cancelled.  The phase of the work in progress (`QoreJIT::bg_in_progress_phase`, under the queue lock) is:

|!Phase|!What the compile thread does|!The teardown of a Program of the work
|`Lowering`|lowers the Qore IR to LLVM IR, reading the IR, the types and the callees of the Programs|waits
|`Llvm`|optimizes the self-contained `llvm::Module`, generates its code and emits it (`LLJIT::addIRModule()`, `lookup()`)|detaches the work
|`Installing`|caches and installs the entry points in the variants (short; no LLVM code runs)|waits
|`Detached`|finishes the LLVM work of a detached compile and discards the result|does not wait

LLVM can take without bound (in CI a compile stayed in LLVM's block frequency analysis for more than 400 s), so the
LLVM phase reads nothing of a Program: `compileFunctionInternal()` and `compileFunctionBatchInternal()` read the
optimization level from the Program and copy the names of the functions before they end the lowering phase
(`QoreJIT::bgEndLowering()`); after it, they read only the module, the copied names and the `batch_only` flags of the
work's own `BatchCallee` copies.  The code embeds the addresses of Program objects (variants, IR instructions, deopt
counters) as constants, which is harmless for code that never runs.  The LLJIT has no definition generator, lazy
re-export or materialization unit of Qore's that reads Program data: the runtime helpers are absolute symbols, other
symbols come from LLJIT's process symbol generator, and the debugger support plugin reads only the object.

A waiter that finds the work in the LLVM phase detaches it under the queue lock (`detachInProgressLocked()`): it takes
the work's references to the variants and its private IR, sets the phase and `bg_in_progress_detached`, and returns
after releasing the references (`releaseDetachedRefs()`).  The references are released while its Program exists, as
the compile thread released them before it finished the work; the Programs of the work are listed in
`bg_detach_releases` meanwhile, and the teardown of another of them waits for the release, as the release can destroy
its variants; the references of cancelled queued work are released in the same way, before the waiter waits for
anything, so that two teardowns never wait for each other.  The waiter resets the root function's `jit_compile_state`
to 0, as for cancelled work: a root of a surviving Program (whose batch folded in a callee of the deleted one) is
submitted again when it is called.  Work that refers to a deleted Program is refused for good (state 2): the root's IR
still calls the callee of the deleted Program, so it would be refused, after its batch is lowered again, on every call.

When the LLVM phase ends, the compile thread decides under the queue lock whether to publish the result
(`bgBeginInstall()`): a detached compile discards it.  A background compile adds its module with a `ResourceTracker`
of its own, which a discarded compile removes (`bgDiscardModule()`), so no symbol of the module stays defined; the
symbols it defines are recorded (`defined_batch_symbols`, `defined_fast_entry_abi`) and its entry points cached
(`compiled_functions`) only after the decision, so no variant is marked compiled with an entry of a discarded module,
and the functions can be compiled again under the same names.  The compile thread checks `bg_in_progress_detached`
between the steps of the LLVM phase to skip the steps that remain, and the optimizer skips its optional passes once it
is set (`registerShouldRunOptionalPassCallback()`); a pass that is running, or LLVM's code generation, is not
interrupted.  `bg_active_work` counts a detached compile until the compile thread finishes it, so
`QoreJIT::waitForBgCompileQueue()` without a Program waits for it; the compile thread releases the count under
`bg_queue_mutex` in the same step that clears the in-progress claim and `bg_in_progress_detached`
(`finishBgCompileWork()`), so a waiter never sees the compiler idle while a detached compile is still being finished
(qore#7831).  A synchronous compile (top-level code in the jit
mode, generic specializations) does not wait for a detached compile: it falls back to the IR tier when the compile
lock is held by one (`lockForSyncCompile()`), as it does once the compiler stops.

Process exit detaches the work in the LLVM phase in the same way (`QoreJIT::stopBackgroundCompiler()`, called by
`qore_cleanup()` and `qore_exit_process()`), and does not join the compile thread then (`bg_thread_abandoned`): the
thread ends when LLVM returns, without touching the JIT again; the compile thread holds the compile lock, so a
synchronous compile is refused instead of waiting for it (`lockForSyncCompile()`).

`exit()` must not run while the thread is in LLVM: it destroys LLVM's static objects (its `cl::opt` options and pass
registries, which code generation reads), and the compile crashes in them.  So `qore_cleanup()` waits for the thread
before it returns (`QoreJIT::finishDetachedCompile()`, from `QoreJIT::shutdown()` before the LLJIT is released, or,
when the library is left to a foreign thread, without releasing it; issue #6296): the detached compile skips the
optional passes and ends before its code generation (or after the code generation in progress), so the wait is short,
and a debug build lets a compile held by a test go first.  A program can then return from `main()` after
`qore_cleanup()`.  A process that ends without `qore_cleanup()` (`qore_exit_process()`) ends with `_exit()`, after
flushing the standard I/O streams, if the thread still runs at the end (`qore_fork_child_quick_exit()` asks
`QoreJIT::exitQuickly()`); if the thread has left its loop (`bg_thread_done`), it is joined there and the process exits
as usual.  A process that exits with neither waits for the thread in the library's `atexit()` handler
(`qore_jit_shutdown_at_exit()`), which protects the static objects of LLVM registered before the handler (its global
options), but not the function-local statics LLVM creates during its first compile.

`examples/test/ir/BgCompileTeardownDetach.qtest` tests it with the debug build's holds of the compile thread
(`dbg_hold_bg_compile()` at the start of the lowering, at the start of the LLVM phase, at its end, before the result
is installed, in `finishBgCompileWork()` before it clears the compile in progress (`"finish"`), or after it
(`"done"`), with
`dbg_wait_bg_compile_held()`, `dbg_continue_bg_compile()` and `dbg_wait_bg_compile_teardown_waiting()`) and the count
of discarded compiles (`dbg_get_bg_compile_discarded_count()`).
A hold belongs to the Program that armed it (`QoreJIT::dbg_bg_hold_pgm`).  The teardown of that Program
(`waitForBgCompileQueue(QoreProgram*)`) disarms its holds that have not fired and marks a compile held at one of them
as orphaned and wakes the waiters; a Program teardown or `waitForBgCompileQueue()` (`dbg_wait_bg_compile_idle()`, the
synchronous compile mode) that waits for an orphaned held compile, also one that waited already, lets it go, and so
does `stopBackgroundCompiler()` for any held compile it would wait for, as no Qore thread runs then to let it go.  A
thread that waits for `compile_mutex`, which the held compile keeps, does not let it go.  A hold
left by a test therefore cannot stop a later compile for good and hang the teardown that waits for it (qore#8597).  A
teardown waits for a compile held by a hold whose Program lives, as a test checks that it waits and then lets the
compile go itself.  `dbg_cancel_bg_compile_hold()` disarms every hold and lets a held compile go without waiting; a test
calls it to end its holds whatever happened.  All of this state is protected by `bg_queue_mutex`, and no other lock is
taken with it.  `examples/test/ir/BgCompileHoldTeardown.qtest` tests it.
`examples/test/ir/jit-code-release/BgCompileIdleDetached.qtest` holds a detached compile at `"finish"` and checks with
`dbg_bg_compile_idle()` (the predicate of `waitForBgCompileQueue()`) that the compiler is not idle there (qore#7831).

The compiler is idle (`waitForBgCompileQueue()`, `dbg_wait_bg_compile_idle()`) only once the compile thread has
released the compile lock after the last work item: a claimed item stays in `bg_active_work` until the thread's
`ActiveWorkRelease` guard, declared before the lock in the thread loop, calls `releaseBgActiveWork()` after the lock
is released, so a thread that waited for the idle compiler finds the compile lock free.  The compile thread cleared
the count in `finishBgCompileWork()` while it still held the lock until the end of its loop iteration, and a
synchronous recompile that does not wait for the lock (`dbg_jit_recompile_native_code()`, `attemptJITRecompilation()`)
then installed no native code (`make_native()` of `qore/functions/call-local-alloc-failure` failed so under load;
qore#8653).  `examples/test/ir/jit-code-release/BgCompileIdleLockFree.qtest` holds the compile at `"done"`, where the
thread holds the lock and the work is counted, and checks that the compiler is not idle there and that the function is
compiled to native code once the wait for the idle compiler returns.

## Caches that outlive their objects

A cache that is not deleted with the objects it holds (a `thread_local` or process-wide cache) must not identify
them by their addresses, nor by the ID of their Program: the allocator gives the memory of freed functions, variants
and IR to the objects created next, so an object created later can have every address that the cache holds, and code
is freed while its Program lives as well.  An Expression parses its code into its Program, and deleting the
Expression frees that code with the closures in it (`qore_program_private::deleteExpression()`;
`~QoreClosureParseNode()` deletes the `UserClosureFunction`), so the closure of the next Expression gets the
addresses of the freed one in the same Program, on every platform.  A deleted Program frees its code too, and macOS
gives its memory to a Program parsed right after it at once.

A thread started by such code can outlive it, and holds its variant while it runs (see "The code is kept for the
thread" in `design/background-helpers.md`).

Such a cache is keyed by an identity that is never reused: the serial of a variant (`UserVariantBase::serial`) or of
a closure function (`UserClosureFunction::serial`), both from one 64-bit counter (`UserVariantBase::getNextSerial()`).
The IR of a variant is published once and never replaced (`UserVariantBase::setCachedIR()`), and a closure function
has one variant, so a variant or a closure function with the serial cached, which the closure called holds, has the
variant and the IR cached.  The serial makes the comparisons of addresses and of the Program ID redundant, so a call
compares no more than it did before:

- the IR interpreter's cache of the last closure called inline (`tryExecuteInterpreterInlineIRClosure()`) compares
  the serial of the closure function, which the call has at hand, and the caller's Program, as a closure runs inline
  only in code of its own Program; the Program cached is that of the live variant, so it cannot be another Program at
  its address;
- the cache of the last closure that native code ran as a leaf (`tryExecClosureNativeLeaf()`) compares the serial of
  the variant, which the call has at hand, and the number of arguments.

Before the serial, the caches were keyed by addresses: a closure with the addresses of a freed closure ran the freed
IR, or the IR and the signature of the function that had been given that memory: a wrong result, a
`RUNTIME-TYPE-ERROR` for a parameter of another function, an `IR-EXEC-ERROR` or a crash.
`examples/test/ir/ClosureCacheExpressionReuse.qtest` tests closures of deleted Expressions, which reuse the memory
in every run; `examples/test/ir/ClosureCacheProgramReuse.qtest` and `examples/test/ir/ClosureCacheProgramRounds.qtest` test
closures of deleted Programs, which reuse it only when the allocator does: the first runs its driver several times
in each execution mode, the second creates many Programs and starts each round of them with another heap layout.
macOS's allocator gave the addresses in most runs, glibc's in none, so both declare macOS as a platform they must run
on.  A library with debugging counts the calls that found an entry made for a freed closure at the same addresses
(`dbg_closure_call_cache_program_misses()`), and `ClosureCacheProgramReuse.qtest` fails on macOS if no run was given
the addresses, so that it cannot stop reproducing the reuse unnoticed.  The source Program that released a class
(`qore_class_private::released_spgm_id`) is recorded by its ID, which is never reused, for the same reason.

A cache keyed by the metadata of a class can identify the class by its instance serial instead
(`qore_class_private::instance_serial`, which no other class ever has), or use the method dispatch epoch
(`qore_get_method_dispatch_epoch()`), which the destruction of a class or a hashdecl increments before the memory can be
reused (`qore_bump_method_dispatch_epoch()`), as do the methods added at parse time.  The type and hashdecl path caches
of an AOT module (`qore_rt_resolve_full_type_path_cached()` and `qore_rt_resolve_hashdecl_path_cached()` in
`lib/JITRuntime.cpp`: their thread-local front caches and `QoreAOTContext::type_path_cache` and `hashdecl_path_cache`)
are keyed by the receiver's type, which is freed with its class, while the module's context lives as long as the module.
A subclass of the module's generic class declared by a later Program at the deleted subclass's address was given the
type found for the deleted one (`hash<string, int>` for a `Box<string>`) or a type of a freed hashdecl.  The entries of
the contexts' maps are keyed by the receiver's type and the serial of its class
(`qore_rt_aot_path_cache_receiver_serial()`): a class's own type is identified by the serial of the class, and a
parameterized class type, which is never freed (a type built on a destroyed one is retired by
`qore_purge_derived_types()`), by its address and the serial of its base class; the receiver is live, so its class is,
and the class keeps the types of its type arguments.  Nothing is cached for a receiver type of another kind, which is
not the type of an object or a class, nor for a context without a Program.  The thread-local front caches record the
epoch, which a call compares at no cost, and refill an entry of an earlier epoch from the map.  The maps' entries
recorded the epoch first, but each method added at parse time and each class destroyed cleared every context's maps, so
the module's generic code resolved the paths of all of its receivers again while another thread created and deleted
Programs (calls over 300 receivers took 48% longer than without the other thread, 10% longer with the serials).  A map
holds at most `QORE_AOT_PATH_CACHE_MAX_ENTRIES` entries, and evicts its oldest entry for each new one once it is full
(`QoreAOTContext::hashdecl_path_cache_order` and `type_path_cache_order`, a ring of pointers to the keys in the map's
nodes): the entries of destroyed classes are never found again; clearing the full map made a working set larger than the
map resolve every path again, and evicting the entry that the map iterates first evicted the newest ones, so a live
working set in a map full of dead entries found its entries in about 40% of its calls (99% first in, first out).
`examples/test/ir/AOTPathCacheProgramReuse.qtest` declares such subclasses in Programs created one after another, and
more subclasses in one Program than a map holds.

## Thread-local variables

Each thread keeps its value of a `thread_local` variable in a map of its own (`ThreadData::tlvmap` in
`lib/thread.cpp`), which only the thread changes.  The key is the variable's serial (`Var::tl_serial`), which is never
reused: the map was keyed by the variable's address, and a variable of a Program created after another one was deleted
could have the address of a deleted variable and was given the value (with its type) that the deleted variable had in
the thread.  In the threads of a shared pool, one Program's code read another Program's values, across sandboxes.

The values of every thread are released with the variable, as the value of a global variable is: when its Program
clears its variables (`Var::clearLocal()`, while the Program can still run their destructors), or, for a variable that
another Program imports (a public variable inherited by a child Program), when the last Program holding it releases it
(`Var::del()`); the Program clearing an imported variable releases its own thread's value only, as the other threads
can still use it through the importing Program.  They were released only in the deleting thread, and every other
thread kept them until it ended, with objects of the deleted Program's classes.

A thread that ends, or whose values are cleared between tasks, releases its values itself.  It enters the Program owning
each variable first, once for all of its values (`Var::tl_pgm`, the Program that parses or loads it, identified by its
ID; `ThreadData::releaseThreadLocalVarsOfProgram()` and `qore_program_private::enterWithoutContext()`), and takes the
values out of the registry: the Program can be deleted in another thread at the same time, and its teardown waits for
the thread (step 1 or 3).  The thread releases the values whose release runs code of the Program while it is in the
Program (`ThreadData::tlvReleaseRunsCodeOf()`: an object of a class of the Program or created in it, a closure of the
Program, and lists and hashes holding such values), so that the Program can still run their destructors, which enter the
Programs of their classes as nested calls; it leaves the Program before it releases the others, as the teardown must not
wait for code of other Programs, which can wait for the thread deleting the Program (a lock that it holds: the teardown
waited for ever).  The members of an object of another class are not checked: their release follows the destructor of
the object, and a destructor of a member of a class of the Program enters it itself, which raises `PROGRAM-ERROR` if the
teardown has marked the Program by then.  A Program that the thread cannot enter (its teardown has marked it, or it has
been deleted) releases the variable itself, or has released it, or, for a variable that another Program imports, the
last Program holding it does: the thread hands the value over to the registry
(`ThreadLocalVarRegistry::Entry::orphans`), and the release of the variable releases it.  The values were released in
whichever state their Program was, often after another thread had deleted it, and their destructors raised
`PROGRAM-ERROR` (up to 4% of the values of pool workers clearing their values while Programs were deleted).  The owner
of an imported variable that is deleted first releases the value of the deleting thread only; the values of the other
threads, also those handed over by threads that ended or cleared their values since, are released with the last Program
importing the variable.

`ThreadLocalVarRegistry` records the value of every thread by the variable's serial (`release_thread_local_var()`).
No thread uses a variable that is released this way, so the releasing thread takes the value out of the other
thread's entry without changing that thread's map; the thread erases the empty entry the next time it looks up a
variable (`ThreadData::eraseDeletedThreadLocalVars()`).  A thread that ends, or whose values are cleared between tasks
(`clear_all_program_thread_local_data()`), takes its entries out of the registry before it releases their values
(`ThreadData::releaseThreadLocalVars()`).  The destructors that the release runs cannot assign the thread's
variables then (`thread_local_vars_finalizing()`: `ThreadData::finalizing` while the thread ends,
`ThreadData::tlv_clearing` while a ThreadPool or AsyncIoController worker releases the values of its task in
`clear_all_program_thread_local_data()`, which releases the values again in a new round when the code clearing the
thread resources and the thread-local data of the Programs has assigned the variables), so a second pass
finds no value: the clearing between tasks allowed it,
and a destructor giving a variable a value whose destructor gave it a value again kept the worker releasing values for
ever, and `ThreadPool::stopWait()` waiting for it.  The registry's lock is a leaf lock: no value is released under it.
`examples/test/qore/vars/thread-local-program-reuse.qtest` checks the release with the variable's Program in a worker
thread, reads in a worker thread and in the deleting thread with Programs created one after another, the release at
the end of a thread, an inherited variable, the clearing between the tasks of a ThreadPool worker and between the
callbacks of an AsyncIoController worker, an imported variable whose owner is deleted first, and the values that
threads ending and pool workers release while their Program is deleted (deterministic in its result: every value is
released while the Program can run its destructor).

## References to a Program's lvalues

A reference (`lvalue_ref` in `include/qore/intern/lvalue_ref.h`) names the Program of its lvalue (`lvalue_ref::pgm`),
and its lvalue expression names variables of that Program, which are freed with it; a function of the Program can return
a reference to one of its variables, which outlives the Program.  Using the reference entered the freed Program
(`ProgramThreadCountContextHelper::set()` crashed) or, for a reference held by a variable, resolved the freed variable.
The reference now holds a dependency reference to its Program (`QoreProgram::depRef()`), which keeps the Program
allocated, and its address from being given to another Program, while the reference exists, without a global lock on its
use; a Program refuses an entry once its teardown has marked it (`qore_program_private::canEnterIntern()`).  The thread
stays in the Program until the lvalue has been used: the teardown released a variable while another thread assigned it
through a reference (a data race that TSan reported).  The `LValueHelper` keeps the entries
(`QoreLValueReferencePrograms`, which leaves them if the helper's construction throws) and leaves them in its destructor
right after the lvalue's locks are released and the write-back of a static variable, before member write gates and
accessors, the recursive-reference scan and the release of the values that the write replaced, which run code of other
Programs and of modules (a jni or python callback taking its lock while another thread deletes the Program would wait
for ever).  A reference held by a local or closure-bound variable, or a parameter, is resolved with a
`RuntimeReferenceHelper` (`LocalRefHelper`), which enters the Program with its context; the helper leaves it when it is
destroyed, before the caller uses the lvalue, so it hands its thread count over to the `LValueHelper`
(`ProgramThreadCountContextHelper::takeThreadCount()`, `RuntimeReferenceHelperBase::takeProgramEntry()`,
`LValueHelper::adoptReferenceProgram()`), as does `LValueHelper(const ReferenceNode&)`.  Entering the Program a second
time instead made 4 threads using references held by local variables 66 to 88% slower.  A reference held by a global
variable or an object member is resolved without a helper: the `LValueHelper` enters the Program without switching to it
(`LValueHelper::keepReferenceProgram()`, `QoreReferenceProgramHelper`, `qore_program_private::enterWithoutContext()`,
which a parse in progress does not refuse, as no code of the Program runs).  A reference to a lvalue of the current
Program, the usual case, enters nothing: it costs the comparison of the Programs
(`ProgramThreadCountContextHelper::set()`, whose failure `RuntimeReferenceHelperBase` reads from the helper instead of
the exception sink, or `qore_reference_program_needs_entry()`) and the test in `QoreLValueReferencePrograms::release()`,
which has no destructor of its own (the `LValueHelper` constructors that can enter a Program leave it when they throw);
a release build executes no more instructions per use than before the fix.  Across Programs, the thread's data is looked
up once per use: `qore_reference_program_needs_entry()` compares the current Program, searches the Programs that the
thread deletes only while it deletes one (`ThreadData::pgm_teardown_depth`), and the entry records the TID for its exit.
`examples/test/qore/vars/reference-program-entry.qtest` holds a thread after an assignment through a reference held by a
local variable, a closure-bound variable and a parameter, and checks that it is still in the Program; the debug build's
`dbg_hold_reference_lvalue()` holds it.  The removal through a reference held by a local or closure-bound variable
enters it while it removes the value.  A reference to a lvalue of a Program whose teardown has marked it, or has ended,
raises `PROGRAM-ERROR`.  It recorded the Program's ID and took a reference to it by ID for each use, which took the
global lock of the Program registry and made a loop using references across Programs 10 to 24% slower.
`examples/test/qore/vars/reference-deleted-program.qtest` uses references to a thread_local, a global and a
closure-bound local variable of a deleted Program through local, closure-bound and global variables, and writes through
a global variable holding a reference into a Program with a parse pending, in every execution mode.

## Fast entries

A thread that enters a Program other than its current one, to use one of its lvalues through a reference or to run its
code, must make the Program's teardown wait until it has left, and must be refused once the teardown has marked the
Program.  The locked entry counts the thread in the Program: `plock`, the stripe lock for the `tidmap` insertion, the
count, and the same again to leave.  Every use of a reference to a lvalue of another Program and every call into
another Program paid that, and the threads that did it at the same time serialized on the Program's lock (qore#5702,
qore#8277).  A fast entry replaces the count with a record in the thread's own data that no lock protects; everything
else that the entry does is unchanged.

### The records

Each thread that is not a foreign thread has 8 records (`QoreFastProgramEntries`, `ThreadData::fast_entries` in
`lib/thread.cpp`), each a Program (`std::atomic<qore_program_private*>`) and a depth.  Only the owner writes them.
They are in a registry (`qore_fast_entry_registry()`) whose lock is a leaf lock: a thread that checks the records of a
Program takes it with the Program's `plock` held and takes no other lock while it holds it.  The registry's fork handler
(`fast_program_entries`, rank `QFLR_LEAF`) keeps only the forking thread's records in the child: the other threads do
not exist there, and their records would make the teardown of a Program that they were in wait forever.

Each Program has `fast_closed` (written under `plock` by `updateFastClosedIntern()` with a sequentially consistent
store, read without the lock), the bit mask of the reasons why new fast entries take the locked path:

|!Bit|!Set while
|`FAST_CLOSED_TORN_DOWN`|the teardown has closed the Program for good: set right before it sets `ptid`
|`FAST_CLOSED_WATCHED`|a thread checks the records and must learn when they are left (`fast_watchers`, `FastEntryWatch`): the waits for the Program's threads, an adoption, the check of the threads before a reparse
|`FAST_CLOSED_ADOPTED`|a fast entry is also counted in `tidmap` (`fast_adopted`, see below)
|`FAST_CLOSED_CANCEL`|a cancellation of the Program's threads lasts (`cancel_new_threads`)
|`FAST_CLOSED_DEFERRED`|a thread that deleted the Program while in it has not left it (`deferred_derefs`)

### The protocol

Entry (`qore_program_private::fastEnter()`): if the thread has a record of the Program already, the entry is nested and
adds to its depth.  Otherwise the thread publishes a free record with a sequentially consistent store, and then loads
`fast_closed`, also sequentially consistent.  A thread that sets `fast_closed` (with `plock` held) and then checks the
records finds every record published before the store; a thread whose record it does not find loads `fast_closed` after
the store and sees it (the two pairs of a store followed by a load form a Dekker pairing).  If `fast_closed` is set, the
entry takes the locked path, and the record is cleared under `plock` before the locked checks
(`fastWithdrawIntern()`), so that a thread that waits for the records sees the record and the counted entry as one step.

Exit: `qore_program_private::decThreadCount(QoreProgram&, int, ExceptionSink*)`, the exit of every entry, leaves the
thread's fast entry into the Program first, if it has one (`fastLeave()`): the thread is in the Program while it has
either kind, so which one an exit leaves does not matter, and a counted exit happens only once the thread has no record
of the Program left.  The depth is decremented; at 0 the record is cleared (sequentially consistent) and `fast_closed`
is loaded; if it is set, the thread takes `plock` (`fastExitSlow()`): an adopted entry is left as a counted one
(`decFastThreadCount()`), which wakes the waiters, and otherwise the waiters are woken.  A waiter holds `plock` between
its check of the records and its wait on `pcond`, so the wakeup is not lost.

Two kinds of entries take the fast entry:

- the entries without the Program's context (`enterWithoutContext()`): the use of a lvalue through a reference held by
  a global variable or a member, the release of a thread's thread_local values, the declaring Program of a member
  initializer, and the hold of a native call of a closure or of a function through a reference, of a module's Program
  or of the reference's own Program (`QoreNativeCallProgramPin`, qore#8239, qore#8241, qore#8342);
- the counted entries with the context (`incThreadCount()`, `enterForNativeCode()`): every call into another Program
  (a function, a call reference, a closure, a method or a static method, the dynamic method lookup that hands its entry
  over to the call, `ProgramThreadCountContextHelper::setOtherProgram()`) and the resolution of a reference held by a
  local or closure-bound variable or a parameter.  Only the count is replaced: the switch to the Program's context, its
  entry handler, sandbox budgets and isolation refusal, the deferral suspension of restricted code and the #7860 module
  capability frames are unchanged (`enterSwitched()`).  A parse or commit in progress (`parsing_in_progress`,
  `commit_entry_restricted`), loaded after the record is published as `fast_closed` is, makes the entry take the
  locked path, which refuses it as before; this holds for a nested entry as well.  The commit sets
  `commit_entry_restricted` before it clears `parsing_in_progress`, and the entry loads them in the other order, so it
  sees one of them.

A call that holds the Program with `QoreNativeCallProgramPin` (qore#8239) holds it with a fast entry of the first kind,
which lasts for the whole call; its context entry (`ProgramThreadCountContextHelper::setHeld()`, qore#8250) takes no
count of its own, as before, so the deletion of the Program waits for the pin's record, and while code is parsed in the
Program the context entry takes the locked path although it is nested on the pin's record, which refuses it.

Fast entries and exits allocate nothing and cannot throw; an entry is left by the destructor of the object that made it
(`QoreReferenceProgramHelper`, `QoreLValueReferencePrograms`, `QoreNativeCallProgramPin`, ...), as before, also when a
C++ exception or a cancellation unwinds the thread.  A thread whose data is deleted has no record left (an assertion;
a release build clears one without calling its Program, which nothing keeps allocated any more,
`QoreFastProgramEntries::unregisterThread()`).  That fallback wakes no waiter of the Program, as waking one would mean
touching a Program that may have been freed: a teardown that waits for such a stray record (a bug that the assertion
reports in a debug build) is not woken by its clear and can wait for ever, which is chosen over the risk of a
use-after-free.  A thread that deletes a Program while it holds a fast entry into it and
cannot count the entry (out of memory, `deferDerefIfRunning()`) keeps its reference: the Program is leaked, not cleared
under the thread.

The locked path is taken by a foreign thread (which `foreign_tids` records), for a Program with module lifetime (the
module cleanup closes it to new entries, and its run-time entries take no count already, see
`qore_module_uncounted_entry()`), when the thread's 8 records are in use, when `fast_closed` is set, while a
subscription takes the Program's ACTIVITY events (`ProgramThreadHub::hasActivityInterest()`), and for the promotion
of an uncounted entry into a module's Program (`takeModuleThreadCount()`).  The debug build counts the entries of a
thread that take it (`dbg_program_locked_entries()`, also those refused) and can make a thread take it always
(`dbg_fast_program_entries()`).

### Who checks the records

- The teardown: `waitForAllThreadsToTerminateIntern()` closes new fast entries while it waits (`FastEntryWatch`) and
  also waits while another thread's record names the Program; `waitForTerminationAndClear()` sets
  `FAST_CLOSED_TORN_DOWN` before it sets `ptid`.  The first wait, before the cleanup callback, does not mark the
  Program: a thread whose record the teardown found and that then sees `fast_closed` takes the locked path, which
  counts it, and the teardown waits for it.  After the mark the locked path refuses the entry (`PROGRAM-ERROR`).  The
  teardown does not wait for its own records, as it does not wait for its own counted entries.
- A thread in the Program with a fast entry is in it for `canEnterIntern()` (a nested entry that takes the locked path
  while the teardown waits), `findThreadVarDataIfEntered()`, `Program::waitForThreads()` and `Program::cancelThreads()`
  (which refuse the calling thread's own activity).
- `deferDerefIfRunning()`: a thread that deletes the Program while it holds a fast entry into it adopts the entry first,
  so that it is in `tidmap` and leaves it as a counted entry, which completes the deletion; `FAST_CLOSED_DEFERRED` keeps
  its later entries counted until then.
- An adopter keeps new fast entries closed from before its adoption until the reason that keeps them closed afterwards is
  published: a subscription records its ACTIVITY interest before it adopts (`fastEnter()` checks the interest after it
  publishes its record), and `Program::cancelThreads()` holds a `FastEntryWatch` until it has set
  `cancel_new_threads`; otherwise a thread entering in between would be neither adopted nor counted, and the
  cancellation would end while it ran (the debug build records `fast_closed` at that point:
  `dbg_last_cancel_fast_closed()`).
- Adoption (`adoptFastEntriesIntern()`): the readers that follow the Program's activity over time count the fast entries
  in `tidmap` and `thread_count` until they are left (`fast_adopted`): a subscription to ACTIVITY events (so its first
  state and the end of the entry are published as for a counted entry) and `Program::cancelThreads()` (so the
  cancellation lasts until the Program is idle).  The owner leaves an adopted entry as a counted one.
- The readers of the Program's threads include the records: `Program::getThreadList()` (the same threads, in an
  unspecified order: those with a fast entry come first, as the order of their entries relative to the counted ones is
  not recorded),
  `Program::getThreadCount()` (the depth of each record, an adopted record counted once), `Program::waitForThreads()`,
  `Program::cancelThread()`, the threads that the debugger sees (`getThreadsInProgram()`), the candidates of the
  restricted view of the threads of the process (`getThreadTids()` for `qore_get_thread_visibility()`, qore#6750: a
  snapshot under `plock`, whose threads are then confirmed by a walk of their stacks, so a thread that calls into the
  Program is visible to its sandboxed code and can be canceled by it), and the check of a reparse with
  `PO_ALLOW_REPARSE` (`checkParseIntern()`, under a `FastEntryWatch` that lasts until the parse is marked).

The checks of the records (`qore_fast_entry_scan()`) take the registry's lock, one process-wide mutex that thread start
and end take as well, and walk the 8 records of every registered thread: the teardown on each wakeup of its waits, the
adoptions, `Program::getThreadList()`, `getThreadCount()`, `waitForThreads()` on each wakeup, `cancelThread()` and the
check of a reparse.  None of them is on the path of an entry; with 64 idle threads, `getThreadList()` takes about 3600
more instructions and the deletion of a Program about 4000 more (of 6.35 million).

`examples/test/qore/vars/reference-fast-entry.qtest` checks the uses through references held by members (no locked
entry for repeated, nested and chained uses, one for the entry beyond 8 records, one per use for a foreign thread and
while ACTIVITY events are taken), the races with the teardown (`dbg_hold_fast_program_entry()` holds a thread after it
published its record; the teardown waits for it, and the use completes; an entry after the mark is refused while the
teardown waits for a thread that entered before), the readers above while a thread is held in a fast entry, and a child
created with `fork()` that deletes a Program another thread of the parent is in.
`examples/test/qore/classes/Program/program-fast-entry.qtest` checks the calls (call references, closures, methods,
static methods, and imported functions and classes called by another Program: no locked entry; the nested call, the
chain through 9 Programs, a foreign thread, ACTIVITY events and a parse in progress), the same races for a call, the
re-entry of a thread in the Program while the teardown waits for it (also on the locked path), a thread that deletes
the Program while in a call into it, the readers while a thread is in a call, `fork()`, threads that call into a
Program and use its lvalues while it is deleted, and the calls of code compiled by qcc.

## Where the teardown can wait for ever

Steps 1 and 3 wait without a timeout for the threads in the Program; the teardown hangs if one of them never
leaves.  The second wait adds no new kind of wait; it covers the threads that entered while the callback ran:

- an asynchronous I/O callback delivered during the cleanup callback runs user code; if it blocks until something
  that happens only after the Program is deleted, the teardown waits for ever, as it does for any thread that is in
  the Program when it is deleted;
- two Programs deleted at the same time, each by a thread that is in the other one (or a thread that tears a
  Program down while it holds a lock that a thread in that Program waits for), wait for each other;
- the teardown of a Program deleted while the deleting thread ran its code runs when the thread leaves the code,
  while it can still be in the code of the Program that called it, holding that Program's locks; a thread in the
  deleted Program waiting for those locks makes it wait for ever.

These are the waits of a Program deleted while its threads run, which the API documents: deleting a Program waits
for the threads in it.  `Program::waitForThreads()` with a timeout and `Program::cancelThreads()` let a caller
bound them before deleting the Program.
