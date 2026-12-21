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
   parse option: `qore_program_code_is_untrusted()`); the code of the calling class counts as a frame of its source
   Program, also where no frame of that Program is on the chain, and a class that sandboxed code declared
   (`qore_calling_class_is_restricted()`, which also covers a class whose sandboxed Program was released) is untrusted;
   for a class whose source Program was released, the mask that the Program has now by its ID counts instead (0 for a
   Program that is gone);
3. no provenance frame (a closure, call reference or object called with a recorded origin) is on the thread, no code
   compiled in an untrusted Program runs in another Program on it, and no foreign-language code is on it;
4. the thread's inherited state is clean (the facts of `qore_get_thread_origin_facts()`, shared with
   `getImmediateCaller()`, applied to every frame);
5. the thread's root, narrowed by the captures applied on it, is known to be clean for the attestation;
6. no module initialization or trusted build barrier is active, and the thread's records are consistent.

The whole chain is walked; grants, capability frames, policy barriers and task scopes are transparent.  The records of
the thread's lent Program calls (`ThreadData::lent_program_info`, see `design/lent-program-calls.md`) are frames of the
walk, their target and their borrower, and a record that could not be pushed (`lent_program_info_failed`) fails it, so a
check in trusted code that a call through a reference carrying a lent record runs (qore#8690) answers for the borrower.
The walk (`qore_walk_call_chain()` in `lib/thread.cpp`) allocates nothing and runs only when it is asked, or at a
capture once an attestation exists.  It takes one lock: for a provenance frame that records a creator Program
(`QoreSandboxContext::attest_creator_id`), it looks up that Program's current mask by ID under the read lock of the
Program map (`qore_program_private::getAttestationMaskById()`); the write sections of that lock run no Qore code, so the
walk cannot deadlock on it.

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
- The creation (`qore_create_host_attestation_object()` in `lib/QC_HostAttestation.qpp`) reserves the index, makes the
  lookup of call references count the flag of an unclean origin (below), sets the bits of the allowed Programs,
  publishes the index's owner in `qore_host_attestation_owner`, and only then sets `qore_host_attestation_used`, so
  that a capture that sees the flag sees the masks of the attestation whose creation set it, and a creation that
  sees it sees that index's owner.  A creation that finds the flag set does not store it again, so the owner of its
  index (or the count that includes it) can still read as 0 (or too small) in another thread for a moment; the
  creator check then refuses, which fails closed.  If the allocation of the object then fails, the index attests nothing, but it still attests
  a later creation by its owner, so that a failed first creation does not leave the process without a creator that is
  attested (and a concurrent creation by the owner is not refused for want of the owner).  The creator must be
  host code on a known chain free of untrusted code; once an attestation exists, it must also be attested by an
  existing one (its owner, on a chain clean for its allowed set: `qore_host_attestation_owner` keeps the owner of each
  index), so that a tenant, also an unrestricted Program outside every allowed set, cannot use up the 64 indices.  A
  tenant that runs before the host creates its first attestation can create the first one itself: the host creates its
  attestation before it runs tenant code, which the API docs require.
- The debug hook `dbg_attest_set_creation_hook()` runs code at a stage of the next creation (after the index is
  reserved, after the lookup counts the flag, after the masks are set, after the flag is set), on the creating
  thread, so that the tests create closures and references between the steps of the creation deterministically; an
  exception that the hook raises makes the creation fail at that stage, as a failed allocation would.

## The call-reference and closure tag

A closure or call reference to code of a Program that is not a module's carries the tag
(`QoreSandboxContext::attest_untrusted`) when the host attestation's walk must not attest the code that calls it.  The
decision is made at creation, in `qore_capture_call_reference_origin()`, which the run-time constructors of every call
reference and closure call in every execution mode; it has two legs:

- Created by untrusted code (and the code is not untrusted itself, whose frame would show when it runs): a provenance
  context with only the tag, in the provenance registry of call references (`lib/CallReferenceNode.cpp`).  Only once
  restricted or sandboxed code existed in the process (`qore_program_restrictions_seen`,
  `qore_sandboxed_code_present`), which no untrusted creator can precede.  Such values take the generic call path.
- Created on a thread whose chain origin is not clean (before the first attestation, every thread but the main thread
  and the threads that the embedding application marked): a flag in the node itself (`attest_unclean_origin` in
  `ResolvedCallReferenceNodeIntern` and in `QoreClosureBase`, internal classes whose layout no module sees; the public
  `ResolvedCallReferenceNode` is not changed), set whether or not an attestation or restricted code exists.  It costs
  one load of the thread's origin and a byte at creation; the creation records nothing, takes no lock and allocates
  nothing.  The provenance lookup (`qore_get_call_reference_provenance()`) turns the flag into the tag only once an
  attestation exists: the first creation sets the top bit of the registry's entry count
  (`qore_call_reference_provenance_note_attestation()`), so that until then a call of a flagged value tests the same
  count as any other and takes the fast path.  Once an attestation exists, the lookup returns the context recorded for
  the value with the tag set (monotonic, an atomic flag), or, for a value without one, a shared never-destroyed context
  with only the tag; a flagged value then takes the generic call path.

When a tagged value is called, the existing call path pushes its provenance frame, which the walk counts; the other
rules see a context that restricts nothing (`QoreSandboxContext::isAttestTagOnly()`).  Copies of a value share its
node; the bindings of `SandboxManager::bindCall()` and the capabilities keep the tag or the flag of the callback or of a
binding that they unwrap (a binding reports the flag of the callback that it binds, and gets no entry in the
registry).  `HostAttestation::untrusted()` returns a binding with the tag.

For identity, a reference to the code of a Program that is in an allowed set records, besides, the Program whose code
created it when that Program is not in every allowed set that the code's Program is in
(`QoreSandboxContext::attest_creator_id`, whose current mask the walk looks up by ID; 0 once it is deleted), and the
origin mask of the creating thread when that mask lacks bits of the code's Program's mask
(`QoreSandboxContext::attest_origin_mask`): a reference that an unrestricted Program outside the allowed set created to
the host's code, or a host closure created on a thread that such a Program started, is not attested when the host calls
it.  This leg is computed only once an attestation exists (`qore_host_attestation_used` is tested first) and only for a
value created on a thread whose origin is clean (on another thread the flag above decides), so before the first
attestation it costs one load and a branch per creation.

## Foreign-language code

The language modules (python, jni, v8) push a `QoreExternalStackLocation` when their code calls Qore code; the
library counts those stack locations per thread (`ThreadData::external_stack_frames`), and the walk fails closed while
one is on the thread.  `QoreForeignRuntimeFrameHelper` lets a module mark foreign code on the stack while Qore calls
into it, with the Program that defined the code (then counted as a frame of that Program) or none (fails closed).

The language modules are built from other repositories, so the tests of this repository stand in for them with debug
hooks of a debug build that use the same C++ API: `dbg_attest_call_with_external_frame()` (a
`QoreExternalStackLocation` around a call of Qore code) and `dbg_attest_call_with_foreign_runtime_frame()` (a
`QoreForeignRuntimeFrameHelper` with the Program given, or none); `dbg_attest_embedder_thread()`,
`dbg_attest_mark_current_thread_clean()` and `dbg_attest_mark_library_thread_clean()` stand in for an embedding
application's foreign threads and `qore_embedder_mark_thread_clean()`.

## Tests

`examples/test/qore/security/host-attestation.qtest` runs three workers in each execution mode, on the IR tier and as
programs compiled with qcc:

- `host-attestation-worker.q`: the host's own code and each kind of tenant (restricted by its options, sandboxed by a
  restricting or a trusting sandbox, unrestricted outside the allowed set) reaching a service directly, through library
  code, threads, tasks, timers and services of the host; replays of closures, call references, method references,
  bindings, snapshots, references kept in global variables, thread-local data and exception arguments; objects and
  destructors; held and captured attestations; a deleted Program of an allowed set; the cap and the creator rule;
  foreign-language frames and embedder threads (debug hooks).
- `host-attestation-unrestricted-worker.q`: a process in which no restricted or sandboxed code ever exists, with host
  closures and references created before the attestation, at each stage of its creation
  (`dbg_attest_set_creation_hook()`) and after it.
- `host-attestation-paths-worker.q`: asynchronous I/O completions, code of a tenant that runs in another Program
  (qore#7202), module initialization (and its barrier, also unrecorded), a call site that could not be recorded,
  destructors of objects in cycles, a debugger's callbacks, a Program that a library module creates from a tenant's
  code, and a child process.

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
- A call of a closure or call reference that started before the first attestation existed is not checked again when
  the attestation is created: the lookup that applies the tag of a flagged value is made when the call starts.  The
  host creates its attestation before it runs tenant code (the creation-first rule of the API docs).
- `HostAttestation::capture()` does not require the calling code to be attested, as the design of the broker had it:
  a host-owned queue that serves any caller captures for every item, and the snapshot of a caller that is not attested
  replays as not attested (fails closed); raising an exception instead would make every such queue test the caller
  first.  `runWith()` requires an attested caller.
- `qore_embedder_mark_thread_clean()` is an exported function of an installed header: the library refuses it on a
  thread that it started (not a foreign thread) or whose origin is known already, but cannot keep native code that
  ignores the rule that binary modules must not call it from calling it; native code that is hostile to the host is out
  of the threat model.
