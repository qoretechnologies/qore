# Embedded Logic in Governed Calls

`SandboxManager::callGoverned()` and `callGovernedComposed()` run host code (a factory) under the sandbox of a governed
Program, with the host's functional domains: the factory may create objects that the governed Program could not create
itself (a database provider, for example), while the governed Program's sandbox governs the call and the objects as
their provenance.  `SandboxManager::isCallerRestricted()` therefore gives the host's answer in the call.

Input that the factory evaluates as code is the governed Program's, however: an option string with `%EVAL=` that a
data provider factory parses, a template, a migration script.  A governed Program created with
`PO_NO_EMBEDDED_LOGIC` must not have it evaluated, also when the host's code is the one that passes it to the library
(qore#9727).  The file system and network policy of the sandbox already applied to such input (a `$<file>`
reference is refused); the `EMBEDDED_LOGIC` domain is not a policy, and only the governed Program's options express it.

## The scope of a governed call

`QoreSandboxContext::governed_restrictions` holds the restricting parse options of the governed Programs of the
governed calls that the context is the context of or was captured in:

- `qore_sandbox_call_governed_intern()` sets it on the context of the call from the governed Program's options
  (`qore_program_private::getParseOptions() & qore_restricting_domain_options()`)
- the capture constructor `QoreSandboxContext(bool)` takes those of the thread's current and inherited sandbox
  contexts and provenance frames (`qore_thread_governed_restrictions()`), so an object, call reference or closure created
  in the call, a thread or task that it starts, and its asynchronous operations keep them, also after the call returned;
  a nested governed call takes those of the enclosing one with its own
- `copyGoverning()` copies them
- an object that a method of an object owned by a sandbox creates takes that object's owner as its provenance
  (`qore_sandbox_owned_creation_context()`, qore#6842): the owner's context is taken as it is only if it holds the
  governed restrictions of the creation; otherwise its copy takes both, so the object stays in the scope of the call
  (an object transferred to the tenant with `transferObjectToProgram()` has an owner context without them)

What is created in the call keeps them, not what is copied there: `copy()` of an object created outside the call takes
the provenance of its source, as it does for a sandbox.

What the host's code creates in `SandboxManager::callDetached()` inside the call is outside the scope afterwards:
`qore_capture_detached_provenance()` leaves the governing context out of what such a value records, and the governed
restrictions with it.  This is by design: a detached call makes values for a process-wide registry that serves every
later user, and a registry filled first in one tenant's governed call must not refuse the others.  The detached call
itself still runs in the call's scope, and only a trusted (governed) manager lets the host's code call
`callDetached()` there; a restricting manager refuses it.

`qore_caller_or_governed_restricts_domain()` (`SandboxManager::isCallerOrGovernedRestricted()`) answers
`qore_caller_restricts_domain()`, or the restrictions found by `qore_thread_governed_restrictions()`.  A policy barrier
or a system-policy capability pushes program-context frames and does not replace the thread's sandbox context, so it
lends nothing of them: `EMBEDDED_LOGIC` is never lent.  Outside the scope of a governed call the answer is the one of
`isCallerRestricted()`, so host code, and a host function that a tenant calls through an import, are unchanged.

Like the walk of the calling code, `qore_thread_governed_restrictions()` stops at the barrier of a module
initialization or of a trusted build (`SandboxManager::createTrustedBuildCall()`): the contexts current when the
barrier was set and the provenance frames below it are not looked at.  The code of a module therefore answers the same
whether it is first initialized in a governed call or was initialized before, and what it creates there is not in the
call's scope.  No trusted build or module initialization in the library evaluates input as code; a host application
that makes a trusted build which evaluates input that a governed Program gives would have to check
`EMBEDDED_LOGIC` itself.

## Why an explicit query

The checks of the other domains keep the host's answer in a governed call, as designed: the factory creates the objects
with the host's rights, and the governed Program's code is checked with its own restrictions when it calls them later.
Answering the governed Program's restrictions from `qore_caller_restricts_domain()` itself would change those checks:

|!Checks (by domain)|!Answer in a governed call
|`PROCESS_CONTROL` (servers, pollers, connection managers)|the host's: the objects are called later by the governed Program's code, whose own restrictions count then
|`DATABASE` (SqlUtil, TableMapper, Schema, DbDataProvider, DatasourceProvider)|the host's: the factory creates database objects with the host's rights
|`FILESYSTEM`, `NETWORK`|the host's; the sandbox's file system and network policy still applies to the I/O
|`MODULE`, `REFLECTION`, `TERMINAL_IO`, `UNCONTROLLED_API`|the host's
|all domains (`-1`) and the domain masks of registrations|the host's: a registration made in the call would otherwise become program-local
|`EMBEDDED_LOGIC` of input evaluated as code|the governed Program's as well (`isCallerOrGovernedRestricted()`)

So the library code that evaluates input as code asks for it: `Util`'s `eval_text()` (`%EVAL=`), `WebUtil`'s
`StaticTextTemplateBase::addIntern()` (every template compile), and `Schema`'s `MigrationExecutor::executeScript()` and
`SchemaAccessCheck::effectiveAccessLevel(..., True)` (script steps).  A declared domain (`[dom=EMBEDDED_LOGIC]`, a
module's `domains`) is checked against the calling code at entry and gives the host's answer in a governed call; the
declarations are reviewed in `examples/test/runner/embedded-logic-governed-checks.txt` (the Programs that a module
creates to load modules that the environment names, and development tools such as the debugger, the REPL and QUnit,
which are not given input of a governed Program).

## Tests

- `examples/test/qore/security/sandbox-call-governed-embedded-logic.qtest`: the reported cases, the unchanged cases
  (host code, the tenant itself, a host function imported by the tenant), an unrestricted governed Program, the
  queries, nested calls, a policy barrier and a capability in the call, a thread started in the call, objects and
  closures created in the call and called later (also by an object that the tenant's sandbox owns), a detached call
  in the call (its values outside the scope afterwards), a module initialized in the call, WebUtil templates and
  Schema script steps
- `examples/test/runner/test_embedded_logic_governed_checks.py`: no `isCallerRestricted()` check of `EMBEDDED_LOGIC` in
  the modules (also through `Util`'s `check_caller_domain_access()` and `check_creator_domain_access()`), the
  evaluators above use `isCallerOrGovernedRestricted()`, and every `EMBEDDED_LOGIC` declaration is reviewed; it reads
  the text, so it cannot see a domain passed in a constant or variable, or an evaluator with neither a check nor a
  declaration
