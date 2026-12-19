# Foreign threads at the end of the process

A foreign thread is a thread of another runtime that registered with `q_register_foreign_thread()` (a daemon thread of
the Python module, for example). The library does not control it: it can be blocked in Qore code (`Queue::get()`)
for as long as the process lives, and the other runtime can end the process without waking it.

## The rule

`qore_cleanup()` first waits for the threads of the library (`thread_counter`) and then sets `qore_shutdown`. From then
on nothing waits for a foreign thread, and nothing destroys data that it uses:

- A `Program` tracks the TIDs of the foreign threads that run in it (`qore_program_private::foreign_tids`, changed with
  `tidmap` under `plock`). `waitForAllThreadsToTerminateIntern()` does not wait for them once `qore_shutdown` is set.
- `waitForTerminationAndClear()` decides, before it destroys anything, whether a foreign thread runs in the Program.
  If one does, the Program is left as it is: its data is not cleared and the Program is kept allocated
  (`leaveAllocated()`: a dependency reference, and a list that lives as long as the process, so the Program stays
  reachable). Otherwise it sets `foreign_teardown`, and `canEnterIntern()` refuses foreign threads from then on (a
  `PROGRAM-ERROR` in the thread), so the decision is final and no foreign thread can enter a Program whose data is being
  destroyed. The decision is the same for every way a Program is deleted: `clearRemainingPrograms()`, the owner's last
  dereference, the module manager and the AOT module cleanup.
- A thread that runs module code is counted by the thread, not by the Program of the module
  (`qore_module_uncounted_entry()`), so the Program cannot tell. `qore_stop_module_uncounted_entries()` does not wait for
  a foreign thread, and records that one runs module code (`qore_foreign_threads_in_module_code`); every Program of a
  module is then left, `QoreModuleManager::delUser()` leaves the modules as they are, and `qore_cleanup()` returns
  before it deletes the modules.
- When a Program was left, `qore_cleanup()` returns before it frees the library's own data (the types, the system
  namespace, the thread data): the foreign thread can use them.

## exit()

`exit()` (`qore_exit_process()`) calls libc `exit()`, which runs the static destructors, only if the calling thread is
the only thread counted by the thread list (`QoreThreadList::getNumThreads()`); otherwise it ends the process with
`_Exit()`. A thread that is not counted (a foreign thread that registers, or the signal thread, TID 0) must therefore
be counted by the decision or kept out of the library from then on (qore#8294):

- A TID requested by a thread that is not counted (`q_register_foreign_thread()`, `q_reserve_foreign_thread_id()`, a
  thread started by such a thread) is allocated through the exit admission gate (`qore_get_admitted_tid()` in
  `lib/thread.cpp`): its lock is held across the allocation, and `exit()` closes the gate under that lock before it
  counts the threads (`QoreThreadList::beginExit()`, which sets `qore_exiting` and reads the count under the lock of
  the list). Every such TID is allocated and counted, which makes `exit()` end the process with `_Exit()`, or refused.
- `qore_exiting` is set under the gate's lock when it is closed, so a refused thread sees `q_libqore_exiting()`
  return true.
- If `exit()` ends the process with `_Exit()`, which runs no static destructor (other threads counted, `exit()` called
  by the signal thread, external workers or finishing threads), it opens the gate again: threads of other runtimes
  register and run until the end of the process, as before `exit()` began (a module such as the jni module may run
  Qore code then without checking the registration). If it calls libc `exit()`, the gate is closed for good before the
  process-end callbacks run, so that another `exit()` (by a thread started in a callback) cannot open it again.
- The gate and `thread_list` are never destroyed (`QoreNeverDestroyed`, qore#8458), so a thread that arrives while or
  after libc `exit()` runs the static destructors finds live locks and is refused by the gate. `q_start_thread()`,
  `qore_run_exit_hooks()` and `~QoreProgramHelper()` check `q_thread_refused_at_exit()` first, before they touch
  the reaper, the sandbox state, the exit hook registry or the thread counters.
- A foreign thread releases its TID (`q_deregister_foreign_thread()`, `q_release_reserved_foreign_thread_id()`) with
  `join_lck` held across the release and the wakeup of the joiners, and `beginExit()` takes `join_lck` too (before the
  lock of the list). A release that `exit()` does not count has then ended its use of the library: the thread runs its
  cleanup functions and `qore_thread_cleanup()` before the release.
- The library's own code that registers a thread with `QoreForeignThreadHelper` before it runs Qore code (the exit
  hooks, `qore_run_exit_hooks()`; the end of the main Program, `~QoreProgramHelper()`) checks for a refusal (the helper
  is false and the thread has no data) and then does nothing: the exit hooks are left registered and not run, and
  the Program is left as it is, as the process is ending.
- Limit: a thread that is not counted and that passed those checks before the gate closed is not synchronized with
  the rest of the exit (it can be in `qore_close_exit_hooks()` while libc `exit()` runs); a thread started or a TID
  reserved by the thread that calls `exit()`, in a process-end callback, is not counted either.

Relaxed atomics without the gate were not enough: each side stores one variable and then loads the other, and
store-load reordering lets both miss the other's store; a thread could also register in the window after the count
was read. A TID that another counted thread allocates during the exit cannot change the decision (that thread already
makes the count higher than one), and is not refused; a thread started by the thread that calls `exit()` (in a
process-end callback) is not counted by the decision. `q_libqore_exiting()` stays a relaxed load: a module's check
after its registration is a hint, not part of the decision.

`exit-registration-race.qtest` holds each side at its critical section with `dbg_exit_registration_race()`, and checks
the exit hooks and Program teardown on a refused thread, and a
registration admitted again on the `_Exit()` path.

## What is not cleaned up

At the end of a process with such a thread, the destructors of the objects in the Programs that were left do not run,
and their memory is not freed. A leak checker (valgrind) can report the values that the left Programs hold as lost
once the library is not torn down, for a Program of a module.

## Limits

- After `q_deregister_foreign_thread()` has returned, the thread-local destructors of a foreign thread (of libqore and
  the libraries it uses) run when the thread ends, which the library does not wait for; `exit()` can run the static
  destructors meanwhile.

- A foreign thread that is blocked in Qore code outside any Program (a module API called directly) is not tracked: the
  library is torn down under it as before.
- The flag `qore_foreign_threads_in_module_code` is never reset; one foreign thread in module code leaves every module
  Program, also if it is not blocked.
- Objects of left Programs are not destroyed: a buffered stream that flushes only in its destructor does not flush.
- A leak checker reports the values that the left Programs hold as lost (the library is not torn down then).

## Tests

`program-object-outlives-cleanup.qtest` (#6088); `program-cleanup-at-exit.qtest` (the test module `staticpgmcode`: a foreign thread blocked in its Program, in the Program
of a user module, and a foreign thread that tries to enter a Program during its teardown), `AOTModuleForeignThread.qtest`
(a compiled module).
