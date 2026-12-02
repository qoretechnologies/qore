# Host attestation (qore#8257)

A host service (an application server, for example) needs to know whether an operation it accepts originates in an
authorized host execution context, as opposed to restricted code that reaches the same service directly, through
library modules, on threads and in tasks that it started, or through callbacks, closures or call references that it
supplied.  `HostAttestation` answers that question and fails closed on anything unknown.  The API docs (in
`lib/QC_HostAttestation.qpp`) state the semantics for users; this document records how it is implemented.

## The question

`HostAttestation::check()` is `True` only if:

1. the code that calls it is the code of the attestation's owner Program (not code compiled in another Program, not
   library code);
2. every frame of the thread's chain is the code of a Program in the allowed set (the owner and the Programs given at
   creation) or of a library module; no frame is the code of an untrusted Program (sandboxed, or with a restricting
   parse option: `qore_program_code_is_untrusted()`);
3. no provenance frame (a closure, call reference or object called with a recorded origin) is on the thread, no code
   compiled in an untrusted Program runs in another Program on it, and no foreign-language code is on it;
4. the thread's inherited state is clean (the facts of `qore_get_thread_origin_facts()`, shared with
   `getImmediateCaller()`, applied to every frame);
5. the thread's root, narrowed by the captures applied on it, is known to be clean for the attestation;
6. no module initialization or trusted build barrier is active, and the thread's records are consistent.

The whole chain is walked; grants, capability frames, policy barriers and task scopes are transparent.  The walk
(`qore_walk_call_chain()` in `lib/thread.cpp`) allocates nothing and runs only when it is asked, or at a capture once an
attestation exists.

## Recorded state

- `QoreChainOrigin` (`include/qore/intern/QoreChainOrigin.h`): a 64-bit mask (bit k: the chain is clean for the
  allowed set of attestation k) and a state, `QCO_UNKNOWN` (the zero value), `QCO_UNTRUSTED`, `QCO_CLEAN` or
  `QCO_WORKER`.  Combining two origins takes the least trusted one and ANDs the masks; combined with `QCO_WORKER`,
  the other origin is the result (two `QCO_WORKER` origins give `QCO_UNKNOWN`).
- `ThreadData::chain_origin`: the thread's root, narrowed by the captures applied (`QoreChainOriginScope`).  The main
  thread is `QCO_CLEAN` with every bit set; a thread started by `background` or `q_start_thread()` gets the origin
  captured when it was started; a thread started with `QTF_NO_SANDBOX_INHERIT`, a foreign thread and the signal thread
  are `QCO_UNKNOWN`; the workers of `ThreadPool` (and its manager) and the dispatcher and I/O threads of the
  asynchronous I/O controller are `QCO_WORKER` roots, whose loops run no Qore code below their work items: inside an
  applied capture the capture alone decides, outside one the root counts as unknown.  The previous origin is restored
  after each work item, so a reused worker carries nothing from one item to the next.
- The captures: a plain field in `ThreadArg` and `BGThreadParams`, and `QoreSandboxContext::chain_origin`, which the
  capturing constructor of the context sets for every continuation of work (`ThreadPool` tasks, asynchronous I/O
  operations and timers, `QoreSandboxCapture`).  The asynchronous I/O controller keeps a context only where it
  governs something; for code that it would not keep, a clean origin is kept in a context that carries nothing else
  (`capture_async_io_sandbox_context()`).
- The origin is computed at the capture only, never where the work runs, and only once the first attestation exists
  (`qore_host_attestation_used`, set by the first creation): before, every capture records `QCO_UNKNOWN`.  A stale
  read of the flag records `QCO_UNKNOWN`, which is safe; only a walk, the main thread's root and an explicit act of the
  broker (`runWith()`) or of the embedding application (`qore_embedder_mark_thread_clean()`) produce `QCO_CLEAN`.
- `qore_program_private::attestation_mask`: bit k is set for the Programs of attestation k's allowed set when it is
  created.  Indices are never reused (at most 64 attestations per process), so a capture made for one attestation
  never matches another, and a deleted Program in an allowed set is inert (Program IDs are never reused either).

## The call-reference and closure tag

A closure or call reference to code of a Program that is not a module's and is not untrusted itself (whose frame would
show when it runs) is tagged when untrusted code creates it, or when code creates it on a thread whose chain origin is
not clean.  The tag is a provenance context with only `QoreSandboxContext::attest_untrusted` set, in the provenance
registry of call references (`lib/CallReferenceNode.cpp`); it is set in `qore_capture_call_reference_origin()`, which
the run-time constructors of every call reference and closure call in every execution mode.  When a tagged value is
called, the existing call path pushes its provenance frame, which the walk counts; the other rules see a context that
restricts nothing (`QoreSandboxContext::isAttestTagOnly()`).  Values without a tag pay nothing per call; a tagged value
takes the generic call path.  The tag is not gated on an attestation existing, only on restricted or sandboxed code
having existed in the process (`qore_program_restrictions_seen`, `qore_sandboxed_code_present`).  Copies of a value
share its node; the bindings of `SandboxManager::bindCall()` and the capabilities keep the tag of the callback or of a
binding that they unwrap.  `HostAttestation::untrusted()` returns a binding with the tag.

For identity, a reference to the code of a Program that is in an allowed set records, besides, the Program whose code
created it when that Program is not in every allowed set that the code's Program is in
(`QoreSandboxContext::attest_creator_id`, whose current mask the walk looks up by ID; 0 once it is deleted), and the
origin mask of the creating thread when that mask lacks bits of the code's Program's mask
(`QoreSandboxContext::attest_origin_mask`): a reference that an unrestricted Program outside the allowed set created to
the host's code, or a host closure created on a thread that such a Program started, is not attested when the host calls
it.  The masks are 0 until an attestation exists, so before that this costs a load and a branch per creation.

## Foreign-language code

The language modules (python, jni, v8) push a `QoreExternalStackLocation` when their code calls Qore code; the
library counts those stack locations per thread (`ThreadData::external_stack_frames`), and the walk fails closed while
one is on the thread.  `QoreForeignRuntimeFrameHelper` lets a module mark foreign code on the stack while Qore calls
into it, with the Program that defined the code (then counted as a frame of that Program) or none (fails closed).

## Known gaps

- Work queues owned by modules do not capture the origin of their work (until `get_call_context()`, qore#6245, carries
  it); `QoreSandboxCaptureHelper` is a public class whose layout cannot change, so it does not apply the origin.
- An object of a host class that untrusted code created records nothing for the attestation: the attestation covers
  who supplied the code, not the data (host-owned queues use `capture()` and `runWith()`).
- The host timer callback of the asynchronous I/O controller runs with an unknown origin.
- A closure or call reference that host code creates while untrusted code is below it on the stack (a host service
  that stores a callback for a tenant) is not tagged: the tag tests the creating code and the thread's origin only,
  as a walk at every creation would cost the closure-creation path; hosts use `untrusted()` or `capture()`/`runWith()`.
- A reference that an unrestricted Program outside the allowed set creates to library module or builtin code records
  nothing of its creator.
- The not-clean-thread leg of the tag is not gated on an attestation existing (only on restricted or sandboxed code
  having existed): before the first attestation every thread but the main thread is unknown, so a process with
  restricted code tags the closures and references that host code creates on other threads.
