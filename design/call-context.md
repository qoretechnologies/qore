# Call Contexts (qore#6245)

`get_call_context()` captures the context of a call as a `CallContext` object, and `with_call_context(ctx, code,
...)` runs code on the current thread in that context.  Module code that hands the work of its callers to a
long-lived worker thread of its own uses them so that each piece of work runs for the caller's application and
under the caller's restrictions and sandbox, instead of for no application under the worker's own restrictions
(a thread that module code starts serves no caller, qore#6208).

User documentation: `doxygen/lang/222_sandboxing.dox.tmpl`, section `sandbox_call_context`; reference
documentation in `lib/QC_CallContext.qpp` and `lib/ql_thread.qpp`.

## What a context captures

`QoreCallContext` (`include/qore/intern/QC_CallContext.h`, the private data of `CallContext`) captures what a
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
work generation (the worker keeps its own).

## Rules of `with_call_context()`

Checked in this order; every refusal raises an exception and runs nothing:

1. The context is used in the Program that captured it, else `CALL-CONTEXT-ERROR`: one module's context is not a
   capability of another.
2. If the running code has restrictions (`QoreCallContext::hasRestrictions()`: a restricted functional domain in the
   options, the caller restrictions, the lent-to restrictions, the override's caller restrictions or domain values, or
   the override's `sandboxed` flag), a sandbox (`QoreSandboxCapture::isSandboxed()`), or runs for an application, the
   context must have:
   - the same sandbox (`QoreSandboxCapture::sameSandbox()`), else `PERMISSION-DENIED`;
   - the same application, else `PERMISSION-DENIED`;
   - all of its restrictions and no positive option that it lacks, and the same override, lent call and code Program
     (`QoreCallContext::coversRestrictionsOf()`), else `PERMISSION-DENIED`.

   The restricted domains are `QDOM_ALL` without the positive options (which grant access) and without
   `PO_SYSTEM_OPS` (`PO_IN_MODULE`, a tag of module Programs).  Code without restrictions, a sandbox or an application
   (a trusted worker) can run work in any context: the context only adds restrictions, a sandbox and an application
   to it.  A context never removes a restriction or replaces a sandbox or an application of the running code.
3. The application of the context, if any, is a registered Program whose data destruction has not started
   (`qore_program_private::getReferencedProgram()`, `dataDestructionStarted()`), else `CALL-CONTEXT-ERROR`; the
   reference is held until the code has returned and the context has been restored.
4. The context is installed (see below).
5. The code is checked as code that a `MODULE_OWNED` builtin runs for its caller in another thread
   (`qore_check_module_owned_code()`, `qore_check_thread_callable()`), against the restrictions of the context: the code
   of a restricted submitter is not run with the privileges of the module.
6. The code runs with its arguments (`ProgramCallContextHelper` of the code's Program, as `call_function()`).

`with_call_context()` is in the `THREAD_CONTROL` domain and flagged `MODULE_OWNED`; `get_call_context()` has no
domain, as capturing grants nothing.

## Installation and restore order

`QoreCallContext::run()` installs the captures in the order in which `ThreadTask::run()` installs them, and they
are restored in the reverse order by their destructors, also when the code raises an exception:

| `ThreadTask::run()` | `QoreCallContext::run()` |
|---|---|
| `QoreModuleCleanupDelegateHelper` | (not a cleanup task) |
| `QoreThreadRuntimeParseOptionsHelper` | `QoreThreadRuntimeParseOptionsHelper` |
| `ProgramThreadCountContextHelper` (the task's Program) | (the code runs in the current Program; the application reference of rule 3 is held instead, declared before the helpers) |
| `SandboxScope` | `QoreSandboxCaptureHelper` (the public helper over the same scope) |
| `QoreCallerProgramScope` | `QoreCallerProgramScope` |

Contexts nest: an inner `with_call_context()` is checked against the context that the outer one installed (rule 2),
and restores it when it returns.

A thread that code started in a context inherits the context's restrictions and sandbox (`captureForThread()`), but
not its application, as for any thread that code starts.

## Tests

`examples/test/qore/threads/call-context/call-context.qtest`, with the module `CallCtxLib.qm` whose worker thread the
host starts:
- timer attribution, and the timers of the worker's own work;
- the restrictions of the work;
- a thread started in a context;
- nested contexts;
- the restore after an exception;
- the refusals of rules 1, 2, 3 and 5.

Follow-ups: the adoption by `QoreLlmTypes` (#8157) and a public C++ API for binary modules (#8158).
