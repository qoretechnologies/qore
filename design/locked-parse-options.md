# Locked Parse Options

## Invariant

A Program whose parse options are locked keeps the restrictions that were locked in:

- a child Program created by a Program without `PO_NO_CHILD_PO_RESTRICTIONS` keeps the restrictions of its parent
  (inherited when it is created) and those it was created with, and drops positive options that its parent lacks
  except `PO_ALLOW_REPARSE` (which only allows code to be parsed in the child more than once, consistent with
  `restrictForCreator()`, qore#9481);
- a child that is locked without inheriting (created with explicit options that lack `PO_NO_CHILD_PO_RESTRICTIONS`)
  keeps the restrictions it was created with;
- a Program locked with `Program::lockOptions()` keeps the restrictions it has when it is locked;
- a Program that restricted code creates without becoming its parent keeps the restrictions of that code: an
  independent Program (`Program::constructor()` with `independent` set) and an evaluation Program
  (`ProgramControl::createEvalProgram()`, a child of the Program evaluated).  It takes them as a child would
  (`qore_program_private_base::restrictForCreator()`: the restrictions are added, and the positive options that the
  creating code lacks are removed, except `PO_ALLOW_REPARSE`, which only allows code to be parsed more than once and
  which `QoreRepl` needs) and locks them (`lockCreatorRestrictions()`).

Creating code restricts such a Program (`restrictForCreator()`) when it does not have `PO_NO_CHILD_PO_RESTRICTIONS`
and has restrictions or is locked itself (a locked Program without restrictions still lacks positive options, which
the new Program must not get), and whenever it is restricted (`qore_caller_is_restricted()`; code that a trusted,
governed, sandbox governs is not, qore#7737): an independent or evaluation Program of restricted code takes its
restrictions also when it has `PO_NO_CHILD_PO_RESTRICTIONS`, and does
not get `PO_NO_CHILD_PO_RESTRICTIONS` itself, so that its own children inherit them.  The ordinary children of a
sandboxed Program with `PO_NO_CHILD_PO_RESTRICTIONS` get the options they are created with, as with any parent that has
it; the sandbox's runtime policy governs their code.  Code without restrictions that is not locked creates an
independent Program with the options it gives (`QoreRepl` creates one with `PO_ALLOW_REPARSE`).

The restrictions taken (`getCreatorRestrictions()`) are those that limit what code can do, including the options that
keep system code from a Program (`PO_NO_INHERIT_SYSTEM_*` but `PO_NO_INHERIT_PROGRAM_DATA`): an independent Program
copies its namespace from the system namespace, not from its creator's, and would otherwise get the system API that a
creator without it (`PO_NO_API`) lacks.  An independent Program keeps its own style and compatibility options
(`%modern` with its implied options included), and the options that decide what user code a child inherits from its
parent are not taken.  The creator's options are read once, under its `po_mutex`, and the restrictions locked in are
the ones that were added (`lockCreatorRestrictions()`).

These restrictions (`qore_program_private_base::locked_restrictions`) cannot be removed by
`Program::disableParseOptions()`, by a parse directive that disables options, or by `Program::replaceParseOptions()`
(which checks the options its replacement would remove and add, as the two others do).  Positive options (those that
give more freedom) cannot be added to a locked Program either (`checkSetParseOptions()`).

A change that leaves every option in effect as it is (the Program's own, or the scoped options of a file with
`%push-parse-options` or of a module header) is accepted on a locked Program, as it adds and lifts nothing: a parse
directive or a `Program::setParseOptions()` call that restates options in effect, or a `Program::disableParseOptions()`
call for options that are not (`isNoOptionChange()` and `lockRefuses()`, which `isLocked()` and `changeIfNotLocked()`
call; qore#8070).  Every other change is checked as above.  The exception is the Program of a module whose lock is
that of the restrictions of the code that loads it (`po_module_caller_lock`, qore#7860): it is refused a positive
option that gives a capability (one not in `moduleLockMaySet()`) also when it has it already, so that the module's
code cannot ask for a capability (`lockRefusesChange()`, which `changeIfNotLocked()` calls again under `po_mutex`).

Such a module's Program does not get those capabilities from the Program that it takes its options from either (library
code that the restricted code calls, or a container that trusted code created), as a Program that restricted code
creates does not get the positive options that its creator lacks: when the code on the call stack has restrictions
(`qore_caller_program_creation_restrictions()`), the source loaders remove every positive option but those in
`moduleLockMaySet()` and those that every Program whose restrictions count has from the options of the module's
Program (`q_module_strip_caller_capabilities()` in
`lib/ModuleManager.cpp`), and so does the initialization of a compiled module that is not library code
(`qore_aot_module_init_v3()` in `lib/QoreAOTRuntime.cpp`), which also refuses a compiled module whose own options give
a capability with `PARSE-EXCEPTION`, as the directive of its source module is refused, and fails closed if the
restrictions cannot be resolved (qore#8119).  As `restrictForCreator()` keeps the positive options of the creator,
the options that the restricted code has are kept: those that every Program whose restrictions count has; a
restriction that comes from code that is not one Program (a record, the provenance of an object or call reference, a
caller that a parse hid, the restrictions that module code runs with) keeps none, as the options of its code are not
known (fails closed).  A caller whose restrictions do not count (a Program with `PO_NO_CHILD_PO_RESTRICTIONS` whose code is
not restricted sandboxed code) leaves the module the options of its loader.  Only the Programs whose restrictions
count take part in the intersection: a Program on the call stack without restrictions, or an exempt one, does not, as
`restrictForCreator()` looks only at the options of the restricted code that creates a Program.

`PO_ALLOW_REPARSE` is a capability for such a module (it is not in `moduleLockMaySet()`: its directive is refused and
it is removed from the options that the module's Program takes), although `setParent()` and `restrictForCreator()` keep
it for a child, independent or evaluation Program created with it (qore#9481): it allows more code to be parsed into a
Program whose restrictions are locked for the restricted code, and no holder parses more code into the Program of a
module (qore#7860, qore#8122).

The Program of a compiled module that is not library code is made as that of its source module
(`qore_aot_module_init_v3()`): when the code on the call stack has restrictions, they are added to the options that it
inherits (`aot_inherited_po`), so that a module whose code uses what they forbid is refused (`AOT-MODULE-RESTRICTED`)
and its compiled code runs with them, and they are locked with the lock of a module of restricted code
(`lockModuleCallerRestrictions()`), which allows the module's code `PO_ALLOW_WEAK_REFERENCES` and refuses the
capabilities and the removal of a restriction (qore#8122).

The restrictions of the code on the call stack count for a Program created by any code there
(`qore_caller_program_creation_restrictions()` in `lib/thread.cpp`), except those of a Program with
`PO_NO_CHILD_PO_RESTRICTIONS` whose code is not restricted sandboxed code.  For code that runs later, where that code
is no longer on the stack (a thread that it starts, a pool task, a timer or an asynchronous I/O step that it submits,
a `QoreSandboxCapture`, an object of a builtin or module class and a call reference to builtin or module code that it
creates), a `QoreProgramCreationRecord` records what a Program created by that code would take, with the Programs
that it leaves out, so that it holds only while each of them still may lift the restrictions of its children
(`holds()`).  A record that does not hold, or that could not be made, gives the restrictions recorded with it and
every restriction that it found (`QoreProgramCreationRecord::full`).  Whatever counts for a Program created now counts
for what the code that runs now starts, submits or creates for later, also code without restrictions of its own
(`qore_thread_carries_program_creation()`, qore#8023): the restrictions that the thread carries (its record, and the
restrictions of the code that started it or submitted its work), the records of the objects and call references whose
code runs now, and the restrictions of the Programs on the call stack (restricted code that calls unrestricted code;
this walk runs only once a Program ever had a restriction, `qore_program_restrictions_seen`).  So a thread that
unrestricted code starts in a thread of restricted code, or when restricted code calls it, or in an object or
reference that it made there, carries the restrictions of that code, at any depth, and only the exception above leaves
any of them out.  The closures and the objects of the classes of a Program that is not a module's record nothing: their
code runs with that Program on the call stack, whose own options decide for it.

What may still be disabled on a locked Program:

- free options (`QoreParseOptions::FREE_OPTIONS`), which have no effect on code access or safety;
- options of style and backward compatibility: `PO_STYLE_OPTIONS`, the other options of `PO_MODERN`,
  `PO_REQUIRE_OUR`, and the keyword switches `PO_NO_TYPEDEF`, `PO_NO_ENUM` and `PO_NO_TRANSIENT`, which restrict how
  code is written, not what it can do, so that a locked child can parse code in another style;
- positive options, which make the Program more restrictive;
- restrictions that the Program added itself after it was locked in, which its creator was free not to set.

## Thread safety

The options can be changed and locked from any thread.  `po_mutex` (a leaf lock) makes every check against the lock
and the change it allows one step with `QoreProgram::lockOptions()` (`changeIfNotLocked()`); exceptions and parse
errors are raised after it is released, as raising one takes the locks of the Programs on the call stack.
`restoreParseOptions()` (`%push-parse-options`) restores the snapshot of the file with the restrictions locked in
since it was taken, and without the positive options that a Program locked since then no longer has.

## Implementation

`qore_program_private::checkDisableParseOptions()` (`include/qore/intern/qore_program_private.h`) is the one check;
`locked_restrictions` is set in `qore_program_private_base::setParent()` (`lib/QoreProgram.cpp`), in
`QoreProgram::lockOptions()` and in `lockCreatorRestrictions()`, which `Program::constructor()`
(`lib/QC_Program.qpp`) and `ProgramControl::createEvalProgram()` (`lib/QC_ProgramControl.qpp`) call.

The sandbox's runtime policy is a separate layer: the backquote operator and `backquote()` (`backquoteEval()` in
`lib/BackquoteNode.cpp`, which the IR and JIT paths call too) check that the policy allows `/bin/sh` to be executed,
as `system()` does.

## Tests

- `examples/test/qore/security/program-creator-restrictions-module-options.qtest`: the options of a module that
  restricted code chooses, loaded by that code, through library code or into a container, from source and compiled:
  the capability directives are refused also when the module's Program has the option (qore#7860, qore#8070), and
  the module's Program gets no capability from the Program that it takes its options from (qore#8119);
- `examples/test/qore/classes/Program/locked-options-restate.qtest`: a locked Program accepts a directive or call that
  restates options in effect, also in a file with `%push-parse-options`, and refuses one that adds a positive option or
  lifts a restriction (qore#8070);
- `examples/test/qore/classes/Program/positive-options.qtest`: a locked child is refused positive options (except
  `PO_ALLOW_REPARSE` at construction, qore#9481, which is still refused after creation by `setParseOptions()` and
  `%allow-reparse`);
- `examples/test/qore/classes/Program/child-allow-reparse.qtest`: an ordinary child Program keeps `PO_ALLOW_REPARSE`
  at construction like an independent Program while dropping all other positive options the parent lacks and locking
  inherited restrictions (qore#9481);
- `examples/test/qore/classes/Program/parse-options.qtest`: a child may disable a restriction it set itself;
- `examples/test/qore/classes/Program/locked-options-allowed.qtest`: what a locked child may still disable (style,
  free and self-added options, and the directives of another style);
- `examples/test/qore/classes/Program/inherited-restrictions.qtest`: a child cannot disable a restriction it
  inherited (with an int mask or a `ParseOptions` object, also when its parent is sandboxed), code parsed into it
  afterwards still cannot use what it restricts, and a Program locked with `Program::lockOptions()` keeps the
  restrictions it had then but may disable those added after the lock;
- `examples/test/qore/classes/Program/independent-restrictions.qtest`: an independent Program of restricted code (also
  sandboxed) takes and keeps each restriction, keeps its own style and namespaces and does not get positive options
  that its creator lacks; code without restrictions gives an independent Program the options it wants; an evaluation
  Program takes the restrictions of the code that creates it; a child keeps the restrictions it was created with;
- `examples/test/qore/classes/Program/independent-restrictions-sandboxed.qtest`: a creator with
  `PO_NO_CHILD_PO_RESTRICTIONS` gives an independent Program the options it wants unless it is sandboxed;
- `examples/test/qore/classes/Program/nested-thread-restrictions.qtest` and
  `examples/test/module-cpp-api/sandbox-capture/nested-thread-capture.qtest`: the Programs created in the threads,
  pool tasks, timers, asynchronous I/O steps and captures that unrestricted code starts or makes in a thread of
  restricted code, and by the objects and references that it creates there, take the restrictions of that code at
  every depth, and that code cannot remove them;
- `examples/test/qore/security/backquote-sandbox.qtest`: a sandbox that does not allow the shell denies the backquote
  operator and `backquote()` in every execution mode;
- `examples/test/qore/classes/Program/locked-options-replace.qtest`: `Program::replaceParseOptions()` cannot drop a
  locked restriction (one created with, inherited, locked with `lockOptions()`, or an extended one that an int
  replacement cannot hold), while a replacement that only adds restrictions is made.
