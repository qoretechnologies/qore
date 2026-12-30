# Bounds of the loops that release values (qore#9751)

The destructors and thread resource handlers that a release runs are Qore code, and that code can store new values
where the release has already passed:
- it can save thread-local data;
- it can set or mark thread resources;
- it can start a transaction or acquire a pooled connection;
- it can enter a Program for the first time in the thread, which gives the thread new data in that Program.

Every loop that releases such values therefore works in passes. A pass releases what existed when it started, and the
values stored during it are left for the next pass. A bound refuses new stores once a counted owner has stored in too
many passes. The values that exist are always released.

The regular stores (saved values and thread resources) of one owner are refused after 100 passes of a release, and its
first entries into Programs after 256 passes of its own, counted apart. Beyond these per-owner caps, all owners are
bounded by a ceiling of 1024 passes counted over the passes that introduce a new owner (a key not yet seen in the
release), governed or not: the host can make a fresh Program in each pass, and governed code a fresh Program with a
fresh SandboxManager, a new owner each time that the per-owner caps never reach, so the ceiling ends the release of a
thread, a pool worker's clear or a Program's deletion that mints new owners that far. An owner already counted keeps
its own per-owner caps and is never refused by the ceiling, so the legal teardown of a fixed set of owners (any number
of sandboxes reused across their passes) takes passes from no other owner and is never cut short. A save of
thread-local data that a bound refuses is dropped silently (no exception); a refused thread resource or a refused first
entry into a Program raises an exception.

## The bound

`QoreReleaseBound` (`include/qore/intern/qore_thread_intern.h`, `lib/thread.cpp`).

- It holds a pass number and, for each counted owner, the last pass and number of passes in which it made regular
  stores, and the last pass and number of passes in which it made first entries into Programs (counted apart, with a
  higher cap). Its map is allocated only when a value is stored during a release.
- `storeRefused(pgm, first_entry)` records a store by the code of `pgm` in the thread's current bound and in every
  bound below it (`prev`, the stack of the thread's bounds), and refuses it if one of them refuses it:
  - a store in the same pass of a bound as the owner's last store of that kind there is free in that bound;
  - an owner that made regular stores (a saved value or a thread resource) in `OWNER_PASSES` (100) passes of a bound is
    refused more; its first entries into Programs are counted apart and refused after `FIRST_ENTRY_PASSES` (256) passes
    of its own (a first entry gives a Program's data once and releases it, so an owner that enters many Programs runs on
    past the per-owner cap of its regular stores);
  - all owners are refused, beyond their per-owner caps, once the passes that introduce a new owner reach
    `RELEASE_PASS_CEILING` (1024), counted once per pass in which an owner not yet seen in the bound (governed or not)
    first appears, however many new owners appear in it: the host can make a fresh Program in each pass, and governed
    code a fresh Program with a fresh SandboxManager, a new owner each time that the per-owner caps never reach, so the
    ceiling is the one bound that ends such a release. An owner already counted keeps its own per-owner caps and counts
    for neither the ceiling nor another owner: its further passes count only for its own per-owner caps, so the legal
    teardown of a fixed set of owners (any number of sandboxes reused across their passes) takes passes from no other
    owner and is never cut short. The ceiling applies only to a loop owner
    (`kind != RB_LOOP`), not to a cleanup that a Program calls, whose code runs as long as the Program's and cannot make
    another Program's release fail.
  - Every bound counts, so that a loop whose passes store their values in a nested loop (a destructor that deletes a
    Program, whose deletion has a bound of its own) counts them once in each of its own passes and ends as well.
  - A first entry that a sandbox's code causes is counted for that sandbox, not for the entered Program, so a sandbox
    cannot spend another owner's passes; the first entry into a Program that no sandbox governs is counted for that
    Program, so the destructor of its object runs when host code releases it. A chain of more than `FIRST_ENTRY_PASSES`
    first entries of one owner is refused (with `PROGRAM-ERROR`).
  - A count that cannot be allocated refuses the store. It never throws: the value being released still exists and is
    released, and only the new store is refused, so the release ends.
  - The cleanup of a thread resource can make one first entry into each Program of the resource that is not refused
    (`QoreThreadResourceCleanupScope::takeFirstEntry()`): at the end of a thread, the data, and with it the thread's
    data in the Program, is released before the last resources, and the routine of each resource that exists runs. It is
    one entry for each resource and Program, made by the cleanup itself (in the context that it was started in) into
    these Programs only: other code runs in this context as well, such as the deletion of a Program that the argument of
    the resource or the routine holds, and the passes of that deletion can each enter the deleted Program for the first
    time.
  - A resource that is an object can have two Programs: that of the object, and the one that its `cleanup()` method runs
    in, which can be inherited from a class of another Program, such as that of a module. The second one is found when
    the resource is set, with the rule of the method call (`qore_get_method_pgm_context()`: a class imported with
    `importClass()` runs its methods in the Program that it comes from), once for each class
    (`qore_class_private::getCleanupProgramId()`), and its ID is kept with the resource
    (`QoreThreadResourceOwner::cleanup_pgm_id`), so that nothing of the object is read during the cleanup.
- The **counted owner** is found by `qore_release_store_owner()`, then keyed by `qore_release_owner_key()`:
  - the innermost Program of the thread's calls that a sandbox governs, if there is one: the Program of the store, the
    current Program, then the Programs of the context chain (`ProgramThreadCountContextHelper::getOldContext()`);
  - otherwise the Program of the store: the Program entered, for a first entry, and the current Program for the
    builtins.
  - While the cleanup routine of a thread resource runs, only the calls that the routine made are searched; without a
    governed Program in them, the owner of the resource is taken, which was determined in the same way when the
    resource was set (`QoreThreadResourceOwner`, `QoreThreadResourceCleanupScope`). The routine is not a part of the
    call that runs the cleanup function.
  - The search ends at the context in which the routine was started. Code that runs in the thread's current Program
    enters no context, so when a governed Program runs the cleanup, `QoreThreadResourceRoutine` first enters the Program
    of the resource (for a resource of no Program, that of the code that set it). Every other Program whose code runs in
    the routine, also the one that runs the cleanup, then has a context of its own, and so has a destructor of the
    resource's argument. If the Program of the resource cannot be entered, the code that runs the cleanup is the owner.
    While that Program is entered and left (its thread initialization code, a deletion of it that is completed then),
    the calls are searched as well, without the Program that runs the cleanup.
  - Resources set with the public C++ function `set_thread_resource()` have no owner: builtin locks, whose cleanup
    stores nothing, and the resources of external modules. What the cleanup of the latter stores is counted for the code
    that runs the cleanup.
  - A governed Program that governed code created is keyed by the owner of the code that created it, found as above
    (`qore_program_private::release_creator_key`): all Programs that a sandbox's code creates share one count, also
    those created through a Program that it gave a manager of its own. The managers themselves cannot tell, as each
    Program gets a new composition of them. Any other governed Program is keyed by its creator's or its own manager
    (also those that a deleted Program keeps), else by a shared key. An ungoverned Program is keyed by itself.
  - A key is made of the unique ID of the manager or of the Program and a bit that tells the two apart. The IDs are
    never used again, so a key can be kept for longer than its manager or Program (`QoreThreadResourceOwner`) and
    never names another one.
  - The owner of a resource is found without a search of the thread's calls while no sandbox has existed in the process
    (`qore_sandbox_seen()`).
- `QoreReleaseBoundScope` makes a bound the thread's current one (`ThreadData::release_bound`). The constructor with a
  bound is for a loop owner. The default constructor is for a release loop: it uses the thread's current bound, or its
  own bound when the thread has none.

## Loop owners

| Owner | Bound | Lifetime |
|---|---|---|
| the end of a thread | `ThreadData::end_bound` (`RB_THREAD_END`), current in each `end_thread_resources()` and `end_thread_data()` | the ThreadData |
| the release of a pool worker's data between two tasks (`clear_all_program_thread_local_data()`) | a local `RB_TASK_CLEAR` bound | one clear; refused `save_thread_data()` is silent (qore#7398) |
| the deletion of a Program (`waitForTerminationAndClear()`, from the release of its values on) | a local `RB_PROGRAM_DELETION` bound | one deletion; a nested deletion has its own, and the stores in it are counted by the outer bounds too |
| the release after a signal handler (`end_signal_thread()`) | a local `RB_THREAD_END` bound for its `thread_local` values, data and resources, so the ceiling bounds a host fresh-owner-per-pass release (qore#9751) | one release |
| the release of the main thread's scoped values and resources at process end (`qore_release_main_thread_values()` from `qore_cleanup()`) | a local `RB_THREAD_END` bound at the call site, for the same reason (qore#9751) | one purge |
| a cleanup that a Program calls (`throw_thread_resource_exceptions()`) | the loop's own `RB_LOOP` bound, bounded per owner only | the loop |

## The loops and their passes

Each loop takes a snapshot at the start of each pass. Values stored meanwhile are not released in the same pass: a
release that meets many existing values, each of which stores one value, counts one pass, not one pass per value.

- `ThreadProgramData::freeAllThreadData()`: swaps the map of the thread's thread-local data.
- `ThreadProgramData::del()`: the Programs of `pgm_set` when the pass starts. A Program that a destructor enters for
  the first time meanwhile is released in the next pass. A Program that another thread's deletion removed meanwhile
  is skipped.
- `ThreadResourceList::purge()` (qore#9789): moves the resources into a `PurgeSnapshot`, or for a Program those of the
  Program, also from the snapshots of the purges that run it. It knows no bound: its callers repeat it, and a repetition
  is a pass.
- `purge_thread_resources_to_mark()` purges again while the list of the mark, or a list that a handler marked above
  it, has resources. `purge_pgm_thread_resources()` purges again until no list had resources of the Program.
  `purge_thread_resources()` has one bound for all marks; it visits each list below a list that is being purged once, as
  what a handler sets there goes to the list on the top, which that purge releases in a pass of its own.
- `end_thread_data()`: each round is a pass. The resources of an ending thread are purged by `end_thread_resources()`,
  before the data, so that the data is there for a chain of resources. In the pass in which an owner uses its passes up
  (`QoreReleaseBound::limitReached()`), it stops with the resources that were set in that pass, and `end_thread_data()`
  releases the data in the same pass, in which the owner can still store, and then starts the next one for these
  resources: the data can use what the thread holds, and the last cleanup, which is refused, leaves nothing for the data
  to open again. Each owner can stop it once for its regular stores and once for its first entries, and the host-driven
  ceiling (`RELEASE_PASS_CEILING`) once more. A purge that a cleanup function runs does not stop.
  A further round follows as long as a scoped value is left.
- `ThreadProgramData::clearAllProgramThreadData()`: the hashes of the thread's families.
- `release_values_of_task()`, for `clear_all_program_thread_local_data()` and, after each signal handler,
  `end_signal_thread()` (which releases all the thread's data in the Programs): each round releases the scoped values
  of the work, then the `thread_local` values, then the thread-local data, then the thread resources. Another round
  follows if resources were cleaned up, if the thread-local data's release raised an exception (whose values are
  destroyed when it has been reported), if a `thread_local` variable has an entry again or if a scoped value is left;
  each is a pass. A task that leaves no values and no resources has one
  round. At its end, the failed commits of the thread are forgotten. Code can still run on the thread after it: the
  signal thread releases a removed handler, and an I/O worker leaves the Program of its item, whose exit handler runs
  then, and can call the logger. The values are therefore released once more, as an operation
  with its own bound: `end_signal_thread()` again, and on an I/O worker `clear_late_thread_local_data()`, which does
  nothing if no value is there. Nothing repeats these calls, so they end as the first one does.
- `ThreadData::drainRetiredScopedValues()`: the scoped values that ended (`QoreScopedThreadValue.h`). A value that a
  destructor leaves is released in the next pass. A drain that starts while one runs, as when a destructor uses a scoped
  value, does nothing, so each turn is a pass, and values that end during a long destructor stay until the current turn
  ends. The drain also runs outside of a release, when a thread uses a scoped value; it has its own bound then. The
  values are set by the code of a module (`DataProvider`), whose Program counts as their owner, or the pair of it and
  the sandbox that governs the call: all host Programs share the passes of one release there.
- `qore_program_private::clearProgramThreadData()`: the entries that have data when the pass starts. Only the clearing
  thread's own entry gets data again while `tclear` is set.
- `qore_program_private::freeFamilyThreadData()`: swaps the registry.

A loop that runs within another one shares its bound, so the passes of nested loops add up. That over-counts by at
most the number of nested loops that found new values, never by the number of values. A loop owner that runs within
another one has a bound of its own above it on the stack; both count the stores made in it.

## Store points

| Store | Check | Refusal |
|---|---|---|
| a first entry into a Program (`ProgramThreadCountContextHelper::setOtherProgram()`, run-time entries) | `qore_release_first_entry_refused()`: only if the thread has no data in the Program (`qore_program_private::hasThreadVarData()`) | `PROGRAM-ERROR`; the code does not run; a destructor's object is freed without it (qore#7012) |
| `save_thread_data()` | `qore_check_save_thread_data()` | silent: the value is dropped, no exception (as on develop); a separate guard raises `DESTRUCTOR-ERROR` for a save made while a pool worker's cleared data is freed (qore#7265) |
| a scoped thread value (`qore_scoped_val_enter()`) | `qore_check_set_thread_resource()` | `THREAD-RESOURCE-ERROR` |
| Qore `set_thread_resource()`, `ConnectionPool::acquire()`, `DatasourcePool`, `ManagedDatasource` transaction start | `qore_check_set_thread_resource()` | `THREAD-RESOURCE-ERROR` |

A refused first entry and a refused thread resource raise an exception that names the limit reached (100, 256 or 1024
passes); a refused save of thread-local data is silent. `mark_thread_resources()` is never refused: it stores no value
and releases nothing (it only pushes a new resource list), so it has nothing to count; a chain that renews a mark is
bounded by the resource that it also sets. The C++ function `set_thread_resource()` is never
refused and never counted: a builtin lock that a handler takes after the limit is tracked, released in the next pass and
reported (`LOCK-ERROR`), and its cleanup cannot store anything.

Nothing is checked on a path that runs outside a release: every check is behind `ThreadData::release_bound`, and the
first-entry check is on the path of an entry into another Program only. Assignments are never checked. A new frame of
top-level local variables needs a first entry. `thread_local` variables refuse assignment while their values are
released (`thread_local_vars_finalizing()`), and global variables refuse it once finalized.

The bounds count stores only: a release takes as long as the code that it runs. For governed code the sandbox's time
limits apply: a thread's budgets cover its teardown, and the governed code that a Program's deletion runs shares one
budget of each limit of its sandboxes (`QoreProgramDeletionBudgetScope`, see `design/program-teardown-lifetime.md`).
Outside a Program deletion and outside a running call of its sandbox, releasing a governed object starts an
object-release `QoreProgramDeletionBudgetScope` lazily via a 1-pointer `QoreObjectReleaseBudgetGuard` at the outermost
governed object in `qore_object_private::doDeleteIntern()` and per governed subtree in `RObject::deleteOrDefer()`,
ending after its member cleanup and any deferred deletions it triggers. Only destructor budgets
(`QoreObjectDestructorBudgets`) are recorded per sandbox owner in that scope, while host objects and ordinary calls into
sandboxes from host destructors remain independent. For restricted sandboxes (default), remaining governed destructors
are skipped once the budget expires. For uncontrolled sandboxes (`setUncontrolledApiPolicy(True)`), destructors of
existing objects are never skipped (straight-line cleanup runs; loops/waits stop once the budget is over, and total
post-expiry work scales with existing object count as bounded by the memory limit); one further budget (same
limit, owned by `QoreSandboxCallBudget::cleanup_budget`) is granted once per outermost call, release, or Program
deletion (also usable if sandboxed code catches `SANDBOX-TIMEOUT` and invokes a host callback that re-enters the
sandbox, keeping total time within two limits), and once that second budget expires (or if it cannot be allocated),
new objects whose class hierarchy has a destructor and a governed class (construction, `copy()`, deserialization),
thread starts from code governed by that sandbox, and host-to-sandbox calls are refused with `SANDBOX-TIMEOUT`
(reported once per expired budget by budget identity; host classes starting threads for their own work continue
normally).

## Thread limit

A thread keeps its slot in the thread limit of its sandbox until its data has been released: the `QoreInheritedSandbox`
that counts it is destroyed after that. It frees the slot before `FINISHED` (see
`design/thread-sandbox-inheritance.md`).
