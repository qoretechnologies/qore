# Trusted-only fast path of the caller classification

Copyright (C) 2026 Qore Technologies, s.r.o.

The checks that decide whether the calling code is sandboxed or restricted (`qore_caller_is_sandboxed()`,
`qore_caller_is_restricted()`, `qore_caller_restricted_state()` and `qore_caller_sandbox_state()`, all of them the
walk `qore_caller_sandbox_state_intern()` in lib/thread.cpp) run for every change of a data provider type or field,
every new type, every copy, every write of a member of a shared object and every process-wide registration
(`SandboxManager::isProcessWideRegistrationAllowed()`, `isProcessWideRegistrationAllowedFor()`,
`createsSharedObjects()`, `checkProcessWideRegistration()`).  For trusted code the walk is at its longest, as it has
to look at the whole call stack, the thread's sandbox contexts and the provenance frames to show that no sandbox
governs the code (qore#7374).

## The flag

`qore_sandbox_seen_flag` (include/qore/intern/QoreClassIntern.h, lib/QoreSandboxManager.cpp) is true once a
sandbox manager has been created or the code of a Program has been marked sandboxed in the process.  It is never
cleared.  While it is not set, the walk returns 0 at once, the answer that it gives for code that no sandbox
governs.

- It is set with release ordering by `qore_note_sandbox_seen()`, which only the constructor of `QoreSandboxManager`
  (its only constructor: a `static_assert` next to it rules out copy and move constructors) and
  `qore_program_private::setSandboxedFlag()` call, before the manager or the Program's mark can be seen by any other
  code.
- It is read with acquire ordering by `qore_sandbox_seen()`, at the start of the walk, and at the start of the
  lookups of the governing sandbox managers (`find_thread_sandbox_manager_ref_intern()`, behind
  `qore_find_thread_sandbox_manager_ref()`, `QoreSandboxManagerHelper` and the capture of the sandbox provenance of
  every new object and closure; `qore_find_thread_sandbox_policy_manager_ref()`;
  `qore_thread_sandbox_allows_uncontrolled_apis()`), which then return no manager: a lookup can only find a
  manager that was created.

## Why it is correct

Every result of the walk that is not 0 needs a sandboxed Program (`qore_program_private::sandboxed`, set only by
`setSandboxedFlag()`, or a sandbox manager of the Program), a governing sandbox manager, or a record or mark that
code that was sandboxed made then (`ThreadData::sandboxed_caller`, `QoreSandboxContext::restricted`, the restricted
marks of classes): the base case is always a manager or `setSandboxedFlag()`, and both set the flag first.  A
thread that runs sandboxed code found its Program, manager or record through some synchronization after the flag
was set, so its acquire load finds the flag set and the walk runs as before.  A thread that finds the flag not set
gets the answer that the walk would give if it ran at the instant of the load, which is a valid execution of the
walk without the flag: the walk's own loads of a Program's flags can equally miss a store that another thread is
making.  The restriction epoch (qore#7303) is changed around every change of state that can make code restricted,
so an answer kept with an epoch is invalidated as before.

A process that creates a manager for any purpose, also a confinement of `SandboxManager::callWithFilesystemRoot()`,
loses the fast path: the flag only skips work in a process that never had a sandbox.

## The invariant and the fail-closed policy lookups

The invariant: **the flag is set while a sandbox manager exists.**  The only constructor of `QoreSandboxManager` sets
it before the manager can be published, also for a composition, a copy, the manager that denies everything
(`qore_ref_deny_all_sandbox_manager()`) and a manager that a binary module or the embedding application creates.

The fail-closed policy lookups (issue #6942) rest on it as well as the fast paths: `qore_sandbox_policy_fail_closed()`,
`QoreSandboxManagerHelper(Policy)` and `qore_sandbox_allows_uncontrolled_apis()` give a manager that denies everything,
or refuse uncontrolled APIs, only to the code of a Program that a policy governs (`qore_policy_governed_program()`:
a Program with a manager of its own or of the code that created it) when its policy cannot be resolved.  Such a
Program has a manager, so the flag is set, and no fast path answers for its code: an answer of a fast path never
takes the place of a lookup that would fail closed.  The fast path of `qore_thread_sandbox_allows_uncontrolled_apis()`
reports that it found no manager (`*found = false`), as a walk that visits none reports, so that its caller applies
the fail-closed rule as after a full walk; this matters if another thread gives the running Program a manager between
the fast path's read of the flag and the caller's check, and in a process whose invariant is broken.

`QORE_ASSERT_SANDBOX_SEEN()` (include/qore/intern/QoreClassIntern.h) asserts the invariant in debug builds, where it
is consumed or established, and is nothing in release builds:
- in the constructor of `QoreSandboxManager`, after the flag is set (every manager, the one that denies everything
  too);
- where a lookup finds a manager: `find_thread_sandbox_manager_ref_intern()` and the walk of
  `qore_thread_sandbox_allows_uncontrolled_apis()` (lib/thread.cpp), whose fast paths answer before they look;
- where the fail-closed rule decides that a Program is governed (`qore_policy_governed_program()`,
  lib/QoreSandboxManager.cpp).

A process in which `dbg_sandbox_seen_clear()` cleared the flag breaks the invariant on purpose and is exempt from the
assertion (`qore_dbg_sandbox_seen_was_cleared()`).  sandbox-trusted-fast-path.qtest (failclosed.q) checks that the
answers of the fast path about uncontrolled APIs and the file system are those of the full checks while the invariant
holds, and that with the invariant broken (debug builds only: the flag cleared while sandboxes exist) the policy
lookups of the governed code fail closed: every check is refused, as the fast path reports that it found no manager.

## Debug hooks

In a debug build of the library (tests: examples/test/qore/security/sandbox-trusted-fast-path.qtest):
`dbg_sandbox_seen()` reads the flag, `dbg_sandbox_force_full_checks()` disables the fast paths,
`dbg_sandbox_check_counts()` counts the answers of the fast path and the walks, `dbg_sandbox_fast_path_arm()`,
`dbg_sandbox_fast_path_wait_paused()` and `dbg_sandbox_fast_path_resume()` hold a thread in an answer of the fast
path (at most 60 seconds), `dbg_sandbox_seen_clear()` clears the flag so that a test can check that a way of
sandboxing a Program sets it again (it also forces the full checks, so that the sandboxes that exist still govern
their code while the flag is clear), and `dbg_sandbox_setter_counts()` counts the managers created and the calls of
`setSandboxedFlag()`.  With `dbg_sandbox_fail_next_resolutions()` armed, the fast path is not taken, so that the walk makes
the failure as before.
