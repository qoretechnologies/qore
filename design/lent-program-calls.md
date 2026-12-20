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
of the walk.

## Who the record applies to

- `qore_lent_program_record()`: the record whose target is the nearest Program on the stack that is not a module's
  (module code acts for its caller).  It decides `qore_caller_may_read_external_info()`,
  `qore_get_information_calling_program()` and the other questions of the domain.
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
- The DEBUGGER domain of the target's code is decided for the borrowers (`qore_lent_program_refuses_debugger_builtin()`,
  checked with the external-information domain in `check_sandbox_restricted_builtin()` for every call of a builtin,
  and in `qore_check_builtin_member_code_domain()`): a builtin of the domain (the functions and methods declared with
  it, such as `get_thread_vars()`, `get_local_vars()` and `Program::getThreadVars()`, and every method and
  constructor of the classes of the domain, `ProgramControl`, `Breakpoint` and `DebugProgram`, whose variants take
  the domain of their class) that the target's own code calls (not module code that it calls) raises
  `INVALID-FUNCTION-ACCESS` unless every borrower of the lent calls on the thread's stack allows the debugger
  (`PO_ALLOW_DEBUGGER`); a record that could not be pushed refuses it (fails closed).  Otherwise a target that allows
  the debugger would give a borrower that does not the `ProgramControl` of any Program (`resolveProgramId()`,
  `getAllPrograms()`), whose `createEvalProgram()` makes a child that runs that Program's code with its rights outside
  of any call, and whose `setGlobalVarValue()` writes its globals (qore#8782).  The domains that a call decides
  (`QORE_CALL_DECIDED_DOMAINS`: these two and the uncontrolled API domain) keep a builtin constructor off the call
  without a `CodeEvaluationHelper` (`getDirectBuiltinConstructor()`), which would not make the check.  A closure or a
  call reference that the target's own code makes and hands to the borrower, called after the call, is the target's
  grant (decision C) and uses its debugger: a Program that allows the debugger must not hand out such code.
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
- No operation that gives the code, the data or the control of a Program runs while a lent record
  applies to the calling code (`qore_lent_call_check_program_control()`, `PROGRAM-ERROR`), whatever Program it is
  made on and whether the borrower allows the debugger or not: `createEvalProgram()`, `getGlobalVariable()`,
  `getGlobalVars()`, `setGlobalVarValue()`, `getTopLevelLocalVars()`, `cancelThread()`, `assignBreakpoint()`,
  `deleteAllBreakpoints()`, `getBreakpoints()`, `getStatementIdInfo()` with its breakpoints,
  `Breakpoint::assignProgram()`, which assigns a breakpoint as `assignBreakpoint()` does, the methods of a
  `DebugProgram` that act on a Program given to them (`addProgram()`, `removeProgram()`, its data breakpoints,
  `attachThread()`, `jumpThread()`, `getJumpTargets()`, `breakProgram()`, `breakProgramThread()` and
  `setProgramTerminating()`) and `waitForTerminationAndClear()`, which removes all of its Programs (not its
  destructor), and the functions and methods that read or write the local and thread-local variables
  of a Program: `get_local_vars()`, `set_local_var_value()`, `get_thread_vars()`, `set_thread_var_value()`,
  `Program::getThreadVars()` and `Program::setThreadVarValue()`.  A borrower that allows the
  debugger can call them with its own debugger, but not with the code of the Program that it was lent.  The methods
  that only describe a Program (its options, script path, time zone, defines, thread list, statement IDs and function
  variants) are not refused, nor are the other methods of a `Breakpoint`, which act on the breakpoint, whose
  statements are of the Program that it is assigned to, and the methods that get the `ProgramControl` of a Program
  (`getProgram()`, `resolveProgramId()`, `getAllPrograms()`), whose operations are refused as above.  Unlike the
  DEBUGGER domain above, the rule also applies to module code that the target's code calls in the call (such as
  `DebugProgramControl::evaluateExpression()`, which makes an eval Program): the operation is refused whatever code
  makes it while the record applies.

## Work and callables

- Work that the code starts in a lent call runs as part of it: a thread, a `ThreadPool` task, an operation or task
  of the `AsyncIoController`, a one-shot timer.  The captures (`QoreThreadRuntimeParseOptions::captureWithLentCall()`,
  `captureForThreadWithLentCall()`, the sandbox context of `QoreSandboxContext`) take the record of
  `qore_lent_program_record()`.  The work pushes it when it runs (`QoreThreadRuntimeParseOptionsHelper`,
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

## Regression coverage

- `examples/test/qore/security/lent-program-information.qtest`, `lent-program-threads.qtest`: the rule and the work
  of a lent call (qore#7678, qore#7693)
- `examples/test/qore/security/reflection-sandboxed-override.qtest`: the reflection API (qore#8670)
- `examples/test/qore/security/lent-program-callables.qtest`: the callables and timers that builtins make in a lent
  call, the hand-outs and the fail-closed paths (qore#8690)
- `examples/test/qore/security/lent-program-imports.qtest`: imports, child Programs, the DEBUGGER domain and the
  `ProgramControl` operations in a lent call, and their fail-closed paths (qore#8782)
- `examples/test/qore/security/module-created-program-lent.qtest`: the code of a module-created Program for a restricted
  caller (qore#8703), the refusals of a lent call there (the DEBUGGER domain, and its allowance for a caller that allows
  the debugger, the `ProgramControl` and `DebugProgram` operations of module code that it calls, a child, an import, an
  object by name and from data, each matched by its error and description) and the carried record of a reference made
  there, and a record decided while a carried record could not be pushed, also by `Program::getCallReference()`, whose
  reference trusted code calls later (qore#8782)
