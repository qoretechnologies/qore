# Call Contexts (qore#6245)

`get_call_context()` captures the context of a call as a `CallContext` object, and `with_call_context(ctx, code,
...)` runs code on the current thread in that context.  Module code that hands the work of its callers to a
long-lived worker thread of its own uses them so that each piece of work runs for the caller's application and
under the caller's restrictions and sandbox, instead of for no application under the worker's own restrictions
(a thread that module code starts serves no caller, qore#6208).

User documentation: `doxygen/lang/222_sandboxing.dox.tmpl`, section `sandbox_call_context`; reference
documentation in `lib/QC_CallContext.qpp` and `lib/ql_thread.qpp`.

## What a context captures

`qore_call_context_private` (`include/qore/intern/QC_CallContext.h`, the private data of `CallContext` and the
capture of the public C++ class `QoreCallContext`, see below) captures what a
thread pool task captures for its submission (`ThreadTask`, `include/qore/intern/ThreadPool.h`), with no capture
logic of its own:

| Member | Captured with | Meaning |
|---|---|---|
| `sandbox` | `QoreSandboxCapture` | the sandbox that governs the thread (managers, budgets, interrupts) |
| `runtime_po` | `QoreThreadRuntimeParseOptions::capture()` | the run-time parse options with the application (`override.app_pgm_id`) and the restrictions; not `captureForThread()`, which drops the application on purpose |
| `caller` | `QoreCallerProgramCapture` | the caller Program of the capturing code |
| `pgm` | `getProgram()`, dependency reference | the Program that the capturing code runs in, compared by identity only |

The object is immutable, cannot be created by Qore code (private constructor), copied (`CALL-CONTEXT-COPY-ERROR`)
or serialized.  It holds the references that a task holds (sandbox managers and budgets, the dependency references
of the options and the caller capture) and the application by its ID, which is never reused.  It is not counted as
work of the module cleanup, so a context that waits in a queue does not hold up the cleanup.

Not captured: thread capability scopes (a new thread starts with none, design/thread-capability-scope.md) and the
work generation (the worker keeps its own).  `CallContext::timeLimitRemainingUs()` (and
`QoreCallContext::timeLimitRemainingUs()` / `QoreSandboxCapture::timeLimitRemainingUs()`) reports the remaining
microseconds of the tightest captured wall-time or CPU-time limit (`0` if expired, used up, or unenforceable, and
`NOTHING` / `-1` if no wall or CPU time limit applies; memory-only and stack-only limits return no time limit, nor does
a CPU time limit for each period, which starts again with each period, and captures inside a trusted build only see
budgets entered within that build).

## Rules of `with_call_context()`

Checked in this order; every refusal raises an exception and runs nothing:

1. The context is used in the Program that captured it, else `CALL-CONTEXT-ERROR`: one module's context is not a
   capability of another.
2. If a module initialization or trusted build barrier (`QoreModuleInitSandboxBarrierHelper`, checked with
   `qore_runtime_under_library_init_barrier()`) is active on the current thread, a context with a sandbox,
   restrictions, or an application is refused with `PERMISSION-DENIED`: the barrier stops sandbox lookups before
   the thread's inherited sandbox context, so applying such a context directly under the barrier would run work
   without its sandbox.  Because `restricted()` also counts restricted functional domains of the capturing Program's
   own parse options, even a host Program with e.g. `%no-filesystem` cannot apply its own context directly inside a
   build; and because the refusal holds whenever a barrier is active on the thread, a closure of a restricted caller
   invoked by a build cannot apply a context it captured itself either.  A task (`AsyncIoController::submitTask()`,
   `ThreadPool`) or `background` thread started from the build has no barrier on its own thread and applies the
   context normally.

   Note on callbacks inside a trusted build: caller closures and methods of caller-defined classes enter their own
   Program (restoring caller parse options and application ID) and push their provenance; module code called by a
   closure that library code created for a sandboxed caller keeps its sandbox and recorded provenance restrictions
   inside a build, but does not inherit the caller's parse options or application through
   `runtime_module_call_inherits_caller_restrictions()`.
3. If the running code has restrictions (`qore_call_context_private::hasRestrictions()`: a restricted functional
   domain in the options, the caller restrictions, the lent-to restrictions, the override's caller restrictions or
   domain values, or the override's `sandboxed` flag), a sandbox (`QoreSandboxCapture::isSandboxed()`), or runs for an
   application, the context must have:
   - the same governing sandbox (`qore_sandbox_context_same_governing()`), else `PERMISSION-DENIED`; the sandboxes of
     the calls that enclose either one can be different (see "Interrupts" below);
   - the same application, else `PERMISSION-DENIED`;
   - all of its restrictions and no positive option that it lacks, and the same override, lent call and code Program
     (`qore_call_context_private::coversRestrictionsOf()`), else `PERMISSION-DENIED`.

   The restricted domains are `QDOM_ALL` without the positive options (which grant access) and without
   `PO_SYSTEM_OPS` (`PO_IN_MODULE`, a tag of module Programs).  Code without restrictions, a sandbox or an application
   (a trusted worker) can run work in any context: the context only adds restrictions, a sandbox and an application
   to it.  A context never removes a restriction or replaces a sandbox or an application of the running code.
4. The application of the context, if any, is a registered Program whose data destruction has not started
   (`qore_program_private::getReferencedProgram()`, `dataDestructionStarted()`), else `CALL-CONTEXT-ERROR`; the
   reference is held until the code has returned and the context has been restored.
5. The context is installed (see below).
6. The code is checked as code that a `MODULE_OWNED` builtin runs for its caller in another thread
   (`qore_check_module_owned_code()`, `qore_check_thread_callable()`), against the restrictions of the context: the code
   of a restricted submitter is not run with the privileges of the module.
7. The code runs with its arguments (`ProgramCallContextHelper` of the code's Program, as `call_function()`).

`with_call_context()` is in the `THREAD_CONTROL` domain and flagged `MODULE_OWNED`; `get_call_context()` has no
domain, as capturing grants nothing.

Rules 1 to 5 are implemented once, in `QoreCallContextScope` (`include/qore/intern/QC_CallContext.h`), which the
C++ API uses too; rules 6 and 7 in `qore_call_context_private::run()`.

## Installation and restore order

`QoreCallContextScope` installs the captures in the order in which `ThreadTask::run()` installs them, and they
are restored in the reverse order by their destructors, also when the code raises an exception:

| `ThreadTask::run()` | `QoreCallContextScope` |
|---|---|
| `QoreModuleCleanupDelegateHelper` | (not a cleanup task) |
| `QoreThreadRuntimeParseOptionsHelper` | `QoreThreadRuntimeParseOptionsHelper` |
| `ProgramThreadCountContextHelper` (the task's Program) | `with_call_context()`: none (the code runs in the current Program); the C++ API: `ProgramThreadCountContextHelper` of the Program of the context if the thread does not run in it (see below); the references of the application (rule 4) and of that Program are held, declared before the helpers |
| `SandboxScope` | `QoreSandboxCaptureHelper` (the public helper over the same scope) |
| `QoreCallerProgramScope` | `QoreCallerProgramScope` |

Contexts nest: an inner `with_call_context()` is checked against the context that the outer one installed (rule 3),
and restores it when it returns.

A thread that code started in a context inherits the context's restrictions and sandbox (`captureForThread()`), but
not its application, as for any thread that code starts.

## Interrupts

The code that captured a context and the code that applies it have the same governing sandbox, but can be called from
different ones: a worker thread of an inner Program that was started in a call from one outer sandbox gets work from a
call from another.  Both sets count while the context is applied: the work belongs to the call that submitted it, and it
runs in the call of the code that applied it.  An interrupt of any of these sandboxes ends the work
(`SandboxManager::requestInterrupt()`; "Enclosing sandboxes" in design/cooperative-cancellation.md).

`QoreCallContextScope` marks the place with a `QoreCallBoundary`: the walk over the sandboxes of a thread's calls goes
on below it for a check and for a cancel callback, and ends there for a capture.  So what the work starts (a thread, a
task, a timer, an asynchronous operation) takes the sandboxes of the context only: it must not end later because of the
code that ran the work.  No code escapes an interrupt this way that it could not escape before: a context is applied
under the same governing sandbox only, whose code can as well give the work to a worker thread of its own.

## Tests

`examples/test/qore/security/interrupt-enclosing.qtest` has the interrupts of the work and of what it starts.
`examples/test/qore/threads/call-context/call-context.qtest`, with the module `CallCtxLib.qm` whose worker thread the
host starts:
- timer attribution, and the timers of the worker's own work;
- the restrictions of the work;
- a thread started in a context;
- nested contexts;
- the restore after an exception;
- the refusals of rules 1, 2, 3 and 5.

## The C++ API (qore#8158)

`include/qore/QoreCallContext.h` declares the public classes for binary modules, opaque (a pointer to the private
implementation each) and exported:

- `QoreCallContext`: the default constructor captures the context of the current call as a new
  `qore_call_context_private` (an empty object on a thread that is not known to Qore); `QoreCallContext(nullptr)`
  is empty.  Copies share the capture (its reference count), moves leave the source empty, and the assignments do
  the same.  `isValid()`, `restricted()` (true for an empty object), `getApplicationId()` (0 for an empty object),
  and `run(code, args, xsink)`, which is `qore_call_context_private::run()` in `EnterProgram` mode: rules 1' (below)
  and 2 to 6, with the function name `QoreCallContext::run()` in the messages of the code checks.
- `QoreCallContextHelper(ctx, xsink)`: allocates a `QoreCallContextScope` in `EnterProgram` mode, which takes its
  own reference to the capture, and keeps it if the context was applied (`operator bool`); the destructor deletes
  it, which restores the thread.  Rule 5 does not apply: the helper runs the module's own C++ code, not code of the
  submitter.

Both refuse an empty context with `CALL-CONTEXT-ERROR` before the rules; on a thread that is not known to Qore they
apply nothing and raise nothing (an exception needs the thread's data): the helper's `operator bool` is false, and
`run()` returns no value.  The last copy of a capture must be released on a thread that Qore knows, as it can release
the last references to Programs: the destructor of `QoreCallContext` ends the process with a message if it releases the
last copy (a reference count of 1) on another thread (two copies released at the same time on such threads can escape
the check).

`QoreCallContextHelper` and its constructor are `[[nodiscard]]`, and so is `QoreCallContext::run()`: a helper that is
not kept in a named variable would apply the context and restore the previous one at once, so that the work after it
would run with the worker's own privileges.  A false `operator bool` means that the work must not run; a refusal raises
an exception in the sink except on an unknown thread, and except when the Program entry fails while the sink already
holds an exception (`ProgramThreadCountContextHelper::set()` then adds none).

`EnterProgram` relaxes rule 1 for a trusted worker only: a binary module has no Program of its own, so its worker thread
never runs in the Program of the call (a foreign thread runs in none).  If the thread runs in another Program (or in
none) and the running code has restrictions, a sandbox or an application, the context is refused with
`CALL-CONTEXT-ERROR` as in `SameProgram` mode; otherwise, or if the thread runs in the Program of the context but has
not entered it (`qore_program_thread_entry_pending()`), the Program is looked up in the registry by its pointer and ID
(`qore_program_private::getReferencedProgram(p, id)`), checked after rule 3 (`CALL-CONTEXT-ERROR` if it is not
registered or its data destruction has started, or if the context was captured in no Program), and entered after the
run-time parse options are installed, as `ThreadTask::run()` enters the Program of a task (a failed entry raises its
exception, and nothing more is installed; the entry is judged by `ProgramThreadCountContextHelper::entered()`, not by
the sink, which can hold exceptions of the caller).  Rule 2 is checked against the state of the thread before the entry.
In the Program of the context, the scope does exactly what `with_call_context()` does.

The scope is created and destroyed on the same thread, and scopes are destroyed in the reverse order of their creation:
the destructor checks both, also in release builds (the thread ID and a thread-local nesting level), and ends the
process with a message on a violation, which only native code that misuses `QoreCallContextHelper` can cause, as
restoring then would corrupt the state of a thread.  The `ExceptionSink` given to it releases the Program references.
No code runs on any hot path unless a module uses the classes.  `QoreSandboxCapture` / `QoreSandboxCaptureHelper` are
unchanged: they carry the sandbox only (and the caller restrictions of the capturing code), apply it without checks, and
remain the right tool for a policy object; a `QoreCallContext` contains a `QoreSandboxCapture` and applies it with
`QoreSandboxCaptureHelper`.

Tests: `examples/test/module-cpp-api/call-context/cpp-call-context.qtest`, with the library module `CppCtxLib.qm` and
the native drivers in `examples/test/module-cpp-api/ql_cppapiuser_callctx.qpp` (the `cppapiuser` test module): the
object's semantics (copies, moves, assignments, empty objects, unregistered threads); a restricted call's context on a
foreign worker thread; each part of the context; parity of the probes of both APIs (also on the foreign thread, which
enters the Program); code run on the worker (timer attribution); nested helpers; restore after C++ and Qore exceptions;
the refusals of rules 1' (also of a restricted caller with the same sandbox in another Program), 2, 3 and 5 with the
codes of `with_call_context()`; a context captured in no Program; a failed Program entry (entry handler); capturing
without a functional domain and the restricted domains of rule 2 (positive options and `PO_IN_MODULE` are no
restrictions); concurrent copies.

Follow-ups: the adoption by `QoreLlmTypes` (#8157).
