# Lent Program Calls

A `Program` object is a capability: its methods that run the Program's code (`callFunction()`,
`callFunctionArgs()`, `callStaticMethod()`, `callStaticMethodArgs()`, `run()`, the references of
`getCallReference()`, the expressions of `getExpression()`, and the reflection API, qore#8670) run it with the freedom
of that Program.  When code restricted from external information (`PO_NO_EXTERNAL_INFO`) makes such a call into a
host Program that is not restricted from it, the call is a *lent call*: the host's code answers the requests of
external information as the borrower would (qore#7678, qore#7693).  The user documentation is
`sandbox_lent_program_information` and `sandbox_lent_program_callables` in `doxygen/lang/222_sandboxing.dox.tmpl`.

## The record

`ThreadData::lent_program_info` is the stack of the active lent calls of the thread, innermost last; each record is
`{target, borrower}`: the host Program called and the borrower's Program (nullptr if none was on the stack, which
gives no Program's information).  `lent_program_info_failed` counts the records that work on the thread could not push
(out of memory): while it is not 0, the code answers as for a borrower that is not known (fails closed).

`QoreLentProgramInfoHelper` pushes a record for a call, decided in the calling code's context before the call switches
to the target (`qore_lent_call_needs_record()` in `lib/thread.cpp`): no record if the calling code may read external
information, if the target is restricted itself and has a temporary directory of its own, or if the target is the
borrower's own Program.  A helper that cannot push refuses the call (`outOfMemory()`).  The push itself is
`qore_push_lent_program_record()`, which `ProgramThreadCountContextHelper` also calls when the code of a Program that
module code created is entered for a caller (qore#8703, `design/sandbox-provenance.md`): its records are the same
records, so every check below that reads them applies to the code of such a Program too.

The code of a module-created Program that runs for a restricted caller (entered through a method or the destructor of
one of its objects, a closure or a call reference of its code) so gets every refusal of a lent call: a builtin of the
DEBUGGER domain unless every borrower allows the debugger, the `ProgramControl` and `DebugProgram` operations (also by
module code that it calls), a child Program of its own Program (`qore_lent_call_check_child_program()`), an object of
one of its own classes by name or from data (`create_object()`, deserialization: `CREATE-OBJECT-ERROR`) and an import
from it, and a reference that its code makes by name (`get_call_reference()`) carries the record, so it answers for the
caller also when trusted code calls it later.  This fails closed on purpose: the module keeps the Program for all of
its callers, and its code that runs for a restricted caller is that caller's call, so a child, an object, an import or
a debugger that it made would answer for the module's Program outside of the call, which a record cannot follow.  A
module whose Program does these things only for its own purposes (a child of its Program, objects of its classes by
name) gets the refusals while it serves a restricted caller; exempting a module-created Program from the object, child
and import refusals (as module code is exempt) is a possible follow-up.  A record decision made while a carried
record could not be pushed (`lent_program_info_failed`) takes the slow path of `qore_lent_call_needs_record()`, which
records the call without a borrower (fails closed), not its fast path for trusted code, which assumes that no record
applies.

The host attestation's walk of the chain (`qore_walk_call_chain()`, `design/host-attestation.md`) counts each record's
target and borrower as frames and fails while `lent_program_info_failed` is not 0: `HostAttestation::check()` answers
for the borrower inside a lent call, also in trusted code that a carried reference runs; the records must stay frames
of the walk.  The debugger-only records (below) are not frames of the walk: the walk is as without them.

## Debugger-only records

A borrower that may read external information but does not hold the DEBUGGER domain
(`qore_program_holds_debugger_domain()`: neither `PO_ALLOW_DEBUGGER` nor `createsUnrestrictedPrograms()`, such as a
Program restricted only with `PO_NO_PROCESS_CONTROL`, or a locked or sandboxed one) gets a *debugger-only* record
(`QoreLentProgramRecord::debugger_only`) when it calls a target whose own options have `PO_ALLOW_DEBUGGER`
(qore#8782): without a record, the DEBUGGER checks below would never run for it, and the target's debugger would give
it the control of any Program.  `qore_lent_call_needs_record()` decides it where it would otherwise make no record
because the caller may read external information: it reads the target's `PO_ALLOW_DEBUGGER` first (a plain read, so a
call of a target that does not allow the debugger costs only that), then asks the predicate about the borrower, which
takes no lock: it reads the borrower's options, then its locks (`po_debugger_locked`, `po_locked`), which are set
once and never cleared after construction, so that an answer that the borrower holds the domain was true when its
options were read.  In the fast path the borrower is the current Program; otherwise
`qore_lent_call_needs_debugger_record()` determines it as for any record (`qore_get_information_calling_program()`,
with the handling of a borrower that is the target).  When the borrower's own code runs in a call with a
debugger-only record, the call is a part of that call: its record names the borrower of that call (or none, which
fails closed), as a nested call of a borrower restricted from external information names the outer borrower, so every
debugger-only record names a borrower that does not hold the domain, also the record that a thread, a call reference
or an object carries from an inner call of a chain (B calls H1, which calls H2).  A borrower that is not known (module
or builtin code with no Program on the stack) gets a record without a borrower (fails closed) only while the thread
carries restrictions, a sandbox or a lent call (`qore_thread_carries_debugger_restrictions()`: the restrictions of the
code that started the thread, a provenance or capability frame, a policy barrier, a lent record or a failed one, a
sandbox); module code on a thread that carries nothing, such as a thread of a module that trusted code loaded, runs for
trusted code, which holds the domain.  Otherwise a target that does not allow the debugger gets no record: its code
cannot use the debugger, and module code could do for the borrower what it does.  The nested case is decided for such
a target too, but only while a record is on the thread (the slow path).  A borrower that holds the domain (the common
case of trusted code) gets none either.  As every record, it is decided only once a Program has had a restriction or
may not hold the DEBUGGER domain (`qore_lent_records_possible()`, which `QoreLentProgramInfoHelper`,
`QoreCarriedLentCall::captureFor()` and the entry of a module-created Program test first): besides
`qore_program_restrictions_seen`, `qore_program_debugger_lack_seen` is set, never cleared, when a Program is locked
(every assignment of `po_locked` that locks it, also that of `setParent()` for a child of a parent with
`PO_NO_CHILD_PO_RESTRICTIONS`), sandboxed (`setSandboxedFlag()`) or given options that its creator passes on
(`qore_note_program_parse_options()`, for options with `getCreatorRestrictions()` and neither
`PO_NO_CHILD_PO_RESTRICTIONS` nor `PO_ALLOW_DEBUGGER`), the states in which `qore_program_holds_debugger_domain()` can
be false, so that a borrower that is only locked or sandboxed gets its record also in a process where no Program has a
restricting option.  The entry of a module-created Program makes its own record also when the innermost record for the
Program is a debugger-only one, which decides nothing for information.  A target restricted from external information
with a temporary directory of its own (a tenant host), which needs no record for information as it answers for itself,
gets a debugger-only record when it allows the debugger and its borrower does not hold the domain or is not known,
decided as for a borrower that may read external information: also when the borrower's own code runs in a call with a
debugger-only record, when the thread carries the decision, and, for a tenant host that does not allow the debugger,
while a lent call is recorded on the thread, so that a call that its code makes finds the record.  A thread that
carries the decision is decided for it also where the Program found for the call holds the domain, unless code of that
Program is on the thread's stack and no record of the thread that lacks the domain names it as the borrower (a call
reference that trusted code made runs for trusted code; the code of a host that a borrower without the domain called
runs for that borrower's chain, also in a thread that a host that it called started): the Program found is otherwise
the caller of the Program whose module code started the work (`qore_lent_code_runs_for_itself()`).  On a thread that
carries the decision together with a record of a chain without the domain (`qore_thread_runs_for_lacking_chain()`),
all code runs for that chain for the DEBUGGER checks: only the innermost record is carried, so the Programs that were
targets in the chain, whose closures can run on the thread, are not known (fails closed; a call reference that trusted
code made and that runs on such a thread does not get the debugger either).  Work that such code hands on again (a
thread, a task, an asynchronous step, a call reference made by name) carries, where no record targets the code's
Program, a debugger-only record of that Program for the borrower of the innermost record of the thread that lacks the
domain (`qore_lent_carried_record()`), so that the work, and the code of that Program that it runs, also a call
reference called later on a thread that carries nothing, runs for the chain too; an information record of the chain is
not carried on as such.  A Program that such code creates loses only the options of the DEBUGGER domain (no record
applies to it, so it is neither locked nor restricted otherwise).  The initialization of a library module that is loaded
on such a thread carries no record of the chain: its threads, tasks and asynchronous steps still carry the thread's bit
(fails closed), and its call references carry nothing.  A closure (or a reference made with `\f()`), which carries no
record, runs for the Program that made it when it is called later on a thread that carries nothing, as a closure
returned from a lent call does.

Only the innermost record is carried to a thread, a call reference or an asynchronous step, so the chain that it was
made in is carried with it as one bit (`QoreLentProgramRecord::lacks_debugger`, `QoreCarriedLentCall`,
`QoreThreadRuntimeParseOptions::lent_lacks_debugger`, `QoreSandboxContext::lent_lacks_debugger`), computed where the
work is handed on by `qore_lent_capture_lacks_debugger()`: set if any record of the thread, of either kind, has a
borrower that does not hold the domain or is not known, or carries the bit, if a record of the thread cannot be pushed,
if the thread carries it (`ThreadData::thread_lent_lacks_debugger`), or, for a thread, a task or an asynchronous step,
if the nearest Program on the stack that is not a module's does not hold the domain and is not the target of a lent
call on the thread (its code runs for the borrower of that call, which the records decide; a Program that the target's
code calls back into, which calls the target again without a record of its own, is decided for the borrower of the
outer call, as `qore_get_information_calling_program()` decides it).  The bit is needed for a chain
whose innermost record names a borrower that holds the domain (D, which does not, calls H1, whose code calls R, a
Program restricted from external information that allows the debugger, whose code calls H2: the record of H2 is an
information record for R), and for the work of module code that a borrower without a record (one that is only locked)
called.  The work that the options of a thread, a task or a step install sets the bit on the record that they push
and on the thread (`ThreadData::thread_lent_lacks_debugger`, restored with the options, hidden with the records by
`QoreLentCallMaskHelper`), as does the work of a `QoreSandboxCapture` (`QoreSandboxCaptureHelper`, which saves the
thread's bit with the restrictions that it replaces; if it cannot save them, it adds the bit, failing closed); a call
reference sets it on its record only.  The options of work that runs as part of the capturing code's call
(`QoreThreadRuntimeParseOptions::lent_decided`: those of `captureWithLentCall()`, `captureForThreadWithLentCall()`
and of an asynchronous step) and a `QoreSandboxCapture` replace the thread's bit, as they replace the restrictions,
so that a long-lived worker thread does not keep the bit of the borrower of its earlier work; the options of the
callbacks of later events (`capture()`, such as those of a `CallContext`) do not carry the decision: they carry no
lent call and no bit, so the work that module code runs in such a context on a thread of its own, with no Program on
the stack, is decided as the module's own work (a boundary: such callbacks run for whoever registered them, as the
callbacks of later events do in a lent call); they never clear the bit of the thread either.
A task of a thread pool decides the bit once, for its `QoreSandboxContext` and its options.  The
DEBUGGER checks count a record with the bit, or a thread with it, as a borrower that does not hold the domain
(`qore_lent_record_lacks_debugger()`); `qore_thread_carries_debugger_restrictions()` counts the thread's bit, so that
a call whose borrower is not known is recorded; the readers of information ignore it.  The bit is computed only where
work is handed on, never in the fast path of a lent call; trusted code holds the domain, so what it hands on does not
carry it.

Only the DEBUGGER checks read a debugger-only record: `qore_lent_program_refuses_debugger_builtin()` (which finds the
record of the code's Program with `qore_find_lent_program_info(..., true)`), `qore_lent_call_check_debugger_class()` and
`qore_lent_call_positive_options()` (both through `qore_lent_call_record_applies(td, true)`), each of which then reads
every record of the thread, both kinds; and `qore_lent_call_check_program_control()` reads one of a sandboxed borrower
(below).  Where the chain lacks the domain (a debugger-only record or an information
record whose borrower lacks it or that carries the bit, or the thread's bit), `qore_lent_call_positive_options()`
removes both options that make a Program hold the domain (`debuggerDomainOptions()`: `PO_ALLOW_DEBUGGER` and
`PO_NO_CHILD_PO_RESTRICTIONS`, with which `createsUnrestrictedPrograms()` would let the Programs that the new Program
creates have `PO_ALLOW_DEBUGGER`).  When every record is a debugger-only record, it reports that no record of external
information applies, so that a Program created in such a call does not take `PO_NO_EXTERNAL_INFO`, and that the Program
need not be locked: instead of the lock of every option (`po_locked`), which a record of external information sets, the
Program gets `po_debugger_locked` (`CallerCreationRestrictions::debugger_lock`), so that only those two options cannot
be set (`checkSetParseOptions()`, also by `replaceParseOptions()` and `forceReplaceParseOptions()`), its other options
stay settable, and `createsUnrestrictedPrograms()` is false for it, so that the Programs that it creates are locked as
for a creator with restrictions (`restrictForCreator()`) or are its locked children.  Every other reader skips it
(`qore_lent_program_record()`, `qore_find_lent_program_info()` without its flag, `qore_lent_call_record_applies(td,
false)`): the call answers the requests of information, the imports, the grants and the children as the host, as
without a record, and, for a borrower that is not sandboxed, the `ProgramControl` operations too.

A debugger-only record of a sandboxed borrower refuses the operations that give the code, the data or the control of a
Program as well (`qore_lent_call_check_program_control()`, see below; qore#9624): module code that the host's code
calls in the call, which the DEBUGGER domain of the call does not decide, would otherwise make them for the borrower,
while the same module called by the sandboxed borrower directly is refused them where it makes them by name
(`call_static_method()` and the like: a builtin found at run time is decided for the sandboxed caller's DEBUGGER
domain), so the call would give the borrower more than the module.  A call of the module whose variant was fixed when
the module was parsed is checked against the caller for the external-information domain only
(`QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS`), so a module that trusted code gives the sandboxed borrower can make such
calls for it directly: that module is the trusted code's grant, and the call refuses them all the same.  A borrower
that is only locked or restricted by its parse options may call such a module directly (module code that acts for it is
not refused the DEBUGGER domain), so its call refuses nothing more.  Whether the borrower is sandboxed is decided when
the record is made, while the borrower is alive (`QoreLentProgramRecord::sandboxed_borrower`, by
`qore_lent_new_record_sandboxed()`: `qore_program_is_sandboxed()` of the borrower, or, for a borrower that is not known,
or a borrower that is not sandboxed on a thread that carries the decision that it acts for one that does not hold the
DEBUGGER domain, whether the calling code is sandboxed, `qore_caller_is_sandboxed()`), and is inherited by every record
made while a record of the thread has it, so
that a nested call (B, H1, H2) is a part of it; the work and the callables of the call carry it with the record
(`QoreCarriedLentCall`, `QoreThreadRuntimeParseOptions::lent_sandboxed_borrower` and
`QoreSandboxContext::lent_sandboxed_borrower`, set when any record of the handing-on thread has it), without reading
the borrower, which may be gone by then.  Work that the call hands on (a thread, an `AsyncIoController` timer or
asynchronous step) gets it by two carriers that are set from the same carried record
(`qore_lent_carried_record()`) while the call is alive: the copy in the runtime options that the work captures
(`QoreThreadRuntimeParseOptions::addLentCall()`: a thread's options, and a timer's when the code that adds it
restricts anything) and the copy in its `QoreSandboxContext`, which the `AsyncIoController` worker installs for the
step or timer callback (`AsyncIoControllerPriv`); a thread has only the first, and a timer of code that restricts
nothing only the second.  The code of such work that makes no further lent call (a closure of the module or of the
host run by the timer or the thread) runs with the carried copy pushed as its record: no new record is decided for
it (`qore_lent_new_record_sandboxed()` is not called), so it is refused only by the flag that it carries, and each
carrier must keep the flag; the work of a capture that calls the host again (a call reference) decides a new record,
as above.  A record is not deduped into the record before it that does not have it
(`qore_push_lent_program_record()`).  The work and the callables of the call carry it as the other records
(`QoreCarriedLentCall`, `QoreThreadRuntimeParseOptions` and `QoreSandboxContext` keep its flag), taking the record of
external information first when the code has one (`qore_lent_program_record()`), else the debugger-only record
(`qore_lent_program_debugger_record()`).  A reference to a method of an object made by name in such a call is made
without the record, as before (its methods run as their class's code, as they do when the borrower calls them on the
object), and `QoreCarriedLentCall::isForBorrower()` is false for a debugger-only record.  A record that cannot be pushed
is counted in `lent_program_info_failed`, which fails closed for everything, as for any record: also a debugger-only
record that cannot be pushed (out of memory) refuses the call, and while one is counted the information of the thread is
refused as well (`qore_lent_program_record()` returns the failed record, for which no borrower is known), not only the
debugger.

## Who the record applies to

- `qore_lent_program_record()`: the record whose target is the nearest Program on the stack that is not a module's
  (module code acts for its caller).  It decides `qore_caller_may_read_external_info()`,
  `qore_get_information_calling_program()` and the other questions of the domain.  A module function that forwards a
  call by name (`call_function()`, a call reference that it makes) runs in the module's Program, so the call is
  decided for the module code's caller, as the record of the nearest Program that is not a module's says.  Module code
  is not refused the debugger's handles in a lent call (a `ProgramControl` of any Program, `getAllPrograms()`): the
  module grants what it gives its caller, as it does outside a call; only the operations that grant code, data or
  control (`createEvalProgram()`, `setGlobalVarValue()`, the imports, breakpoints) and the getters that read a
  Program's definitions, its source labels or the paths of its files (`getDefine()`, `getAllDefines()`,
  `getSourceFileNames()`, `getSourceLabels()`, `getStatementIdInfo()`, `getScriptDir()`, `getScriptName()`,
  `getScriptPath()`) are refused in the call.
- `qore_lent_program_refuses_external_info_builtin()`: the functions of the external-information domain are refused to
  the code of the target itself (the thread's current Program, if it is not a module's), not to module code that it
  calls.
- The nearest Program starts with the thread's current Program, so a builtin that a method of the Program object
  calls in the target (`hp.callFunction("get_call_reference", ...)`, which makes the target current for it) is
  decided as the target's code.  `Program::callStaticMethod()` of a builtin class does not make the target current:
  the method runs as the caller's own call (a timer that `AsyncIoController::addTimer()` adds then is the caller's).
  The module code that a sandboxed borrower reaches this way (a static method of a module class that the target
  imported), or from a Program that the borrower made, has the borrower as its immediate caller, so it takes the
  borrower's restrictions, and its external-information builtins are refused (qore#9153), while the module code that
  the target's own code calls answers for the target (`lent-program-imports.qtest`).

- Imports (qore#8782, decision C): a function, a class, a global variable or a hashdecl that a Program imported
  from a Program that is not a module's (`Program::importFunction()`, `importClass()`, `importGlobalVariable()`,
  `importHashDecl()`) is a grant of the Program that it is imported from: its code runs there and answers for it,
  also in a lent call, as an import is that Program's explicit act.  Imported module code acts for its caller, as
  all module code does.
- An import cannot be made from the target of a lent call during the call, as it would not be the target's act
  (`qore_lent_call_check_import()`, called by the import builtins before the source's export): its source is the
  thread's current Program (`getProgram()`), which is the target while a method of its Program object runs a builtin
  in it and while its own code runs, and the imported code or data would then answer for the target in a Program of
  the borrower, outside of the call.  It is refused if the record of `qore_lent_program_record()` names the source,
  or while a record could not be pushed (fails closed: then no import is made by any code of the thread, module
  code and the borrower's own code included); an import of module code, whose Program is not the record's target, is
  not affected otherwise.
- A child Program of the target cannot be made during the call either (`qore_lent_call_check_child_program()`, called
  by both `Program` constructors before the child is created): a child inherits the public functions, classes, global
  variables, constants and hashdecls of its parent, and, whatever its options (`PO_NO_USER_API` included), the
  typedefs and enums of the root namespace (qore#8910), which can name a class that is not public; they would answer
  for the target in the child as an import would.  Only an independent Program, which has no parent, is allowed.
  Module code's child of its module's Program is allowed, as its parent is not the target (but not while a record
  could not be pushed).
- Any Program created during a lent call also receives `PO_NO_EXTERNAL_INFO`, only receives positive parse options
  (`QoreParseOptions::POSITIVE_OPTIONS`, such as `PO_ALLOW_DEBUGGER`, `PO_ALLOW_INJECTION`,
  `PO_ALLOW_WEAK_REFERENCES`, `PO_ENABLE_DEBUG`, and `ALLOW_OPAQUE_REFERENCES`; `PO_ALLOW_REPARSE` is kept and
  `PO_NO_CHILD_PO_RESTRICTIONS` is cleared) that every borrower in the active lent-call chain
  (`qore_lent_call_positive_options()`, using `qore_program_holds_debugger_domain()` for `PO_ALLOW_DEBUGGER`) allows,
  and its options are locked (`qore_program_private::getCallerCreationRestrictions()`,
  `applyCallerCreationRestrictions()`, and `qore_program_private_base::qore_program_private_base()` before
  `setDefines()`, qore#9559); if a borrower is unknown or a lent record could not be pushed
  (`lent_program_info_failed`), it receives none (fails closed).
- The DEBUGGER domain of the target's code is decided for the borrowers, with both kinds of record (see "Debugger-only
  records"; `qore_lent_program_refuses_debugger_builtin()`, checked with the external-information domain in
  `check_sandbox_restricted_builtin()` for every call of a builtin, and in `qore_check_builtin_member_code_domain()`): a
  builtin of the domain (the functions and methods declared with it, such as `get_thread_vars()`, `get_local_vars()` and
  `Program::getThreadVars()`, and every method and constructor of the classes of the domain, `ProgramControl`,
  `Breakpoint` and `DebugProgram`, whose variants take the domain of their class) that the target's own code calls (not
  module code that it calls) raises `INVALID-FUNCTION-ACCESS` unless every borrower of the lent calls on the thread's
  stack holds the DEBUGGER domain (`qore_program_holds_debugger_domain()`); a record that could not be pushed refuses it
  (fails closed).  Otherwise a target that allows the debugger would give a borrower that does not the `ProgramControl`
  of any Program (`resolveProgramId()`, `getAllPrograms()`), whose `createEvalProgram()` makes a child that runs that
  Program's code with its rights outside of any call, and whose `setGlobalVarValue()` writes its globals (qore#8782).
  The domains that a call decides (`QORE_CALL_DECIDED_DOMAINS`: these two and the uncontrolled API domain) keep a
  builtin constructor off the call without a `CodeEvaluationHelper` (`getDirectBuiltinConstructor()`), which would not
  make the check.  A closure or a call reference that the target's own code makes and hands to the borrower, called
  after the call, is the target's grant (decision C) and uses its debugger: a Program that allows the debugger must not
  hand out such code.
- No object of a class of the DEBUGGER domain (also by a base class, such as a module's subclass of `DebugProgram`
  like `LineCoverage::Recorder`) is created while a lent record applies to the calling code, also module code, unless
  every borrower of the lent calls on the thread's stack allows the debugger (`qore_lent_call_check_debugger_class()`,
  `INVALID-FUNCTION-ACCESS`; fails closed).  The object outlives the call: the builtin base constructor of a module's
  subclass runs as module code, which the rule above does not decide, and the borrower would use the debugger with the
  object after the call.  The check is made by the constructors of `DebugProgram` and `Breakpoint`, which every object
  of a class of the domain runs (a module cannot declare the domain, and the constructor of `ProgramControl` always
  raises an exception), not in the construction of every object, and by `Breakpoint::copy()`; a builtin class added
  to the domain calls it too.
- In work that runs only module code, such as a thread that module code starts in a lent call, which carries the
  record of the call (see "Work and callables"), the record applies to the two rules above (and the next one),
  although no Program that is not a module's is on the stack to find it by (`qore_lent_call_record_applies()`); not
  to the initialization of a library module (one of the module path) loaded in a lent call, which is not a call by
  the Program that loads it (a module-init barrier); a module loaded by a path outside the module path has no barrier,
  as its initialization is the loading code's.
- The callbacks of a debugger (`qore_debug_program_private::onStep()` and the others) run with the lent records of the
  thread hidden (`QoreLentCallMaskHelper`): a lent call can trigger them on its thread, but the debugger's code acts
  for the code that holds the debugger (a borrower without the debugger makes none in a call), not for the call;
  otherwise its operations that a lent call refuses would fail in a call of a Program that it debugs.  A lent call
  that the callback's code makes has its own record, and the code that the callback runs implicitly (the destructors
  of the values that it releases) runs without the records too.  The callbacks of a debugger that a host attached to
  itself so act for the host in a borrower's call: such a debugger must not give the borrower what it reads.
- No operation that gives the code, the data or the control of a Program runs while a lent record of a borrower
  restricted from external information applies to the calling code (`qore_lent_call_check_program_control()`,
  `PROGRAM-ERROR`), whatever Program it is made on and whether the borrower allows the debugger or not, nor while a
  debugger-only record of a sandboxed borrower, or of a chain with one, applies to it (`PROGRAM-ERROR` naming sandboxed
  code that does not hold the DEBUGGER domain; qore#9624); a debugger-only record of a borrower that is not sandboxed
  refuses none of them, as that borrower may call the module that makes them directly as well:
  `createEvalProgram()`, `getGlobalVariable()`, `getGlobalVars()`, `getDefine()`, `getAllDefines()`,
  `getSourceFileNames()`, `getScriptDir()`, `getScriptName()`, `getScriptPath()`, `setGlobalVarValue()`,
  `getTopLevelLocalVars()`, `cancelThread()`,
  `assignBreakpoint()`, `deleteAllBreakpoints()`, `getBreakpoints()`, `getStatementIdInfo()` (with or without its
  breakpoints: its result has the statement's source label), `getSourceLabels()`,
  `Breakpoint::assignProgram()`, which assigns a breakpoint as `assignBreakpoint()` does, the methods of a
  `DebugProgram` that act on a Program given to them (`addProgram()`, `removeProgram()`, its data breakpoints,
  `attachThread()`, `jumpThread()`, `getJumpTargets()`, `breakProgram()`, `breakProgramThread()` and
  `setProgramTerminating()`) and `waitForTerminationAndClear()`, which removes all of its Programs (not its destructor),
  and the functions and methods that read or write the local and thread-local variables of a Program:
  `get_local_vars()`, `set_local_var_value()`, `get_thread_vars()`, `set_thread_var_value()`, `Program::getThreadVars()`
  and `Program::setThreadVarValue()`.  A borrower that allows the debugger can call them with its own debugger, but not
  with the code of the Program that it was lent.  The rule for the getters: every method that returns a source label
  or a path is refused.  The methods that only describe a Program, which give no value, code, label, path or control
  of it, are not refused: `getProgramId()` (the ID that the caller's object has already), `getParseOptions()` and
  `getTimeZone()` (its settings), `isDefined()` and `existsFunction()` (whether a name exists, without its value or
  code), `getThreadList()` (the IDs of its threads), `getStatementIds()`, `findStatementId()`, `findStatementIds()` and
  `findFunctionStatementId()` (statement IDs only: the find methods take a label and only confirm a label that the
  caller already knows, they do not return one), and `getStepInTargets()` and `findFunctionVariants()` (they return
  the names of calls and their signatures, for a debugger, but no label or path) (the code
  of the target can use them in a call only when every borrower holds the DEBUGGER domain, as above; a borrower that
  does not reaches them only through module code), nor are the other methods of a `Breakpoint`, which act on the
  breakpoint, whose statements are of the Program that it is assigned to, and the methods that get the `ProgramControl`
  of a Program (`getProgram()`, `resolveProgramId()`, `getAllPrograms()`), whose operations are refused as above.
  Unlike the DEBUGGER domain above, the rule also applies to module code that the target's code calls in the call (such
  as `DebugProgramControl::evaluateExpression()`, which makes an eval Program), for both kinds of record that refuse
  them: the operation is refused whatever code makes it while the record applies (with the module-init barrier and the
  work that only module code runs as above).

## Work and callables

- Work that the code starts in a lent call runs as part of it: a thread, a `ThreadPool` task, an operation or task
  of the `AsyncIoController`, a one-shot timer.  The captures (`QoreThreadRuntimeParseOptions::captureWithLentCall()`,
  `captureForThreadWithLentCall()`, the sandbox context of `QoreSandboxContext`) take the record of
  `qore_lent_program_record()`, or else a debugger-only record (`qore_lent_program_debugger_record()`); the context of
  an asynchronous operation is kept for a debugger-only record also when it carries nothing else
  (`capture_async_io_sandbox_context()`).  The work pushes it when it runs (`QoreThreadRuntimeParseOptionsHelper`,
  `QoreSandboxCaptureHelper`).
- Code registered for later events (a signal handler, thread initialization code, thread entry handlers, an exit hook,
  a repeating timer callback, a frame callback, a warning callback, a mutation observer, a lazy builder) is not part
  of the call: the captures use `capture()` / `captureForThread()`.  A call reference that is registered carries its
  own record, if any (below).
- A call reference that a builtin makes from a name carries the record (`QoreCarriedLentCall`, held by
  `FunctionCallReferenceNode` and `StaticMethodCallReferenceNode`):
  - `get_call_reference()` and `<object>::getCallReference()` take the record of the lent call that they run in
    (`get_call_reference_by_name()`, `QoreCarriedLentCall::captureInCall()`), whether the target's code or a method
    of the Program object called them: the name can be the borrower's in either case;
  - `Program::getCallReference()` takes the record that a lent call of the Program from the calling code would make
    (`QoreCarriedLentCall::captureFor()`), decided when the reference is made.  The reference also keeps the flag of
    qore#7678 (`setLentProgram()`), which decides each call in the calling code's context.
  Each dispatch of such a reference pushes the carried record (`QoreCarriedLentCallHelper`; a record that cannot be
  pushed is counted in `lent_program_info_failed`), then makes the qore#7678 decision.  A reference that carries a
  record fails `ResolvedCallReferenceNodeIntern::creatorContextIsCurrent()`, so every fast call path takes the
  generic dispatch, which pushes it, except the runtime's fast call of a reference to a function of another Program
  that it holds (`qore_rt_try_call_function_reference_held()`): it pushes the record itself first and marks the
  reference as applied (`ThreadData::carried_lent_applied_ref`, `qore_carried_lent_call_applied()`) for its
  admission only (`QoreCarriedLentCallHelper::endApplied()`), so a call of the same reference in the callee pushes
  the record again.
- What cannot carry the record is refused when a builtin makes it by name in a lent call (fails closed): a
  reference to a method of an object (`qore_call_reference_carry_lent_call()`, `CALL-REFERENCE-ERROR`; except a
  reference to a method written in Qore whose class hierarchy is all the borrower's own code, by the Program that
  defined each class (`qore_lent_call_borrower_code_class()`), on an object without a class of the host: it runs as
  the borrower's code and is made without the record, while a builtin method or variant would run in the Program
  that made the reference or of the object, and a static method of a host class that a name with a class resolves
  to through any object is the host's code) and an object
  of a class of a Program that answers for the host (`qore_lent_call_check_object_by_name()`, `CREATE-OBJECT-ERROR`),
  whose methods would run outside the call: in `create_object()` and `create_object_args()`, in the library's
  constructor API for C++ code (`QoreClass::execConstructor()`, `execConstructorVariant()`,
  `qore_lexical_reflection_construct()`: the constructors of the reflection API, also of a reflection module built
  before the check, and of any binary module) and for the class names in the data of a deserialization
  (`QoreSerializable`).  The library's own construction of an object that the code makes itself (the instance of an
  exec class, a `new` whose class an AOT build resolves at run time) uses `qore_class_exec_own_constructor()`, which
  does not check: it is a hand-out, as `new` is.
- What the target's own code makes in a lent call without a name (a closure, a reference with the `\` operator, an
  object with `new`) is a hand-out: it runs as the target's code when it is called later.  A value
  that the borrower fetches by name from a global variable of the Program and that holds such code is refused
  (`qore_value_holds_host_code()`), except references that a Program object gave and references that carry the
  record of a lent call of the fetching borrower itself (`QoreCarriedLentCall::isForBorrower()`): the borrower of a
  carried record is fixed when the reference is made, so another borrower would get answers for the first one.
- The builtins of the target that return values the target stored are fetches by name too: `get_global_vars()`,
  `get_thread_data()`, `get_all_thread_data()`, `remove_thread_data()` (a refused removal removes nothing) and the
  static `Program::getAllDefines()` (reached with `call_static_method()`) apply the same check
  (`qore_program_check_fetched_code_value()` with the builtin's own Program), so that
  `Program::callFunction("get_global_vars")` gives the borrower no more than `Program::getGlobalVars()`.  The
  process-wide registries (`get_app_registry()`, `get_module_option()`) answer nothing there: their own rule
  `qore_host_registry_refused()` honours the record of a lent call for a sandboxed borrower (or one that is not
  known: fails closed), so that the code of the target answers as the borrower would; a borrower restricted by parse
  options only reads the registries directly, so a lent call gives it no less.  The shared classification
  `qore_calling_code_is_restricted()` does not honour the record: the target's code stays the host's code for its
  other users, such as `defer_thread_cancel()`, which protects the host's cleanup in a lent call too.  A handle to a
  function of the target that the reflection API makes by name or in a list (`Function::forName()`,
  `Function::findAllRegex()`, and `getFunction()`, `getFunctions()`, `getVariant()`, `getVariantArgs()` and
  `getVariants()` of `Namespace`) is refused (`qore_lent_call_check_function_by_name()`, `REFLECTION-ACCESS-ERROR`):
  it cannot carry the record.

## Regression coverage

- `examples/test/qore/security/lent-program-information.qtest`, `lent-program-threads.qtest`: the rule and the work
  of a lent call (qore#7678, qore#7693)
- `examples/test/qore/security/reflection-sandboxed-override.qtest`: the reflection API (qore#8670)
- `examples/test/qore/security/lent-program-callables.qtest`: the callables and timers that builtins make in a lent
  call, the hand-outs and the fail-closed paths (qore#8690)
- `examples/test/qore/security/lent-program-imports.qtest`: imports, child Programs, the DEBUGGER domain and the
  `ProgramControl` operations in a lent call, and their fail-closed paths (qore#8782)
- `examples/test/qore/security/lent-program-allow-options.qtest`: the positive options of a Program created in a lent
  call (qore#9559), the debugger-only record of a borrower that may read external information but does not hold the
  DEBUGGER domain, in the call and in a thread that it starts, the information that such a call still answers as the
  host, no record for a borrower that holds the domain, the borrower of a nested call (B, H1, H2) in a thread, a call
  reference and a Program created in a thread, a borrower that is only locked or only sandboxed in a process with no
  restricting option (child processes), the threads of a module that trusted code loaded and of one that restricted
  or only locked code started, a chain carried past an information record (D, H1, R, H2), a tenant host, the record
  of the entry of a module-created Program under a debugger-only record, the `ProgramControl` getters of
  defines, source files, source labels, statement information and script paths in a lent call, and a Program created
  in a debugger-only call: neither `PO_ALLOW_DEBUGGER` nor `PO_NO_CHILD_PO_RESTRICTIONS`, for it and for the Programs
  that it creates, and only those locked (qore#8782); the `ProgramControl` operations of module code in a call with a
  debugger-only record: refused for a sandboxed borrower, which the same module called directly refuses by name, also
  in a nested call, a call reference, and a thread and an `AsyncIoController` timer that the host's code or the
  module's code hands its code to, and not for a borrower restricted by its options only or locked, also in that work
  (qore#9624); and the independent Program that a Program created in a debugger-only call for a borrower that is
  only locked creates: no `PO_ALLOW_DEBUGGER` (`po_debugger_locked`; qore#8782)
- `examples/test/module-cpp-api/sandbox-capture/capture-lent-debugger.qtest`: the work of a `QoreSandboxCapture` of a
  locked Program in a foreign thread is refused a host's debugger (`ThreadData::thread_lent_lacks_debugger`; qore#8782)
- `examples/test/qore/security/module-created-program-lent.qtest`: the code of a module-created Program for a restricted
  caller (qore#8703), the refusals of a lent call there (the DEBUGGER domain, and its allowance for a caller that allows
  the debugger, the `ProgramControl` and `DebugProgram` operations of module code that it calls, a child, an import, an
  object by name and from data, each matched by its error and description) and the carried record of a reference made
  there, and a record decided while a carried record could not be pushed, also by `Program::getCallReference()`, whose
  reference trusted code calls later (qore#8782)
