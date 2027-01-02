# Sandbox provenance

Copyright (C) 2026 Qore Technologies, s.r.o.

Objects and runtime call references retain the sandbox context in which they were created. Invoking their code
adds that context to the governing sandbox. A runtime call reference that sandboxed code gets from another Program
with `Program::getCallReference()` is created under the caller's sandbox: the switch to the target Program is
preceded by a `QoreCallerSandboxHelper`, which applies that sandbox as provenance (issue #6149). Filesystem and
network checks must satisfy both the existing nearest-caller policy and every active provenance policy. Entering
another Program, a policy barrier, or an asynchronous continuation cannot discard provenance. Contexts retain
managers, not Programs; modifying a retained manager takes effect on the next check. As with existing policy APIs,
configure filesystem/network rules and non-atomic limits while their users are quiescent; interrupt requests and
thread-limit changes are thread-safe. Replacing a Program's manager affects future captures; revoke old captures by
restricting or interrupting the old manager before replacing it.

## Program objects are capabilities

A `Program` object is a capability: code that holds one can use everything that the Program can do, through the
methods that run its code or return its callables (`callFunction()`, `callFunctionArgs()`, `callStaticMethod()`,
`callStaticMethodArgs()`, `run()`, `getCallReference()` and `getExpression()`). Parse options belong to each
Program: they restrict the code parsed in that Program and are not carried into another Program that the code
calls, whose code runs with that Program's own parse options. Only the runtime sandbox policy follows the caller:
the caller's `SandboxManager` governs the code that runs for it in the other Program, and what that code creates
for the caller keeps the caller's sandbox as provenance, as described above. A host must therefore not give tenant
or sandboxed code a Program object with more freedom than the tenant itself has. The user-facing description is
`sandbox_program_capability` in doxygen/lang/222_sandboxing.dox.tmpl and the `Program` class documentation in
lib/QC_Program.qpp.

## A Program keeps the sandbox of the code that created it

Object provenance and the caller walk govern the code of a Program only while it is reached through an object,
closure or caller that carries the sandbox. A Program that sandboxed code creates is reachable without them: its
code can import a function into a Program of the host, the host can copy its functions into an evaluation Program
(`ProgramControl::createEvalProgram()`), and a binary module's thread can enter it with
`QoreExternalProgramContextHelper`. The `sandboxed` flag alone (issue #5659) marks such code as untrusted for the
decisions made from it (what it creates, the paths reserved for trusted code), but applies no policy, interrupt or
limit, so the code called in those ways ran with the freedom of the trusted code that called it.

So the Program also keeps the sandbox itself: `qore_program_private::creator_sandbox_manager` and
`creator_policy_manager`, the managers that `qore_caller_sandbox_refs()` resolves for the creating code for all purposes
and for policy checks (none for policy under a policy barrier or a system-policy capability, so a helper Program that
trusted code creates there for a sandboxed caller keeps the caller's interrupts and limits but not its policy, as the
capability's own code does), are set in the constructor whenever the constructor marks the Program sandboxed, and when
code that sandboxed code parsed is committed (a later addition is combined with the one set, so it only adds
restrictions). A parse entry point resolves them before it switches to the Program (`getParseCreatorSandbox()`), records
them as the sandbox of the pending code once nothing can refuse the parse any more (`pendCreatorSandbox()`), and
`internParseCommit()` attaches them just before it merges the code, so the code is never committed without its sandbox
(an allocation failure refuses the commit); `internParseRollback()` drops them, so a refused or failed parse, or pending
code that the host rolls back, changes nothing. An expression (`parseExpression()`) attaches nothing: it is governed
through the provenance of its `Expression` object. The attached sandbox governs all of the Program's code, its earlier
code included. It is separate from the Program's own manager: `QoreProgram::setSandboxManager()` (also with `nullptr`)
and `Program::getSandboxManager()` act on the own manager only, and the two govern the Program's code together. Every
lookup of a Program's sandbox resolves both: `getSandboxManagerRefs()` returns references to the own manager and the
creator's manager (its policy manager for a policy check) without allocating, which the walk of the thread's sandbox
stack visits (`visit_thread_sandbox_stack()`), so the uncontrolled-API check still allocates nothing;
`getSandboxManagerRef()` combines them (a composition is allocated only when both are set and differ); and entering the
Program starts the call budgets of both (`ProgramThreadCountContextHelper`). Adding it increments
`qore_sandbox_manager_generation`, as setting a manager does, so that no thread's cached "no manager on the chain"
result hides it. In the walk, only a Program's own manager ends the lookup (the nearest Program with a manager of its
own governs alone, as before); the kept sandbox only adds to the sandbox of the callers, and the walk goes on, so a
stricter caller still governs the code that it calls in a Program that a laxer sandbox created. Reflection
(`QoreReflectionCaller::checkProgramAccess()`) compares the Program's own manager only: the kept sandbox gives the code
that created it no privileges in the Program. A manager that code a sandbox governs gives a Program
(`Program::setSandboxManager()`, also through trusted code that it calls) is additive
(`qore_program_private::own_manager_additive`): the walk visits it and goes on to the callers, as for the kept sandbox,
because a Program's own manager otherwise governs its code alone and a laxer manager would govern the calling code's own
calls into the Program; the host's own calls are governed by that manager alone, as before. A manager that trusted code
that no sandbox governs sets, and one set with the C++ API, governs alone, except for the restriction of the code: the
uncontrolled-API walk (`qore_thread_sandbox_allows_uncontrolled_apis()`, `past_trusting`) goes on past an own manager
that allows uncontrolled APIs, so code that a trusted manager governs and that runs for restricted code is restricted
(qore#8947), and the owner checks (`qore_sandbox_current_code_created()`) then compare the restricting managers of the
callers in place of the trusted ones. Only callers count: the thread's frames are put in the order in which they were
entered (`qore_get_program_switches()`, with the provenance frames applied while each Program's code ran), the trusted
code is entered at the outermost frame of the trusted managers of the innermost trusted frame, and only the restricting
managers of the frames below that entry are kept (`qore_sandbox_owner_keep_trusted_callers()`). A provenance frame that
the trusted code applied itself (the receiver of a method of another tenant's object that it calls, such as
`serializeToData()`, or a method of such an object that calls its code back) restricts it but gives it none of that
tenant's objects. If a restricting manager that is not also a caller's governs a frame between the innermost trusted
frame and the entry (code that the trusted code called and that called it back, such as another tenant's method that
runs a closure or call reference of the trusted code with an argument of its choice), the code acts for no restricted
code there (`acting` is cleared): that code would otherwise use the trusted code with the callers' authority. The code
of another Program that runs in the current one, whose place is not tracked, is never a caller, and a restricting
manager of it that is not also a caller's counts as one of such a frame; a broken nesting keeps no manager, and neither
does a manager that the walks found and that no frame was placed for (a frame that a scope of work or a lifted module
initialization barrier hides, or the code that `call_program_context` runs): its place is not known, and dropping it
would widen what the code owns, so `acting` is cleared. The managers that are dropped are those of the code that the
trusted code applied itself. A context
that such code captures (for a thread that it starts, or for a closure, call reference or object that it creates)
records only the trusted manager, as its walk found it, with `QoreSandboxContext::restricted` set; the uncontrolled-API
walk also refuses when a context or provenance frame that it reaches has the flag
(`qore_thread_reached_context_restricted()`), so the work that the code continues for restricted code is restricted
whenever it runs: also when the host runs it later, and in a policy barrier, which ends the walk of the callers but not
the provenance frames. A policy lookup counts a context only if the policy lookup of the capturing
code refused it uncontrolled APIs (`QoreSandboxContext::policy_restricted`): `restricted` is decided through a policy
barrier and a system-policy capability, but the policy lookup of code that runs in one finds no manager of the callers
outside, so a context that such code captures (an object that the host's code creates in a barrier for a sandboxed
request) does not restrict the work that continues it for a policy lookup, which would otherwise refuse it with no
policy manager (the record of a datasource's option setter, `qore_ds_option_setter`, requires one). A helper that a service creates lazily on a tenant's first request therefore
stays restricted for every later caller (such helpers are created beforehand). In such a thread, the owner checks find
no restricting manager and fail closed (the code owns only its own objects). `restricted` is decided by
`qore_caller_has_restricted_code()`, the classification of the code that captures or marks (also the restricted marks
of the Programs and classes that the code creates, and the restriction of a parse or module load in another Program,
`QoreCallerSandboxHelper`): it fails closed as `qore_caller_is_restricted()` does, except for a sandboxed Program whose
sandboxes are gone (it was deleted) and all trusted its code when they were released
(`qore_program_restricted_state()` gives `QORE_PROGRAM_RESTRICTED_RELEASED_TRUSTED`), which is not restricted code: the
walk goes on past it as while it existed, so the host's call of a method of a Program object that such a Program's code
created (which runs with the deleted Program as its call context) does not restrict what the call captures (qore#9373).
Every other caller of `qore_program_restricted_state()` still counts that state as restricted. The trust is recorded by
`releaseSandboxManagers()` (`qore_program_private::released_sandbox_trust`) from the own, creator's and creator's policy
managers and `restricted_marked` before they leave their slots, under `sm_lock` and before `any_sandbox_manager` is
cleared, so a lookup that finds them gone finds it; a manager that did not trust the code or a `restricted_marked`
Program makes it restricted for good. For any sandboxed Program with governing managers, the stack walk still needs the
managers themselves after `clear()` (qore#9396). A Program object created before its creator gained a sandbox or
restricting code relies on that call context for the rule. Clearing a creator with governing managers therefore
transfers its own manager and keeps references to both creator managers under `sm_lock`, publishing
`has_context_sandbox` before clearing `any_sandbox_manager`. Only stack walks see these references, with the same
policy selection and additive rules as before, so deletion leaves the exact restriction and policy state the Program
had while alive. They last until the Program is destroyed (or a later full release). `clear()` transfers them last, once
everything of the Program that can run a destructor is released.
The Program constructor
throws `std::bad_alloc` if the creator's sandbox cannot be resolved (no Program is created); the parse entry points
raise an out-of-memory exception and do not parse.

An expression cannot define code: it is parsed as `return (<expression>);`, which code that closes the parenthesis could
extend with declarations left pending for the next commit, so a declaration in an expression (also a global or
`%try-module` variable) is a parse error (`check_expression_declaration()` in lib/parser.ypp, issue #6524) and the
declarations that the expression added are rolled back (qore_program_private::parseExpression()); an expression cannot
be created while the Program has code pending. Parse directives in an expression's code are refused. The walk's cache of
a context with no manager on its chain (`sandboxChainClear()`) is shared by policy and other lookups, so a Program with
a manager in any slot counts as having one: a Program created in a system-policy capability has a kept sandbox but no
kept policy manager, and a policy check must not cache "none" for the other lookups.

Trusted infrastructure that builds shared state lazily for whichever caller needs it first (a Program that every caller
then uses) would give it the first caller's sandbox; it builds it through a capability made during trusted startup with
`SandboxManager::createTrustedBuildCall()` (`qore_create_trusted_build_call()`), a `SandboxBoundCallReference` in build
mode.  Only code that is not restricted creates one (`qore_caller_is_restricted()`, qore#7737): also the code of a
trusted (governed) sandbox, whose sandbox then governs the build as that of the Program that created the capability.
A call evaluates its arguments and converts them to the parameter types in the caller's context (see "Arguments of an
elevated call" below), sets a construction barrier (the module initialization
barrier with a trusted loader, `QoreModuleInitSandboxBarrierHelper(QoreTrustedBuildTag)`, `ModuleInitBarrier::build`),
then enters the Program that created it and runs the callback (no policy mask, unlike `createSystemPolicyCall()`: the
barrier hides the caller's policy already). Under the barrier nothing of the caller below it is seen:
`qore_caller_is_sandboxed()` is false for the caller, so what the callback creates or commits keeps no sandbox of the
caller, threads that it starts inherit none, and objects that it creates have none of the caller's provenance. The
current Program is never hidden by a build barrier: it is the Program that created the capability, also when its own
code called the capability, so that Program's own sandbox governs the build. The provenance of the caller's objects and
callbacks that the build calls applies above the barrier: a frame of the same context as one that the barrier hides is
applied again (`QoreSandboxProvenanceHelper::apply()`). The walk of the provenance frames
(`visit_thread_provenance()`) therefore looks for the barrier's frame before it leaves out a frame that does not count
(`QoreProvenanceFrameSkip`, see the owner checks below): the frame can be both, where the constructor or a method of
the object that is checked calls the capability or loads a module, and the walk must not go on below it (qore#10196).
Tests: examples/test/qore/security/sandbox-trusted-build-boundary.qtest and
examples/test/qore/classes/Datasource/mutation-declaration-build.qtest. The time and stack budgets of the caller's call (frames of the
thread, not found by the walk) still count the build; the interrupt requests of the caller (those made on its sandbox
manager) do not reach it.

A context recorded in a trusted build holds only the Programs of the build (`QoreSandboxContext::program_ids`), and one
recorded in a module's initialization only those of the initialization: every collection of Program IDs uses one walk
(`walk_thread_provenance_frames()`), which ends at the barrier, and leaves out the thread's own contexts that the
barrier hides (`visible_thread_context()`). These are the constructor of `QoreSandboxContext` and the context of the
caller of an object's method (`qore_receiver_caller_context()`). A capture that native code applies under the barrier
(`QoreSandboxCaptureHelper`) counts, also if the hidden code runs in the same one or has another: the barrier records
how many captures were applied when it was set (`ModuleInitBarrier::capture_depth`). The Program that a manager is
reported for (`find_thread_sandbox_manager_ref_intern()`) and `visit_thread_provenance()` use the walk as well. In a
build inside a build the inner barrier decides; a policy barrier does not hide Programs; under a lifted barrier nothing
is hidden. Unlike an interrupt request, a cancellation request (`cancel_thread()`) of the caller applies to the build
itself, as to any call that its code makes: `cancel_scope_applies()` looks at the whole stack of the thread. Tests:
examples/test/qore/security/sandbox-trusted-build-context.qtest and
examples/test/module-cpp-api/sandbox-capture/capture-in-trusted-build.qtest.

`createTrustedBuildCall(call, True)` keeps the caller's filesystem and network policy (and nothing else of the caller):
`QoreBuildPolicyHelper` resolves the manager of the policy that applies to the caller before the barrier is set, as a
policy check there would (none in a system-policy call, which masks the caller's), holds a reference to it, and pushes
it as a confinement above the barrier for the time of the callback; the policy of the capability's creator is checked
as well.  A poll state that captures the policy manager in its constructor (the connects) keeps it for its later
checks.  It does not apply to threads and asynchronous operations that the build starts, nor above another barrier;
for these, the build creates another capability with `createTrustedBuildCall(call, True)`, which keeps the policy that
applies there (`qore_get_kept_build_policy_ref()`) and applies it in each of its calls besides the one of its caller.
`HttpClientConnectionManager` makes the connections of its pool this way (qore#9806): they belong to the manager's
owner, and are made only to addresses that the calling code may connect to.  The candidates that a race of protocols
starts later, on a callback worker, are made in such a capability of the race (`raceStep()`).

A build of module code has no caller (`getCallerProgramId()` gives nothing), so a client that library code makes in it
would have no owner, and `HttpClientConnectionManager` would refuse code that it is lent to.  The library therefore
says who the owner is: `HttpClientOwnerIdentity` takes the ID of the Program that creates an object, and
`HttpClientOwnerScope`, which only library code in a build can create, gives it to the clients that are made while the
scope exists (qore#9899).  Without a scope, the owner is `HttpClientOwnerIdentity::TrustedOwnerId`, which no caller is.
An I/O thread that continues a request has no caller either. The operation of an asynchronous request keeps the
`HttpClientOwnerIdentity` of the code that started it, if that code also made the operation (and, for a REST client,
owns the client), and makes a `HttpClientRequestScope` for its own calls of the connection manager, which then decides
as for that code (qore#9992). The scope names its manager, and no other manager decides with it. It lasts only for the
calls: a callback or another method that runs in it and calls that manager would have the rights of that code. Where
the call is made by a method that a trusted subclass can override, `RestClientIoStarterScope` hands the identity over,
and the method takes it once, for its own calls. Code that is known gets no rights from either scope.

The scope gives no rights to the code of a sandboxed Program, unless its sandbox trusts it and no other sandbox governs
the start of the request (`getStarter()`). Such code also owns the client that a connection of other code makes for it,
but the target and the login of that client are those of the connection, so an I/O thread continues its requests only
at the origin of the client. The same holds for the code of a module that a sandboxed Program loaded by its path, also
when trusted code calls it: such code has the ID of its caller.

The call that starts an asynchronous request ends its first step at the latest when the request is sent, also if the
response is already there. An I/O thread processes the response and follows the redirects, so what the request may do
does not depend on how fast the server answers (`starting` in the operations; an event stream returns after the send as
well).

Code that starts or continues a request does not choose it: another Program can have made the operation, its client or a
client that this one is a copy of, or can declare the class of one of them, whose methods can give any connection
manager that this Program was lent. `HttpClientOwnerIdentity::getStarter()` compares them all with the calling code. If
one of them is other code that a sandbox restricts, the identity that it returns takes rights away: during a call of
`callLimited()` with it, every manager that belongs to a client is bound to the origin of that client, also in a thread
whose caller is known and could go further itself, so the first step, which the starting thread takes, is limited like
the others. A client that library code makes from the options and the connection manager of another one gets its makers
with the `url_path_mask_source` option, which such code sets anyway. The token request that comes before a request of
`RestClientIo` is part of it, also if it is made by a client of its own (`checkLimitedTarget()`).

The scope and the limit are separate on purpose. A scope gives rights and lasts for one call of the manager; a limit
takes rights away and lasts for the whole step (`start()`, `continuePoll()`), because methods of the restricted code
run between the calls of the manager and can change its target, the manager itself or the identity that is handed over.
The limit is an empty object that is local to the call that sets it, and the thread has only a weak reference to it: no
other code can end the limit early or keep it, and nothing has to run at the end of the call to take it back.

Restricted code is also the code of a module that a workspace loaded by its path when trusted code calls it: the ID of
the calling Program is that of the trusted code then, and `HttpClientOwnerIdentity::hasCallersId()` tells the two apart,
so a request that such a module made and trusted code starts, or the reverse, is limited. Trusted code that restricted
code calls is not restricted code. Code that is restricted only while restricted code calls it (that of a sandbox that
trusts its code, or of a Program with a restricting parse option) is the same code at any time, so participants are
compared by `isSameCode()` and not by whether they were restricted. A module that is no library module counts as the
code that called it. Closures that library code creates while restricted code calls count as restricted code, so an
identity must not be taken inside of one if it is compared with one taken outside: `RestClientIo` starts its event
streams in a method of an observable class for this reason. Two pieces of code of one sandboxed Program, such as that
Program and a module that it loaded, are the same code here, whoever wrote them.

Library code that keeps a copy of a client for later calls asks `mayKeepCopy()` first: the asynchronous requests,
redirects and token requests of a copy that it made for restricted code are limited for the owner as well, so it is
used for the current call only. A client that is made while restricted code calls keeps the older rule of its
connection manager, for all requests: it has the provenance of that call.

These rules hold for `HttpClientRequestPollOperation` and the asynchronous requests and event streams of `RestClientIo`.

Classes that make a client (or a model) for the first request and keep it inherit `HttpClientIo::AbstractOwnedObjects`,
which does both: `makeOwned()` runs in a build for the creator of the object, with the policy of the caller.  Without
it, the object belongs to the first caller and ends with that caller's sandbox, for everybody.  A capability is not
created per object: one that is created in a build with a kept policy would keep the policy of the first caller.
### Arguments of an elevated call

The arguments are the caller's, and so is their conversion to the types of the parameters, with the member initializers
of a hashdecl that it evaluates (qore#9731). A `createSystemPolicyCall()` or `createTrustedBuildCall()`
capability and `callWithSystemPolicy()` therefore call the callback twice with the same evaluated list, unless every
argument is of a simple type that no parameter type's conversion can run code for (no value, bool, int, float, number,
string, date or binary; `QoreCallArgumentRecord::needed()` gives the proof). Those are converted by the elevated call as
before, which costs no second call. Every other value takes both steps, also an object, a call reference and a type
added later: a closure's `list<...>` parameter makes a list of an iterator object, for example, which calls the
iterator and converts each element. A type is added to the simple ones only with a proof for every type spec.

1. `LexicalSemanticPolicy::CS_CONVERT_ARGS`, with no elevation: the call enters the Program of the callback as an
   ordinary call does, selects the variant, checks its access, converts the arguments and leaves the list, the variant
   and the type arguments in a `QoreCallArgumentRecord`. It ends before a call stack frame is pushed and before anything
   of the variant runs. Native code takes its arguments as they are and notes that there is nothing to convert.

   If the capability is a build with `caller_policy`, the policy that it keeps and the one that applies to its caller
   apply in this step too, as in the build. If the code of a system-policy call calls such a build, the policy that the
   build keeps still applies; that of the system-policy call's own caller does not, as it is masked.
2. `LexicalSemanticPolicy::CS_CALL_CONVERTED`, with the elevation: the call takes the record, checks the functional
   domains and the uncontrolled API, evaluates the default values and runs the variant.

What binds a record to its call:

- the record is on the stack of the capability's call, outside of the elevation; its destructor releases what is left
  under the caller's policy, also after an exception, and restores the record that was pending before
- the step is a part of the semantic policy that the invocation passes on by value to its `CodeEvaluationHelper`; only a
  call with a step looks for the pending record, so code that runs in between (entry handlers, default values, the
  initializers themselves, destructors) never does, and a capability called by it has a record of its own
- it is taken once, only for the same function, object and closure; if another thread replaced the code that the
  reference names, the call raises `SANDBOX-CAPABILITY-ERROR`
- the ordinary conversion runs again on the converted values with the elevation, and leaves them as they are (asserted
  in debug builds), so that no value reaches a parameter unchecked: an object that was deleted meanwhile raises the same
  type error as in any call. Only a bound reference is not bound again, as its target can have a new value by then

What the conversion creates is the caller's: the memory is charged to it, and an object that an initializer creates has
its provenance, so it stays under the caller's sandbox when a trusted build keeps it and the host uses it later. A build
creates the objects that it keeps itself, from validated arguments of simple types.

If the Program that defines the callback is deleted between the steps, the second one raises `PROGRAM-ERROR`, as a call
of code of a deleted Program does.

A capability called by another one as its callback is a part of that call: it passes on the step and has no record.
Thread initialization code of the Programs that the call enters, which runs once in each thread, runs with the
elevation: if a Program has such code, it is entered with the elevation before the first step. Thread entry and exit
handlers, which run for each entry, run for both; for a trusted build, those of the first step are governed by the
caller's sandbox.

### Memory of a trusted build

A value that the owner alone may get and that a request of a lent object needs (an access token) comes from
`getForOwner()`, which runs the private method `getOwned()` in a system-policy call.  It is not a trusted build, as the
caller's interrupt and limits must end a token request that waits; it is not run at all for an object without an owner
(made or copied by sandboxed code) or of a class that sandboxed code declared.  Two rules keep
sandboxed code from calling either method of a lent object: a class that only inherits `AbstractOwnedObjects` has no
private access to it (`METHOD-IS-PRIVATE`), and a class that inherits the object's own class has, but the object
belongs to other code (`SANDBOX-OBJECT-ACCESS-ERROR`).  Errors are replaced with `OWNED-VALUE-ERROR`, without `next`
and `arg`; those that end the caller or that its own limits cause keep their name, with a fixed text.
The value is kept in a private member of the object until shortly before it expires, a failure for a second, and the
callers wait for one request under a lock whose wait their own end also ends.  An attempt that the end of its caller
ended is no failure for the others, but the next one is made only a second later, or code that ends its own calls
would make a request with each of them.  `dropOwnedValues()` drops the values, for the host only.
Code of the caller, such as an `LlmCancellation` that a sandboxed class overrides, must not run where a method that
the caller can call itself gets the value with the owner's rights: `VertexAiLlmProvider::getRequestHeaders()` does so
only while `getOwnHeaders()` calls it.
`VertexAiLlmProvider`, `VertexAiEmbedder` and `AzureOpenAiLlmProvider` use it.

The memory that the build's own code allocates is shared state, charged to no caller (`QoreTrustedBuildChargeHelper`,
`QoreSandboxBudgetStack::suspendCharge()`): storage keeps the charge it was created with, so a charged build would bill
the first caller for as long as the state lives, and for its later growth by any caller. It is charged to the sandbox of
the Program that created the capability, if that Program has a sandbox with a memory limit: the helper enters that
Program's sandboxes in the build, as entering the Program does, so that its budgets apply also when its own code called
the capability (the Program is current then, and entering it again enters nothing). Before the barrier is set, the build
records the sandboxes that govern the caller (`qore_find_thread_sandbox_manager_ref()`) and the charge of the caller's
call. In the build, each entry into a sandbox (`QoreSandboxBudgetStack::enterInBuild()`) starts the budgets that its
sandboxes do not have yet, pushes again the budgets of its sandboxes that are below the build (the caller's calls in
progress: a continuation captures them, with their time and stack limits), and makes current a charge of the union of
the accounts of all of its budgets, of the charge that the same entry made current already (a Program is entered with
its own sandbox and the one that it keeps, in two calls), and, if a sandbox of the caller governs the code (the caller's
code), of the caller's call; that charge is carried by a budget of its own that is pushed last, so a thread that the
code starts makes it current too. The build's own entries of the creator's sandboxes (`enterBuildOwn()`) charge the
creator's own accounts only, never the caller's, also when the caller is the creator's code. Each entry charges the own
accounts of its sandboxes, not the chained charges of their budgets, whose accounts include those of the code that
called them when they started. The build's charge (the creator's) is never added: the caller's code is charged as when
the caller calls it directly, also in nested builds, whatever the order of the members of a composite sandbox, and the
code of other sandboxes that the build runs is charged to those sandboxes only. A capability's callback must therefore
not run code of another sandbox that the caller supplies: the caller would keep memory beyond its own limit through it
(a follow-up would give code passed in the arguments the caller's provenance). Code that the caller's code runs is a
part of the caller's call, as a nested call is: an entry under a carrier of the caller's code
(`QoreSandboxCallBudget::caller_carrier`) chains that carrier's charge and carries the caller's code itself, whatever
its sandboxes; under a carrier of the build's own code (`build_own_carrier`) or of other code that the build runs by
itself, nothing is chained. The sandboxes of the creator govern the code that the build's code calls (a stricter caller
governs the code that it calls), so they are members of the composite sandbox of that code; their accounts are charged
by the build's own entries only (`isBuildOwnSandbox()`), and an entry of build-own sandboxes only is the build's own
code when it is not under a carrier of the caller's code (the creator's code that the caller's code calls is a part of
the caller's call). A continuation of code in a build (a thread, a pool task, async I/O) attaches a floor with no caller
(`attach()`, `QoreSandboxContext::in_build`) and the carriers that it captured, so a thread that the caller's code
starts keeps the caller's charge, and one that the build's own code starts charges the code that it runs to that code's
own sandboxes only. Work that the build hands to another thread captures only the budgets entered in the build
(`capture()`), so it is not a part of the caller's call either.

Creating the capability is refused to code that a sandbox governs or that is sandboxed, and for a callback that has
provenance, belongs to a sandboxed or deleted Program, or is a bound callback or a capability; a trusted build
capability cannot be registered with `createSystemPolicyCall()` either.

The existing nearest-caller rule is otherwise unchanged. Interrupt checks include every contributing manager;
threads reserve a slot in each distinct contributing manager and roll back all reservations on failure. The
context's Program IDs preserve cancellation scope. Contexts are immutable after construction and restore the
previous context on all exits. Copies preserve provenance. Serialization does not grant authority: receiving code
must bind the callback under the receiving principal, using the normal registration boundary.

`SandboxManager::callWithSystemPolicy()` continues to mask inherited caller policy, but cannot remove provenance.
Trusted infrastructure that needs privileged resource access registers a fixed callback with
`SandboxManager::createSystemPolicyCall()` before entering any sandbox. Invoking that capability masks pre-existing
policy provenance for its fixed callback; callbacks supplied by a tenant acquire their own provenance again when
invoked. Interrupts and thread accounting remain active. Capability construction is rejected while any sandbox
governs execution. The registered callback must validate its arguments and must not expose a general arbitrary
path, host, or callback execution service. Giving a capability to a tenant is an explicit grant of its operation.

Creation alone cannot track a trusted-created object subsequently configured by a tenant. Registration code must
keep its interface-Program wrapper or bind the selected method/callback under that interface's context with
`SandboxManager::bindCall()`. Shared clients are not mutated or automatically retagged by setters. This is
execution provenance, not data taint tracking. Host registration wrappers remain necessary for these cases.

The native ABI is preserved: objects use private storage, runtime call references use a sparse registry, and
composite managers use the existing policy managers' private implementations. Native code invokes callbacks with
`ResolvedCallReferenceNode::invoke()` or applies `QoreSandboxProvenanceHelper` before a direct implementation call.
The public virtual `execValue()` slot is retained for existing subclasses. Native code remains trusted; I/O that a
foreign runtime performs without Qore sandbox checks is outside this mechanism.

Execution coverage includes interpreted and compiled methods, closures, implicit hooks, native callbacks, and
asynchronous captures. Optimized paths must either establish provenance or fall back to a dispatch path that does.
No language syntax changes are involved.

Shared modules and their constants must be initialized during trusted startup when they represent trusted
resources. Initialization first triggered by a tenant intentionally captures that tenant's context; module code
is not exempted. A capability enters its registration Program before establishing its policy boundary. The
registration Program is retained weakly, so a deleted Program cannot be resurrected by invoking its capability.
Bound callbacks expose their strong callback edge to the cycle collector, and repeated binding flattens the
wrapper while retaining all prior contexts.

Internal composite managers are enforcement views: filesystem/network checks, interruption and thread-slot
accounting fan out to the constituent managers. Configure, inspect and revoke the original managers, not these
temporary views. Cleanup retains provenance, including when releasing a bound closure runs destructors.

## The domains that a system-policy capability declares (qore#8624, qore#8495)

`SandboxManager::createSystemPolicyCall(code, int domains)` registers a capability whose call also records a relief frame
on the thread (`QoreCapabilityReliefHelper`, `ThreadData::capability_relief`); the one-argument form records a frame
without a relief. The frame holds the Program of the callback, the declared mask and the Program context that was
current when the capability was entered.

`qore_capability_relief(code_pgm)` returns the mask only while the innermost frame is the one of `code_pgm`, the
code running is the code of `code_pgm`, the Program context is still the one that the frame recorded, and any
run-time override in effect was set for `code_pgm`. So a callback of the caller, a closure of the caller, and the
library's own code that such a callback calls (it runs under another Program context) get no relief, and neither do
threads or asynchronous tasks that the operation starts, which have no frame.

The mask is explicit: `DOM_UNCONTROLLED_API | DOM_FILESYSTEM | DOM_NETWORK | DOM_EXTERNAL_PROCESS`; anything else
is `SANDBOX-CAPABILITY-ERROR`. `DOM_UNCONTROLLED_API` is applied where the domains that a library module declares are
lifted from the options of its own code (`qore_relieve_module_declared_domains()`); the class bits are added to the
library relief of the restriction classes of uncontrolled APIs (`qore_uncontrolled_api_library_relief()`). The relief
lifts only what module code takes from its caller; the policies of the sandbox and the library's own options stay.
Creation is refused unless the callback is a callback of the creating Program (a function, static method or closure;
not a bound callback or a capability) and the creating Program has none of the declared domains restricted.

The frame cannot tell the capability's own code from other code of the same Program that runs in the same Program
context (a closure or call reference that the library made and the caller passes back in, an object of a library
class), so a capability with a declared relief takes plain data arguments only: any other type (a call reference, a
closure, an object, a reference, any type not known to be data) in its arguments raises SANDBOX-CAPABILITY-ERROR
(`SandboxBoundCallReference::refuseReliefCode()`, a whitelist; nested lists and hashes included, fail closed past a
depth of 32). What it cannot see is the library's own state: a library that registers a callable of the caller (or a
library-made callable that the caller handed back through another entry point) and runs it inside the capability runs
that code with the relief. The relief is for the code path of the capability as a whole, and the author of a capability
must never run in it a callable, object or name that the caller could have chosen; the documentation says so
(`sandbox_capability_domain_relief`). Binding the relief to single functions would need a hook in every execution mode
and is not done.
The caller restriction snapshot that an operation takes for later (`qore_caller_restriction_snapshot_private`) leaves
the declared relief out: it uses `qore_uncontrolled_api_library_relief(pgm, false)`.

While a frame exists, a builtin variant of the uncontrolled-API domain that was fixed when the code was parsed is
decided against the restrictions of the caller as a variant found at run time is
(`check_sandbox_restricted_builtin()`), so a capability that declares nothing refuses both and one that declares the
domain allows both. Outside a capability a fixed call is unchanged.

## Code compiled in another Program than the one it runs in (qore#7202)

Rule: code runs in the Program that compiled it. Methods of imported classes and imported functions enter their
Program (`qore_get_method_pgm_context()`, `qore_get_function_pgm_context()`), and so do closures: a closure whose
Program (the Program of its object, `QoreObjectClosureNode::getProgram()`, or the current Program where it was
created) is not the one that compiled its code, as for a closure created in a method of an imported class, is marked
when it is created (`qore_closure_note_execution_program()`, `QoreClosureBase::runs_foreign`), and its call path
(`UserClosureFunction::evalForeignClosure()`, out of line, and `evalClosureNamed()`) holds the compiling Program and
passes it to the call helper, which enters it as a method call does. The names that the code looks up at run time
(`call_function()`, `create_object()`, `get_call_reference()`, the global variables, namespace paths) therefore
resolve in that Program, and its options and sandbox are that Program's. Ordinary closures only test the flag.

As defence in depth, code compiled in one Program that nevertheless runs in another Program runs with the
restrictions of both and is never the code of the Program that it runs in; the sandbox of the Program that compiled it
governs it.

Every path that calls a user variant sets its runtime parse options override
(`qore_set_user_call_runtime_po_override()`); for code that is not a module's, the case `exec_pgm != uvb->pgm` takes
the slow path, which:

- runs the code with the restricting options of both Programs and only the explicitly-allowed options (`PO_ALLOW_*`)
  that both have (`qore_compose_module_call_parse_options()`), so run-time checks of the runtime parse options
  (functions and methods found by name, builtins) refuse what the code could not parse;
- records the compiling Program in the thread's override state (`QoreRuntimePoState::code_pgm`); its restrictions are
  computed from it where they are checked.

The call holds the compiling Program: it counts the thread in that Program as a call into it does, without entering
it, as the code refers to what is deleted with it (functions, classes, constants, types). The hold is taken by
`UserVariantExecHelper` (`ProgramThreadCountContextHelper::holdForeignCodeProgram()`, released with the context's
other exit work, `exit_work`, which costs a context that has none nothing more) and, with `QoreForeignCodeProgramHold`,
on the other paths that run such code: the call path of closures (`UserClosureFunction::evalClosure()` and
`evalClosureNamed()`, before the call helper reads the variant's parameter types; the call then enters the Program as
well) and the installation of the options captured for a thread or callback
(`QoreThreadRuntimeParseOptionsHelper`), so the expression of a thread that such code starts holds the Program for the
thread's life, and does not run if the Program cannot be held. A closure that runs in another Program than the one
that compiled it marks its variant when it is created (`qore_closure_note_execution_program()`,
`UserVariantBase::FAST_CALL_BLOCK_RUNS_FOREIGN`), so the fast paths of native code, which test the variant's
`fast_call_blocks` with the one load that they made for a deletion of its Program before, take the call path for every
closure of that variant and read nothing of it first. The inline IR calls and the other JIT fast calls run code in the
Program that compiled it, which debug builds assert (`qore_rt_assert_own_program_code()`; and in the direct closure
call). The hold receives the exceptions of the destructors that the completion of a deferred deletion runs in the
call's sink; the installation of the options of a thread or callback has no caller that receives them, and reports
them. So the deletion of
the Program waits for the call (`waitForAllThreadsToTerminateIntern()`), a deletion by the code itself is deferred until
the call has left (`deferDerefIfRunning()`, completed by `decThreadCount()`), and the call is refused with
`PROGRAM-ERROR` once the deletion has started or while code is parsed in the Program, as an entry into it is. The
variant keeps the Program allocated (`UserVariantBase::setProgram()`, a dependency reference) for the state that names
it; a capture of the state for a thread or callback takes a dependency reference of its own
(`QoreThreadRuntimeParseOptions::refPrograms()`).

The state is positional like the rest of the override: a call of other non-module user code clears it (`setCleared()`),
so host code that the foreign code calls answers for itself; a call of module code keeps it
(`qore_set_module_call_runtime_po_override()`), as the nearest non-module caller of that module code is the foreign
code; a thread that it starts captures it; a module load clears it (`LoadTimeParseOptionsHelper`). It counts
(`qore_foreign_code_counts()`) in:

- the caller walk (`qore_get_caller_domain_restrictions()`, the one rule of `isCallerRestricted()`,
  `isLentToRestricted()`, `callerMayReadExternalInfo()`, `callerMayReceiveHostSecrets()`, the declared domains of
  module code and the restrictions that objects, call references and threads record), also through the module code
  that the foreign code calls;
- `qore_caller_is_sandboxed()` (which reports the compiling Program's ID) and `qore_granted_caller_is_sandboxed()`;
- the terminal check, which never treats such code as trusted host code;
- the walk of the sandboxes that govern the thread (`visit_thread_sandbox_stack()`), which visits the compiling
  Program's own and kept managers first, in addition to those found below (policy, interrupts, limits), so a manager
  that the compiling Program gets after the code was given out governs it as well.

The trust tests that look at the code that is current (`qore_calling_code_is_untrusted()`,
`qore_calling_code_is_sandboxed()`: changes of a sandbox and its isolation domain, `Program::setSandboxManager()`, the
host's registry values and module options, the sandbox introspection APIs, `defer_thread_cancel()`, module commands to
another Program) and the application of an asynchronous I/O callback count the compiling Program through
`qore_foreign_calling_code_program()` only while the foreign code itself is current: module code that it calls answers
for itself in them, as it does for the code of the compiling Program (qore#6749).

As for the restrictions of a sandboxed caller, the state counts under a host grant only if it was set inside the grant
(its generation, `caller_restrictions_gen`, which a module call that passes the state on unchanged keeps), except when
the foreign code itself is current. Code that runs in the Program that compiled it never takes the slow path. The state
does not grow: `override_replace` is a flag, as the options that an override replaces are always those of
`QORE_MODULE_OWN_ACCESS_OPTIONS`; `apply_runtime_po_override()`, which the per-statement path of the AST interpreter
inlines, selects them from a table (`qore_override_replace_options`), so that its operations on the options stay
vectorized (a branch or a mask computed from the flag made GCC use scalar code there, with more registers saved in
`swap_runtime_statement_location()`).

Names that code looks up at run time are resolved in the Program that it runs in, which is the Program that compiled
it (see the rule above); a closure that its Program runs in its own Program (the usual case) is not marked and does
not take the out-of-line path.

## Objects that the host lends are grants (qore#7052)

An object of a class of a library module (or a class with a module base class, `qore_class_private::spansPrograms()`)
that code of a non-module Program creates, while no restriction other than `PO_NO_UNCONTROLLED_APIS` applies to that
code, has `qore_object_private::capability_origin` set; so does an object that a method of such an object creates
(nested lending). The flag is computed with the creation origin in `qore_capture_sandbox_provenance()`;
`qore_creation_by_lending_code()` requires a non-module Program on the stack, or a capability frame that is newer
(by grant `seq`) than the innermost module initialization barrier, so the state that a library creates in its
initialization, also in a first load inside a lent method, or for nobody is not lent. A module that is not library
code (loaded by its path or found through a module path that a Program added) has no barrier when unrestricted code
loads it, as its code runs with the restrictions of that code; every `QoreModuleInitSandboxBarrierHelper` therefore
also marks the load and initialization of any module with its `QoreModuleStateInitMarker` member, which sets
`ThreadData::module_init_seq` (a `grant_seq` number, saved and restored, with no allocation), as does the lazy run of
a qcc-compiled module constant's initializer (`qore_aot_run_pending_constant_init()`), which sets no barrier. As every
barrier is set by such a helper just after its mark, the mark also stands for the innermost barrier:
`qore_creation_by_lending_code()` reads only the mark, and treats one newer than the innermost capability frame as it
treated a barrier: the objects created then are the module's state, which every Program that requires the module
reaches, and are not lent (qore#7870).

The grant is not set per call: `ProgramThreadCountContextHelper::set()` with the receiver (the method-call entry points:
`CodeEvaluationHelper`, the JIT fast method paths and the IR interpreter's inline method calls) pushes a
`ThreadData::CapabilityFrame` only when the call switches to the Program of the method's code, the object has the flag,
and the Program that calls it is not a module's and can be restricted (`qore_lent_method_call_needs_frame()`): only the
code that the object was handed to uses it as a grant, while library code acting on an object that it holds or was given
lends nothing. `qore_program_restrictions_seen` (no Program ever restricted a domain) and the monotonic per-Program
kinds of `SyncParseOptions::optionsSeen()` (a domain restriction, a module's Program) make the decision without reading
the 128-bit options. Such a call sets the call's runtime parse options override (the restrictions of a sandboxed caller)
before the frame (`CodeEvaluationHelper`), so the frame's snapshot holds it in every mode. The JIT and IR fast method
paths would set it after the Program was entered: the override's new generation would then count the caller's
restrictions inside the frame, and the method would lend nothing (fail closed). They therefore leave a call that would
push the frame to the generic path (`qore_object_private::fastMethodCallMayEnterCapability()`: another Program, the
flag, a Program that had a restriction, and the test of the calling code, made before the entry by the out-of-line
`qore_lent_method_fast_call_needs_frame()`); a module's method that its first call lowers (qore#5719) is otherwise
called inline by the IR interpreter and native code from then on. Outside a lent method, an object created while a
policy barrier is active (also that of a system-policy capability, whose code runs for the host that created it) is not
lent, so a grant does not outlive itself. Calls within a Program never read the flag, and the object's provenance
pointer (which the JIT/AOT direct-call guards test) is unchanged, so calls of lent and other objects cost what they did,
except the calls of lent objects that push a frame, which take the generic path; `restoreContext()`, which runs only
for a switched context, pops the frame. No frame is pushed when the innermost provenance frame (apart from the object's own)
is a call reference that restricted code created (`QoreSandboxContext::reference`; the frames that a barrier hides are
looked at, too, which can only withhold a capability, never give one), so such a reference cannot launder
its restrictions through a lent object; `std::bad_alloc` leaves the frame out (fail closed). No frame is pushed for a
call made while the object's destructor runs (the object's status is no longer `OS_OK` once its deletion or the release
of its last reference started): the code that deletes the object or releases its last reference does not call it as a
capability. The frame records the Program of the lent method's code (`CapabilityFrame::code_pgm`, the Program of the
class that declares the method, so for an inherited method the base class's module): in a lent method, only an object
of a class of that module Program is lent, not one of another module's class or of a class that the caller supplies,
so a factory that creates an object of a class that its caller names cannot mint a capability of another module's
class; every class of its own module stays reachable through it (and through a deserializer, with caller-chosen member
state). A call from module code pushes no frame, so a base-class method that calls an override in the subclass's
module keeps the base module's frame, and the objects the override creates are not lent (fails closed). A thread that
a lent method starts keeps the grant for its life; the objects it creates are not lent (no frame on that thread).

The innermost capability frame is a grant like a policy barrier, ordered with them by `GrantSnapshot::seq`
(`qore_get_innermost_capability_frame()`): the walk stops at the context entered for the method, so the caller's
Program is not counted, the provenance frames from the one innermost at entry down are not counted, and only
`QORE_GRANT_LENT_DOMAINS` (file system, network, external information) are lent; the other domains and the loading
of native code are decided as without it. The user-facing text is `sandbox_lent_objects` in
doxygen/lang/222_sandboxing.dox.tmpl. Tests: examples/test/qore/security/caller-restriction-capability.qtest.

Lending rule (qore#7945): restricted or sandboxed code works with its own connections and their clients and with what
trusted code lends it: for code that may not receive the host's secrets, `get_connection*()` use only the caller-scoped
provider modules (qore#6844; for example, its own group's connections), while other restricted code is trusted with the
host's registered connections.  Lending an object authorizes the borrower to everything that the object holds: its
secrets, connection options and information, `update_options` callback and datasource, and the connection of a data
provider or the client that it uses, so a lent object's configuration or credentials reaching its borrower is not a
cross-owner leak, and no library method compares its caller with the object's creator to refuse it.  The rules that
remain for a borrower are not ownership: functional domains, the policy of its sandbox (file system, network, SQL
text), the host's ambient credentials (`qore_caller_may_receive_host_secrets()`), masking, pinning, the mutation and
lifetime of objects (`qore_check_caller_owns_object()`), and the binding of a lent connection's clients:
`AbstractConnection::isRestrictedBorrower()` is true for a borrower restricted from `DOM_NETWORK`, and for it both
`get()` (`RestConnection::getImpl()`) and `getAsync()` (`checkLentAsyncTarget()` + creator proof) bind the clients that
they create to the connection's creator and target.  User-facing text: `sandbox_lent_ownership` and
`sandbox_lending_policy`.

The state of a lent object is withheld as for sandboxed code (qore#7983): `QoreSerializationCaller::restricts()`, the
one rule of formatting (`QoreObject::getAsString()`) and of serialization and deserialization (qore#7146), also takes
the object, and withholds the non-public declarations of a protected class (declared by trusted code, without
`SandboxSerializable`) of an object with lent state from code that `qore_caller_restricts_lent_domain()` finds
restricted from a lent domain: `qore_caller_lent_to_restricts_domain(QORE_GRANT_LENT_DOMAINS)`, in which a capability
frame lends nothing, so parse options alone count, and so does the borrower below library code that acts for it.

`qore_object_private::lent_state` is set by `qore_capture_sandbox_provenance()` from the first condition of a
capability: the object's class's code is a module's (or spans Programs) and the creating code is restricted from no
lent domain. So it covers more than `capability_origin`: also an object of another module's class that a lent method
creates, one created under a host grant, in a thread that a lent method started or in a module's initialization,
none of which is a capability. A copy takes it from its original (`qore_object_private::copyData()`), as the
copy that a borrower makes holds the original's state; the copy is not a capability. The objects that restricted code
creates itself (also with library code that it calls) record its restrictions and have no lent state.

The class context exemption is unchanged (the object's own class and the classes with private access to it keep its
state); host code that the borrower calls answers for itself. The trusted APIs (`Program::serialize()`,
`Serializable::serializeTrusted()`; `QoreSerializationCaller(true)`) apply the lent-state rule as well, decided in the
API's frame when the caller is created, as code restricted by parse options only is not sandboxed and can call them. Deserialization checks the class again after the object
is created, as only then is it known whether its state is lent (a lent method creates objects of module classes with
lent state). Decided once per serialization or formatted object, after `chainSandboxed()`; costs a load of
`qore_program_restrictions_seen` where no Program ever restricted a domain. Static class variables are class state and
keep the rule of #7146. Reflection needs nothing: its private member access already applies to any code whose parse
options restrict a domain (`QoreReflectionCaller::member_access`). Tests:
examples/test/qore/security/lent-object-format.qtest.

The owner rules of the non-public members and methods of objects (qore#6842, qore#7033, qore#7102) apply to an object
with lent state for the code of a class that code restricted from a lent domain declared (qore#8007, qore#8774):
`qore_object_private::sandboxedWriterDeniedIntern()` and `heldReaderDeniedIntern()` answer for a class that sandboxed
code did not declare with `lentStateDenied()`: the object has `lent_state`, a Program ever restricted a domain
(`qore_program_restrictions_seen`), the object is not of the class or of a subclass of it (by class ID: the restricted
code's own object), and the parse options of the class's source Program restrict a lent domain
(`qore_program_restricts_lent_domain()`, which covers `QORE_GRANT_LENT_DOMAINS | PO_NO_DATABASE` so that `PO_NO_DATABASE`
subclasses cannot reach the private state of lent `SqlUtil` / driver objects whose modules declare `DOM_DATABASE`, while
host grants themselves still lend only `QORE_GRANT_LENT_DOMAINS`; objects of module classes created by module code while
executing inside a module method of an existing `lent_state` object — tracked on `ThreadData::lent_state_method_frames`
across `CalleeContextHelper`, `ObjectSubstitutionHelper`, and `CodeContextHelperBase` (pushed only when
`td->current_pgm` is a module Program, so host classes inheriting module classes such as `QUnit::Test` do not leak a
lent-state frame into plain functions of restricted modules), masked on entry to a non-builtin non-lent object or
non-module Program (`ProgramThreadCountContextHelper`, `QoreProgramContextHelper`), so builtin helpers such as
`Reflection::Class::newObject()` called inside a lent method preserve derivation, and cleared across module
initialization (`td->module_init_seq`); a lent-state frame that cannot be recorded (`std::bad_alloc`) treats the thread
as inside a lent-state method until the helper that failed to record it leaves its context
(`ThreadData::lent_state_method_lost_helper`, fails closed for that call only) — keep `lent_state` regardless of which subset of
`QORE_LENT_STATE_PRIVATE_ACCESS_DOMAINS` the caller restricts and regardless of any restrictions that a non-library
module inherited from its first loader, closing the partial-overlap fail-open case where a module loaded first by
`PO_NO_NETWORK` code is later used by a `PO_NO_NETWORK | PO_NO_DATABASE` borrower; `AbstractTable::getTable()` with the
internal `datasource_of` option constructs the table inside `owner_src.createTableOnDatasource()` so tables derived from
a lent database or table keep `lent_state` from construction time; objects directly instantiated by restricted code
itself, created on behalf of a non-lent object such as a guest's own `Table` on a lent datasource, or created inside a
guest callback invoked from a lent method do not receive `lent_state`; a builtin class is trusted; a
released class is judged by the options that its Program had then, `released_lent_restricted`). It is a rule of the
class, as the sandboxed one, not of the caller walk:
the host's subclass that restricted code calls keeps its access. A non-library module (loaded by path or from a
Program-added module directory) that restricted code loads first takes that code's restrictions as its own options
(`get_inherited_module_parse_options()` / `QoreModuleDependencyRestrictionHelper`), so its classes are restricted code
too for `lentStateDenied()`, while library modules found on the process-wide module path keep their own options
(`qore_module_load_has_own_options()`, qore#6874), also when trusted code added that directory to the Program's module
path in another spelling, such as one with `..` or through a link (qore#10198); in either case, `lent_state`
propagation follows active lent-state receiver derivation (`qore_in_lent_state_method()`), not the module Program's
inherited parse options, so host-lent objects of a restricted-first-loaded module still protect their derived objects
and a restricted borrower's own objects of that module still do not get `lent_state`. So the member reads, writes,
lvalue operations, slices, whole-object reads and non-public method
calls of every execution mode refuse it, through the paths that already check sandboxed classes;
`QoreSerializationCaller::restricts()` does not exempt such a class's private access for an object with lent state
either, so formatting in its method withholds the state. The gate of these hooks, `qore_sandboxed_code_active()`, reads
`qore_owner_rules_present`, which `setSandboxedFlag()` sets, and, for the classes of a Program whose options restrict
a lent domain, `qore_program_lent_gate()` (a class that takes a set gate) and `SyncParseOptions::openLentGate()` (a
Program that may have classes, before `store()` publishes such options) set: one load where no code was ever sandboxed
and no such class exists. Once it is set and no code is sandboxed, the gate is the class's
(`qore_owner_rules_active(class_ctx)`, and `qore_owner_rules_active_for_context()` for the hooks that take no class
context, with the thread's class context, which is the one that the checks use): `qore_class_private::lent_gate`, a flag
that the class shares with the options of its source Program (`SyncParseOptions::lent_gate`, created with a Program's
options and set before they publish options that restrict a lent domain, never cleared). Every constructor of a class
takes it from the class's `spgm` (a default member initializer, so the copies of a class share it with their source); a
class declared before its Program was restricted has it set when the Program is, and a released class keeps it. So only
the code of a class whose source Program ever restricted a lent domain takes the checked paths (the outlined method
call, the dispatch of the getters and setters that AOT code inlines, the cold member checks); the code of every other
class pays the gate's load and the class context's flag; the process-wide flag is set only once such a class exists (a
class that takes a set gate, or a Program that may have classes before it sets theirs), so a process whose restricted
Programs declare no class pays nothing more. A method call reference that the code of such a class (or of a class declared by sandboxed code, whose `lent_gate` is
also set by `qore_program_private::setSandboxedFlag()`, qore#8774) creates is called in the class context of its
creator (`qore_call_ref_lent_ctx()` in `CallReferenceNode.cpp`, `RunTimeObjectMethodReferenceNode::evalInContext()`,
and the fast-call guard in `JITRuntime.cpp`), so that the check of the non-public method that it selects is the
creator's, also when code without a class context or trusted code (a callback) calls it. The rules of sandboxed code only (object ownership at creation, deletion, whole-object reads without a class
context) keep their own gate, `qore_sandbox_owner_rules_active()` (`qore_sandboxed_code_present`). Tests:
examples/test/qore/security/lent-object-private-access.qtest.

## The owner checks decide for the caller of the receiver (qore#8570)

A call of a method of an object with provenance applies the provenance as a frame (`QoreSandboxProvenanceHelper::set()`,
recorded in `ThreadData::receiver_provenance`), so that what the object's code does is governed by the sandbox that the
object was created for. The owner checks of an object (`qore_owner_check_caller_created_object()`, behind
`SandboxManager::checkObjectOwnedByCaller()`, `SandboxManager::isObjectOwnedByCaller()`, `qore_caller_owns_object()`
and `qore_check_caller_owns_object()`) leave out, through `QoreProvenanceFrameSkip`, every frame that a call applied
for the checked object as its receiver, wherever it is on the stack (a Program switch applies the object's provenance
again), and the innermost frames that the calls of builtin methods applied for their receivers (two for an object with
a builtin origin; the code of a builtin method acts for its caller, as for `qore_caller_no_host_dirs()`, qore#7039)
while the builtin's own code makes the check: `qore_mark_builtin_receiver_frame()` records the stack location of the
builtin's call (`ReceiverProvenance::call_loc`), and the frames count once Qore code that the builtin calls back has
pushed a location of its own. A frame is the object's alone only if no code of another object runs under it: a call
of a method of an object whose provenance is the innermost frame's context (a copy has its source's context,
`setCopyProvenance()`) applies no frame, so `QoreSandboxProvenanceHelper::set()` records it for that frame
(`ReceiverProvenance::elided_by`, when the frame is recorded for another receiver; the inactive helper keeps the frame
as its `previous` helper so that its destructor removes the record), and a frame with a record of another receiver
counts. A record that cannot be allocated sets `ThreadData::receiver_elision_lost` until that call returns, and the
owner checks then count every frame (fail closed).
Otherwise an object that trusted code created while it served sandboxed code, which that sandbox governs and no sandbox
owns, could be changed by nobody: every caller of its setters would count as code acting for the sandbox. Every other
frame counts, as do the Programs of the stack and the sandboxes of the thread, so sandboxed code that calls the
object's method, a closure or thread of sandboxed code or one that trusted code made for it, and a method of another
object of the sandbox's provenance still do not own the object; a caller that is sandboxed is compared with the owner
as before. The serialization of a receiver leaves out its one frame the same way (qore#7146). The rule of whole-object
reads (`qore_object_private::callerReadsNonPublicMembers()`) and the shared-object rule (`checkSharedOwnerChange()`)
keep the full walk. Tests: examples/test/qore/security/sandbox-owner-receiver-caller.qtest.

## Only the owner stores code and objects in the public members of a lent object (qore#9701)

`SandboxManager::restrictBorrowedMemberChanges(obj)` gives an object the rule; `AbstractConnection` calls it for every
connection. The value is checked when it is written, not when another user reads the member, so no reader pays and there
is no time between a check and a use.

**State.** `qore_object_private::gate_flags` (one byte in the padding beside `write_gate`) has the flag
`GF_LENT_MEMBERS`; `write_gate` has the bit `WG_MORE_RULES`, which is one of the member-write bits, so a write of an
object without rules runs the same instructions as before. The bit is the last one of `write_gate`: a later rule for
member writes takes a flag in `gate_flags`, adds it to `GF_MEMBER_RULES`, and uses the same bit. The flag is stored
first and the bit after it with release ordering; a reader loads the bit with acquire and then the flag. Neither is ever
cleared. The flags `AG_*` of the same byte are no rules for writes and never set the bit.

**When it applies.** The call stores the flag only; `finishMemberRules()` sets the bit when the whole construction has
ended (`execConstructorImpl()`) and after the copy methods (`execCopyImpl()`, which takes the source's flags with
`copyMemberRules()`), and `activateMemberRules()` after the class data of a deserialized object
(`QoreSerializable::deserializeIntern()`). The constructors of subclasses and library code that builds an object for its
caller therefore store code as before. A copy that a borrower makes is not owned by it and has the rule. A deleted
object has no members to write.

A constructor or a copy method can give the object to other code before it ends. If its arguments cannot be released
without an exception after the constructor has ended, or an exception ends a copy method, the caller does not get the
object, but the other code keeps it: `finishMemberRules()` therefore prepares the members with an exception sink of its
own, as the preparation ends at the first exception in its sink, and deletes the object if they cannot be prepared. The
rule is in force before the preparation starts; the deletion runs the destructor (of a completed object) before it
detaches the members, so other code can still write through a weak reference that was not prepared until the destructor
has ended.
`finishMemberRulesAfterFailure()` does the same when a C++ exception leaves a copy method and when a construction failed
(`obliterate()`, on every way out of a constructor: an exception, the end of the thread, a C++ exception), as another
owner of a failed object keeps it (`dgc.md`); an object of a class whose construction failed before it asked for the
rule has none. The objects of a failed deserialization are invalidated
(`~ObjectIndexMap()`), also when a C++ exception ends it, and need neither.

**The rule.** `lentRuleApplies(mem)`: the object has the rule, the member is public or not declared for the class
context of the write, and `qore_caller_owns_object()` is false (an exception there counts as "does not own"). Then
`qore_lent_changes_check()` compares the member's value before and after the change: the new value may hold no closure,
call reference, reference, object or weak reference to an object, at any depth, that the old value of the same member
did not hold. Each list and hash is visited once; the limits of the walk are those of the registered objects
(`QoreRegisteredValueCheck`), and a value that exceeds them is refused.

**Where it is checked**, always with the object's lock held, so that no other thread sees a refused value:
- lvalues: `checkSharedLValueChangeIntern()` sets up a `RegisteredMemberWrite` with `lent`; the operation works on a
  temporary value, and `finishRegisteredWrite()` checks it and commits it. `reg` and `lent` are independent: a
  registered object with the rule passes both checks
- hash merges into the object: `mergeImpl()` checks the public members together; members in external storage and the
  merge of another object are refused
- the C++ API and Reflection: `setValueStoreIntern()`
- weak references to a list or a hash of the object: `pinWeakTarget()` marks the container
  (`qore_container_mark_lent()`), and the write through the weak reference is refused to any code that a sandbox
  governs (`refuseRegisteredWeakTarget()`). The mark is not the one of registered graphs, whose changes by other code
  are made in a copy and committed (qore#8936): a list or a hash with the lent mark alone is changed in place, with the
  lock of the changes through weak references held

**Values with weak references.** A write through a weak reference to a list or a hash is made in place and passes no
check of the object that holds it; and what a weak reference inside a value designates belongs to other code, which
changes it as its own variable. So what a public member holds is made unreachable for both when it is stored, whoever
writes, also the owner: `qore_lent_value_prepare()` copies each list and hash of the value that a weak reference
designates, and replaces each weak reference to a list or a hash with a copy of what it designates, also inside those.
A cycle of weak references cannot be copied and is refused. Private members keep their weak references: only the code of
the class writes them. The function does nothing while no weak reference to a list or a hash exists in the process
(`qore_weak_container_holders`); otherwise it walks the value once. It is called:
- for lvalues: `checkSharedLValueChangeIntern()` sets `ColdLentPath` in the helper for every writer of a public member,
  and each operation that adds a value calls `detachRegisteredStore()`, also an opaque assignment. A weak assignment
  stores no value: it marks its source (`markLentWeakSource()`), so that sandboxed code that reads the weak reference
  cannot write through it; code that does not own the object cannot make one (`qore_lent_changes_check()`), and
  nothing is marked for its attempt, as the mark stays and other code can hold the list or hash
- in `setValueStoreIntern()`, before the value is checked, also for a member in external storage
- for the operand of a hash merge: `prepareMergeOperand()`, before anything reads the hash. The merge checks these
  values and then stores the same ones: a list or a hash that is copied after the check can hold what another thread
  wrote through a weak reference in between. A merge into a registered object uses it too, with
  `qore_weak_target_detach()`. `mergeInternImpl()` prepares only the values of a merge of another object, or of an
  object that got the rule since
- for members in external storage: in `evalMemberAccessorSet()` and `evalMemberWriteGate()`, which every such write
  passes; as the core does not see that storage, they apply from the call of `restrictBorrowedMemberChanges()` on
- once for the values that the public members hold when the rule comes into force: `activateMemberRulesIntern()`, which
  sets the bit first, so that a later store through an lvalue or a merge is prepared by the store.
  `qore_lent_member_prepare()` marks the lists and hashes that weak references designate
  (`qore_container_mark_lent()`) and does not copy them, so that the weak references that the class took to its own
  members stay valid; only a member whose value holds a weak reference inside a list or a hash is stored as a later
  store stores it

A list or a hash that a weak reference designates is copied, and marked, with the lock of the changes through weak
references held (`QoreWeakReadGuard`): a change that has the lock first is in the copy, a later one sees
the mark. A value that is stored in a registered object is copied in the same way (`qore_weak_target_detach()`); in
both cases what the copy gives up is released after the locks, as the copy can hold the last reference to a value that
another thread replaced meanwhile. A change of a container of a registered graph, which is made in a copy, takes the
lock while it makes the copy (`weakRegisteredTarget()`) and while it applies the change (`commitWeakRegistered()`), so
the preparation of a value and `qore_lent_changes_check()` exclude it as well. No thread waits for such a lock while it
holds another one: a helper that holds one releases it before it commits, and a store that would have to wait (a write
through a weak reference in a member, of a value that another thread changes at that time) raises `LOCK-ERROR`. What
the walk copies, replaces or reads through weak references is held (`QoreWeakTargetHolder`) and released with no lock
held, except when the memory for that is not available.

A value that cannot be prepared is not stored, and the entries that the path of the write created for it are removed
(`LValueHelper::write_rejected`); a merge with such a value stores none of its members.

The check of a write (`qore_lent_changes_check()`) compares the new value with the one that the member holds. Host code
can have a weak reference to a list or a hash of the current value and change it meanwhile, with the lock of such
changes only and not the one of the object, so the check reads each list or hash that a weak reference designates in a
copy made with that lock held (`QoreRegisteredHeldCollector::getReadable()`). This is the check of the rule of lent
objects only: the checks of registered graphs (`QoreRegisteredValueCheck`), which also run for an object that is
registered and has the rule, do not use these copies. The copies are kept until the values have been compared, and are
released with no lock held. A list or hash that both values hold is read in one copy, so a change of data beside it is
not refused because its objects changed between the two reads. The new value of a change in the member's value (`o.a.x
= 1`) is itself a copy of the current one: `LValueHelper::copyOnWriteNode()` makes it with the same lock held. For a
write that is checked, the helper also keeps a second copy until the write has ended: the lists and hashes in the copy
that is changed are then always shared, and so copied before they are changed, also if host code replaces them in the
original meanwhile, and no weak reference sees a change that is refused later. If host code stores an object or code in
the list or hash that this step copies, and removes it before the check reads the current value, the change is refused
and can be made again.

A path can go on from a member of a lent object to another object that the member holds (`o.inner.x`). The rule is the
one of the object that is written: `setLentPath()` clears `ColdLentPath` if that object has another rule, and
`LValueHelper::isLentPath()` looks at the last object of the path, as an object without a rule is not asked. A
member in external storage ends the path that the lvalue records, so `setMemberWriteGateLValue()` clears the flag there.

A removal stores nothing and is not checked. A thread that binds a member before the bit is set, while the object is
still being constructed, is one that the constructing code gave the object to; its write counts as made before the end
of the construction.

Tests: examples/test/qore/security/lent-member-changes.qtest (the borrower's code in each mode),
lent-member-changes-alloc.qtest (allocations that fail, in the modes without native code),
lent-member-changes-host.qtest (host code that a borrower calls, in each mode and compiled by qcc: the objects have only
`WG_MORE_RULES`, so each refusal shows that the write tests the gate for this bit), lent-member-changes-debugger.qtest
(data breakpoints use a bit of the same byte), examples/test/module-cpp-api/member-accessors/lent-member-accessors.qtest
(members in external storage), and examples/test/qlib/ConnectionProvider/LentConnectionMembers.qtest.

## The objects that a builtin method returns are its caller's (qore#9565)

A builtin method runs with its receiver as the current object and under the receiver's provenance frame, so an object
that it creates records the provenance of the code that created the receiver, and `qore_creator_is_sandbox_owner()`
gives it that code's owner. That is right for an object that the receiver keeps as its own (a member, a temporary
operation of a blocking call, the queue of a constructor: qore#6842), and wrong for one that the method returns: an
object that trusted code got from a method of a tenant's object was governed by the tenant's sandbox
(`isGovernedObject()`) and could be deleted by it, and a tenant owned what another tenant got from its objects.

Such a creation is made with `qore_new_caller_object(receiver, ...)` or in a `QoreReceiverCallerCreationScope(receiver)`
(include/qore/intern/QoreSandboxProvenance.h), the scope that the factories of the SQL classes took for qore#9040 (see
design/datasource-mutation-observer.md): while it is active, `qore_capture_sandbox_provenance()` captures the calling
code without the frames that the call of the method applied for its receiver (`qore_receiver_caller_context()`) and
`qore_creator_is_sandbox_owner()` decides the owner by the object of the calling code (`runtime_get_caller_object()`,
`qore_creation_caller_created()`).

Only the frames of that one call are left out (`QoreProvenanceFrameSkip::forCreation()`): the innermost ones that are
marked as those of a builtin's call at the innermost stack location. If a Qore method of the receiver calls the builtin
method (a class that inherits `Dir` calls `openFile()` on itself), that method is the calling code. Its call applied the
receiver's frame, and the call of the builtin method applies none, as the innermost frame has the receiver's context
already; the frame counts, so the new object is governed and owned as one that the method creates with `new`, whoever
called the method. The same holds for code that the receiver's method calls (a function, a closure or call reference
that it was given): it runs under the frame. The owner checks (qore#8570, above) keep their wider rule, which leaves
out every frame applied for the checked object: they ask who may change the object, and its own code changes it for the
code that called it. The declarations of the SQL mutation
observers (`qore_capture_receiver_caller_sandbox()`) follow the owner checks. A builtin method that calls a builtin
method of the same object through `QoreObject::evalMethod()` would be the calling code of the second one; no method in
lib does this for a method that creates an object for its caller.

A builtin variant that a user class inherits beside an overload of its own is called through a method of the user
class, which differs from the call of a builtin method in two ways that the scope undoes, so that the result does not
depend on the class of the receiver:
- the receiver's frame is not marked as a builtin method's, as the variant is not known when it is applied:
  `qore_mark_builtin_variant_receiver_frame()` marks it once it is, for the creation scope only
- the call enters the Program of the user class (`qore_get_method_pgm_context()`), which is then the current Program
  although none of its code runs in the call. The scope switches the thread back to the Program that made the call (the
  current Program, its thread data and the chain of Program contexts, not the counts and handlers of the entry) and
  returns to the Program entered when it ends. The capture, the owner decision and the new object's own Program then
  all take the calling code's, and the Programs further down the stack count as they do for `new`. It switches only if
  the innermost stack location is that of a builtin's call that entered the current Program; Qore code that the builtin
  calls back has a location of its own, and a method of the user class that calls the variant on its own object enters
  no Program: that method is the calling code. The runtime parse options stay those of the call. Not entering the
  Program of the user class for a builtin variant at all would change its functional-domain checks as well

The call Program context is that of the calling code in every scope: the scope sets it to the current Program, as the
call of the method had replaced it with the Program of the receiver (`CodeContextHelperBase::init()`). The context that
a skipped frame recorded (`ReceiverProvenance::caller_call_program_context`) is not enough: a receiver without
provenance, such as one that the code of a Program created before the Program got its sandbox, has no frame. It counts
only where no Program is current.

### Call references

A call reference to a method of an object creates for the code that created the reference, as a closure does, whoever
calls it. A closure's code runs in the Program of its creator and with its creator's object, so a builtin method that it
calls is called from there. A reference has no code of its own: a method of a builtin class runs in the creator's
Program (the `pgm_ctx` of `qore_method_private::eval()`), but a method of a class with an overload of its own runs in
the Program of the class, and the object is that whose method calls the reference. So the reference records what a
closure does and the scope makes that code the calling code:
- `QoreCallRefCreatorOptions::creator_pgm` and `creator_self` are the Program and the object of the code that creates
  the reference, both held with weak references (`ResolvedCallReferenceNodeIntern::captureCreatorView()`), which are
  not taken again for the Program and the object that the reference is bound to. The two classes of references to
  methods record them (`RunTimeResolvedMethodReferenceNode`, and `RunTimeObjectMethodReferenceNode` for an inherited
  method); a function or a static method has no receiver, and so no scope
- a builtin method that makes a reference for its caller (`<object>::getCallReference()`) records the object of the
  Qore code that called it, not its own, and none if a builtin function makes the call (`call_object_method()`): no code
  owns the object then (fails closed). `Program::getCallReference()` makes only references to functions and static
  methods
- a call of a builtin through the reference hands the record to the scope (`CodeEvaluationHelper::
  getReferenceCreator()`, in storage that the call does not use any more, so frames keep their size, and a call that no
  reference makes pays one test)
- the scope makes the creator's Program current with the caller's behind it, if the call does not run in it already. It
  is not entered, as an entry could run Qore code or be refused: `ProgramThreadCountContextHelper::setCreationRecord()`
  fills in a record on the chain of Program contexts, so that each walk of the calling code passes from the creator's
  Program to the caller's as after an entry, with no thread count, call budget, entry handler or thread initialization.
  The thread's local data is that of the Program only if the thread is in it, otherwise null, as for
  `QoreProgramContextHelper`; no Qore code runs in a scope. The frame of the reference comes before the switch, as for a
  closure, and the frames that the call applied for its receiver after it
- `qore_creator_is_sandbox_owner()` takes `creator_self` as the object of the calling code

The Program is not torn down while the scope exists (`qore_program_private::tryHoldForCreation()`, the hold of a batch
JIT compile), so whether it exists is decided once for every lookup. If it was deleted, a closure cannot be called, nor
a reference to a method of a builtin class, nor any reference that a sandboxed Program created: a call of such a
reference enters the Program (qore#9709, see "Call references" in design/program-thread-entry-handlers.md). A reference
of a Program without a sandbox to a method of a class with an overload can, as before
(`QoreCreationReference::lost`): the caller's Program stays current, but no code owns the object, whether or not the
caller is sandboxed. The rules for a creator with a sandbox that is not entered (a reference that it created in a
detached call) are stricter: the object is governed also where no manager is found, and if it records any provenance,
its owner is the one that matches no sandboxed caller (`qore_creation_receiver_lost()`). A Program that is sandboxed and
has no manager is treated in the same way.

The target is what `new` in the creating code creates. The table holds for direct calls, closures and references, for
every class of the receiver and whoever created it; T is trusted code, A and B are tenants (with A and B exchanged as
well). The receivers, creators and callers that the test covers are in
examples/test/qore/security/caller-creation/caller-creation-references.qtest.

|!Call|!Calling code or creator|!Caller|!Governed|!Owner
|direct|T|-|no|none
|direct|A|-|yes|A
|closure or reference|T|T|no|none
|closure or reference|T|A|yes|none
|closure or reference|A|T, A or B|yes|A
|closure or reference|A|B or T, in a method of B's object|yes|A and B
|closure or reference|T, in a method of A's object|T or A|yes|A
|closure or reference|T, in a method of A's object|B, also in a method of its object|yes|none
|reference, overload|T, deleted|T|no|none
|reference, overload|T, deleted|A|yes|none
|reference, overload|A, deleted|T, A or B|refused|-

If the call is made in a method of an object of another tenant, both tenants own what sandboxed code creates, also with
`new`: the owner takes the provenance of the new object, which has the sandbox of the creating code and those of the
provenance frames on the stack. A tenant whose function calls the reference has no frame, and does not own the object.

The code of a Program that compiled a closure which runs in another Program (qore#7202) is entered again when the
closure is called; a reference records only the Program that ran.

The capture applies the scope to every creation while it is active, so a scope covers only the creation of the returned
object, never code that can run Qore code (a callback, a constructor of a user class, an acquire that waits for another
thread's code). A scope costs a thread-local read and a few stores on each side and the type of the innermost stack
location, and for a call through a reference whose creator's Program is not current the lock of that Program, up to
three times (the hold, the thread's data, the release): no allocation, and in a process without sandboxes the capture
returns before it reads the scope. The scopes are at the sites that return what they create: the
`startPoll*()` operations of
`Socket`, `HTTPClient` (with the `EventNotifier` that the operation waits on, which the operation returns as the
`socket` to poll: the client's connection signals its private data, `QoreEventNotifier`, and holds the object only to
keep the descriptor open, so it needs no right over it), `ReadOnlyFile` and the
accepted `Socket` of an accept (`socket_exec_accept()`, and `SocketPollOperationBase::getOutput()` and
`DelegatingPollOperation::getOutput()` around `SocketAcceptPollOperation::getOutput()`, for an accept operation or a
chain of delegating operations, nested to any depth, whose native inner operations lead to one:
`qore_poll_output_creator_for_caller()` follows the chain by the exact type of each level, a vtable load and a
`type_info` comparison (both classes are `final`), as a flag in the public `SocketPollOperationBase` would change its
layout and so the module API; a delegating operation whose inner operation is implemented in Qore ends the chain, as
its `getOutput()` is a method call), `Dir::openFile()`/`openDir()`, `File::getTerminalAttributes()`, the `ParseOptions`,
`Program` (also `getSandboxManager()`),
`ProgramControl`, `Breakpoint` and `DebugProgram` getters, the iterators, futures and readers of `Regex`, `Channel`,
`Promise` and `InputStreamLineIterator`, `HostAttestation::capture()`, `SandboxManager::leaseNetworkFixture()`, the
columnar results of the SQL classes and `ColumnarResult`, `HTTPClient::getHttpConfig()` (its trust store), and
`Socket::getServerAlias()` (the socket compares objects with its alias, but holds no reference to it, and returns it
once; see below). A result
set that a driver returns (`Datasource::getSQLStatementObjectForResultSet()`) is created for the caller of the method of
the current object (`runtime_get_stack_object()`), the datasource, pool or statement whose operation the driver runs.

A new object can share changeable state with an existing one, usually the receiver, whose owner can then still change
the state of the new object. Each scoped definition has a decision about this in the inventory (its `state` line):

- `shared-source`: the new object takes the provenance and the owner of the source object if a sandbox governs that one,
  whoever calls the method, and otherwise is the calling code's (`qore_object_private::setSharedStateProvenance()`,
  called after the creation in the scope; it copies as `setCopyProvenance()` does). The checks of a process-wide
  registration (qore#6948) read what an object recorded, so they decide for both objects alike. These are the alias of
  `Socket::getServerAlias()` and the reader of `InputStreamLineIterator::getStreamReader()`. The provenance decides only
  about ownership, registration and the policy that the object's methods run under, which is that of the source object:
  code that no sandbox governs uses, passes on and closes such an object as before.
- `shared-checked`: the shared state knows the objects that share it, and each change is checked against all of them, so
  the new object is the calling code's. The state of a `Promise` records the `Promise` and its `Future`; a mutation
  context records its datasources and pools; the Program of an `Expression` is that of the object.
- `shared-held`: the new object holds the object whose state it shares in a member, so a registration that reaches the
  new object reads the other one with it, judges its provenance and values, and registers both or neither; a later
  change through either is the change of a registered object, with the gaps that the rule of the poll operations has
  (qore#9968; see design/module-sandboxing-audit-guide.md). These are the poll operations of `Socket`, whose member
  `"sock"` is the socket (qore#9732), except for the two that are refused, and the new object is the calling code's.
- `shared-refused`: no registration accepts the object, as its class declares no value rule (statements, channel
  iterators, file operations, `ProgramControl` and `Breakpoint`), or as the rule refuses the C++ operation that it holds
  (the poll operations of `HTTPClient`, and those of `Socket::startPollHttp2ClientMultiplex()` and
  `Socket::startPollQuicConnect()`).
- `shared-plain`: the state holds no Qore values, so a change cannot store code or an object.
- `own`: the object shares nothing, or only what never changes.

With `Promise::getFuture()`, the registration of a `Future` follows its caller: the `Future` that code that no sandbox
governs gets from a tenant's `Promise` is accepted, and every later store is checked; the `Future` that a tenant gets
from the host's `Promise` is the tenant's, and its registration is refused (fails closed), as for an object that the
tenant creates with `new`.

An object that the receiver keeps and also hands out keeps the receiver's provenance, which the reference documentation
of the method notes: the remote certificate of `Socket::getRemoteCertificate()` (created where the handshake runs), the
accepted `Socket` of an `FtpPortAcceptPollOperation` (`FtpPortAcceptPollOperationPriv::handleAcceptComplete()`) and of
an `HttpAcceptPollOperationBase` (`HttpAcceptPollOperationPriv::handleAcceptComplete()` collects it
from its inner accept operation in a step of the operation and keeps it; `getOutput()` returns it as `"sock"`), the
output of a `PollPipeline` step (`qore_poll_pipeline_ops::extractOutputImpl()`; `PollPipeline::getOutput()`), and the
streams of `StreamPipe`.
Creations that a scope cannot cover yet are listed as pending: those of the binary modules, which cannot use the
library's internal scope (qore#9646), and those on the I/O controller thread or another thread that drives an operation
(the accepted `Socket` of a TLS accept) or that run Qore code while the object is created
(`AbstractDatasource::newDatasource()`/`newPool()`, `Program::deserialize()`, the reflection constructors and copies;
qore#9647).

examples/test/runner/test_caller_creation_sites.py scans include, lib and modules/*/src for every creation of an object
(`new QoreObject(`, also with a placement or nothrow `new`, `qore_new_caller_object(`, and a construction or copy
through a class) and follows the definitions that hand one out: each call of a helper, of a caller-scoped definition or
of any other listed definition that returns what it creates (directly, or in a variable or holder that it returns;
except a scoped or process one, and a builtin method, function or pseudo-method of a qpp file) counts as a creation of
its caller, matched by name, through an object only of a related class (an undeclared object, or another expression,
counts). It checks each definition against examples/test/runner/caller-creation-sites.txt, where it is listed by name
(no whole-file entries; `-` is the code of a file outside its definitions) as scoped, internal, internal-shared,
no-receiver (functions, static methods, pseudo-methods, constructors, the engine), other-thread, process, helper,
caller-scoped or pending, with its number of creations and, for a scoped one, the number of them outside a creation
scope (a scope covers the creations after it to the end of its block; each overload counts), and a `state` line for each
scoped one, which the check compares with the code (the call of `setSharedStateProvenance()`, and the value rule of the
class): a new creation, a new
caller of a definition that hands one out, or a creation of a scoped definition that leaves its scope, fails the check
until it is decided; a scoped definition must have a scope, no other definition may have one, a scope must cover a
creation, and neither a scope nor `qore_new_caller_object()` may have a null receiver. Tests:
examples/test/qore/security/caller-creation/ (a family test of each group of methods; the kept objects are checked with
inverted expectations; caller-creation-self-call.qtest has the methods that call a builtin method on their own object,
and the builtin variants beside an overload of a class of trusted code and of the tenant's;
caller-creation-references.qtest has every receiver, creator and caller of the references and closures);
caller-creation-shared-state.qtest has the objects that share state, with the registration checks;
caller-creation-compiled.qtest runs a program that creates and calls such references in each execution mode and compiled
with qcc.

## Whether an object itself was created under a sandbox (qore#9328)

`SandboxManager::isGovernedObject()` and its C++ counterpart `qore_object_is_sandbox_governed()`
(lib/QoreSandboxManager.cpp) read only what the object recorded when it was created or copied, in `qore_object_private`:
never its members, the objects that it refers to, or the Program of its class (that is `isFromSandboxedProgram()`), and
nothing of the calling code. It is true if `created_detached` is set (a detached call left the governing sandboxes out
of the provenance, or a copy that governed code made took its source's provenance), if `created_unmanaged_sandboxed` is
set, if a sandbox owns the object (`sandbox_owner`, also after a transfer to a Program), or if `sandbox_provenance`
records a manager (any of the four), `restricted` or `capturer_sandboxed`. A provenance that records only the origin
restrictions of code without a sandbox is not governed. Every record is immutable after the construction except the
owner, which is set at most once, so the query takes no lock.

`created_unmanaged_sandboxed` covers the one creation of sandboxed code that records no provenance: the code of a
Program sandboxed by its flag that no manager governs, such as a Program whose manager C++ code removed with
`QoreProgram::setSandboxManager(nullptr)` (the flag stays; `dbg_make_program_flag_only()` does this in the tests), or
host code that such code calls. The code of a Program that is being deleted does not get there: the destructors that its
teardown runs are still governed by its manager. `qore_capture_sandbox_provenance()` sets it, only on its path that
returns no context and only once a sandbox was ever seen in the process (the lookup's fast path is taken in the capture
itself, so a process without sandboxes pays nothing more), with `thread_stack_has_unmanaged_sandboxed_program()`, which
walks the Programs of the stack as `visit_thread_sandbox_stack()` does and stops at a module initialization barrier:
what a library module's initialization creates is the process's. `setCopyProvenance()` passes it on to a copy. The query
reveals one bit, for an object that the caller holds, so it has no domain. Tests:
examples/test/qore/classes/SandboxManager/is-governed-object.qtest.

## The immediate caller of library code (qore#7302)

The caller walk (`qore_get_caller_domain_restrictions()`, `qore_find_caller_program()`) answers for the nearest
non-module Program: it cannot tell module code that serves that Program from the Program's own code that the module
called back. `qore_get_immediate_caller()` (`SandboxManager::getImmediateCaller()`, `isImmediateCallerModule()`)
answers for the code of the nearest frame below the asking code whose Program is another one.

Rule: frames are the switches between the code of different Programs, innermost first: the program context helpers
of the thread (`ProgramThreadCountContextHelper`, each with its old Program) and the switches of
`QoreProgramContextHelper` made while a helper was current (`ThreadData::ProgramContextSave`), as in
`qore_find_caller_program()`. Calls within a Program are not frames, so the asking module's nested calls are not seen,
and the frames of the asking Program directly below it (a re-entry of `QoreProgramContextHelper`) are skipped: the
immediate caller is the first frame whose Program is not the asking code's (`td->current_pgm`, the code that calls
the builtin). A frame's number is the number of switches below it, counted to the start of the thread whatever stops
the walk, so it is stable while the frame is on the stack.

Each switch records the innermost provenance frame when it switched (`ProgramThreadCountContextHelper::old_provenance`,
written in `setOtherProgram()` only, and `ProgramContextSave::provenance`): the provenance frames newer than a frame's
entry and older than the next frame's entry were applied while that frame's code ran. A frame is tainted if one of them
is the context of a closure or call reference (`QoreSandboxContext::reference`) with origin restrictions or a sandbox
manager: code reached through it was chosen by restricted code; or the context of an object whose origin
restrictions include a domain that a host grant lends (`QORE_GRANT_LENT_DOMAINS`): an object runs its class's code, but
one whose creator lacked a lent domain was created outside any grant (the objects that a lent method creates for its
borrower are lent and lack none of them, and a sandbox manager alone does not taint, as the objects created for a
sandboxed borrower have one; the grant of a lent connection is unaffected, as `AbstractConnection` grants only when
`isLentToRestricted(DOM_NETWORK)`, which only parse-option and origin restrictions make true).
`QoreSandboxProvenanceHelper::apply()` does not apply the context of the innermost provenance frame again, unless that
frame was applied before the thread's latest Program switch (`ThreadData::latestSwitchProvenance()`): an object or
callback re-entered through other code after a switch (the object's method calls module code, also of its own
module, that calls the object's method again) is applied again, so that it counts for the frame of the code that calls
it again. A method of the object calling one of its methods (`td->current_obj` is the object; a function that the
method calls has none) is the object's own code and is not applied again, so self-calls cost what they did. The extra
tests run only when the context is the innermost one. A recorded frame that is not on the thread's chain of
provenance frames taints every frame from there (fail closed).

Code compiled in a restricted or sandboxed Program that runs in another Program without entering a Program context
(a hold of `ThreadData::foreign_code_entries`, qore#7202) taints the frame that it runs in: each entry records the
program context helper current when it was made and the number of active `QoreProgramContextHelper` switches
(`ThreadData::foreign_code_entry_switches`, pushed and removed with the entry), which identify the switch that entered
that frame; an entry whose switch is not on the stack taints every frame (fail closed). This holds also when the host
code that the foreign code calls has cleared `QoreRuntimePoState::code_pgm`. The cost is on the entry only.

The immediate caller is restricted if its Program's code is (`qore_immediate_caller_pgm_restricted()`: a library
module's code is trusted; any other Program, also a module loaded by its path, is restricted if
`qore_program_code_is_untrusted()`; a non-module Program while foreign code counts, `QoreRuntimePoState::code_pgm`, is
restricted and reported as the compiling Program), or if the asking code's frames or its own frame are tainted; the
tainted frame of its caller does not make it restricted (its code is still its own, as when restricted code calls it
directly). `trusted_frame` is the number of the outermost frame of the unbroken run of untainted trusted frames that
ends with an unrestricted immediate caller. The walk stops, and the caller is unknown, at the start of the thread, at
the innermost module initialization barrier (also a lifted one: the module whose initialization runs is visible, its
loader is not; a `QoreProgramContextHelper` switch made before the barrier while the barrier's context was current is
below it, `ModuleInitBarrier::pch_count`), at a `QoreCallerProgramScope` (likewise with its switch count), on a
`QoreProgramContextHelper` switch whose helper is not on the chain and on `std::bad_alloc`. The module name is
`qore_program_private::module_name`, set once with `module_name_set` when the module is first registered
(`QoreModuleManager::addModule()`: the name of the first registration, which a reinjected or private module keeps
when it is renamed and registered again); a module that is
not registered yet (in its initialization) has none, so `isImmediateCallerModule()` fails closed for it.

Cost: one store per Program switch (`old_provenance`); nothing per call within a Program. The walk runs only when
asked and allocates two vectors.

The lent connection's grant uses it: `HttpClientCreatorProof::grantNext()` records the frame of its immediate caller
(the connection's code; restricted or unknown callers record nothing), and `forClient()` takes a grant only if its
immediate caller (the code that creates the client) has a `trusted_frame` at or below the grant's frame, i.e. trusted
code that the granting code called itself creates the client. Restricted code that runs meanwhile, a client that it
creates (through library code too: the run ends at the restricted frame) and a call reference that it created take
nothing; the grant is not consumed by them and stays for the connection's own client. Tests:
examples/test/qore/security/immediate-caller.qtest and `testCallback()` in
examples/test/qore/functions/user-functional-domains/lent-client-creator-proof.qtest.

## Isolation domains (qore#6536)

A tenant is an isolation domain that trusted host code sets on a sandbox (`QoreSandboxManager::setIsolationDomain()`):
once, before the manager governs code (`setGoverns()`, under the same lock: a Program uses it, or a composite contains
it), so the checks read it without a lock. A manager that sandboxed code creates (also with a preset) or copies inherits
the domain of the sandbox that governs the creating code (`inheritIsolationDomain()`, in the constructor, `copy()`,
`createLockdown()` and `createWebSafe()`); in `copy()` it replaces the domain that the copy took from the original, also
with none when the creating code's sandbox has none, while a copy that trusted code makes keeps the original's domain.
A composite has no domain of its own: its members
are checked. `qore_caller_isolation_domain()` (`SandboxManager::getCallerIsolationDomain()`) is the domain of the
calling code's sandbox, or, in a trusted build that a tenant entered (whose barrier hides the tenant), the tenant's.

Invariant: in a trusted build that sandboxed code entered, code of a sandbox of another domain than the caller's never
runs. The check is at the one point where a sandbox becomes current on a thread in a build, `QoreSandboxBudgetStack::
enter()`/`enterInBuild()`/`enterBuildOwn()`: the entry of a Program (`ProgramThreadCountContextHelper::
enterSandboxBudgets()`), the provenance of an object or callback (`QoreSandboxProvenanceHelper`), and continuations
(`attach()`); it is made also for a call whose limits cannot be enforced (`lost_owner`), whose later entries are not
recorded. Parsing or committing code in a Program switches into it without entering its sandboxes, so
`ProgramRuntimeParseContextHelper` and `ProgramRuntimeParseCommitContextHelper` check its sandboxes against the
isolation (`qore_sandbox_check_program_isolation()`). The state of a Program is used without entering it, so every
instance method of `Program` and `ProgramControl` (`lib/QC_Program.qpp`, `lib/QC_ProgramControl.qpp`) makes the same
check first ("accessing a Program"), except `getProgramId()`; a Program whose own and creator sandboxes have no other
domain (the host's, a trusted module's, one of a sandbox without a domain) passes it. Isolation covers a tenant's
data as well as its code; the objects that tenants share on purpose are a separate rule (#6843).

Each build floor carries a `QoreSandboxIsolation`: the sandboxes of its caller (none for a build that the outer
build's own code entered), the sandboxes of the Program that created it, and the isolation of the outer build. An
entry must pass every level, so a nested build never widens what runs: a level allows a sandbox if it has no domain,
is one of the level's caller's sandboxes or of its domain, or is a sandbox of the level's creator; a level whose
caller has no domain allows everything. The build's own code is allowed by the level of its build (its creator's
sandboxes) and checked against every other level. A continuation captures the isolation of the innermost floor
(`QoreSandboxContext::isolation`), also when no sandbox governs the capturing code (a thread that a build starts:
`QoreInheritedSandbox::capture()`; a pool task; an async I/O operation: `capture_async_io_sandbox_context()`); a
context that only keeps an isolation is applied as a floor, not as the thread's sandbox context. `attach()` combines
the captured isolation with that of the floor that the thread is in, if any (`QoreSandboxIsolation::join()`): a
continuation that runs on the thread of a build (a pool's cancel callback, a native callback) keeps the isolation of
that build as well. The threads that run work for its submitter (pool workers and the pool's own thread, the async I/O
workers) are started with `QTF_NO_SANDBOX_INHERIT` and have no floor, so their work is governed by the submitter's
isolation only, and a shared worker that started in one tenant's build runs other work as before. If the floor cannot
be recorded, the continuation's stack is closed. Builds that trusted code entered have no isolation. A continuation's
floor can have no frames, so `QoreSandboxBudgetStack::empty()` counts the floors too.

A refused entry fails closed: it records nothing more until it is left (`refused_owner`), closes the stack (the stack
check at the entry of every function, method and closure, in each execution mode, raises `SANDBOX-ISOLATION-ERROR`),
sets the sandbox-limit cancellation bit (every cancellation point raises it), and the Program entry and the receiver's
provenance in `CodeEvaluationHelper` raise it at once. The fast paths that run IR without the stack check (the native
leaves, the inline IR closure and method calls) decline while the thread has a refused entry
(`qore_sandbox_isolation_refused()`, which reads a process-wide count first), so the regular call path raises it.

Not covered: builtin (trusted) code that runs on an object with another tenant's provenance, which is data that the
caller should not hold (see the tenant isolation issues, qore#6751); code that a build registers to run after it
returns (a signal handler, an at-exit callback), which runs without the build's context.

## A Program that module code created answers for its caller (qore#8703)

A `Program` that the code of a user module creates (`new Program`, or a child created from such a Program) does not
inherit `PO_IN_MODULE` (qore#7067), so the module's privileges do not follow it, but the module keeps it for all of its
callers: its objects, closures and destructors run for whoever uses them. `qore_program_private_base::module_created`
marks it, set while the Program is made, by `setCreatorChain()` or, for a child that `ProgramControl::createEvalProgram()` makes,
`addCreatorChain()` (the creator is a module Program, has the flag itself, or
runs with `PO_IN_MODULE`), before the Program is shared.

The lent-Program record (`QoreLentProgramInfoHelper`, qore#7678: `{target, borrower}` on `ThreadData::lent_program_info`)
is what makes the Program's code answer as the borrower for the external-information functions. `Program::callFunction()`
and the call references push it already; the other ways into the Program's code (a method or closure of an object it
created, a destructor, a returned value used later) do not go through them, so the record is pushed where the calls of
the code of such a Program switch to it, `ProgramThreadCountContextHelper::setOtherProgram()`, through `qore_push_lent_program_record()`
(the code `QoreLentProgramInfoHelper::init()` ran: the fast exit, the may-read check, the own-temp-directory check and the
borrower resolution, failing closed on `std::bad_alloc`). It is decided in the caller's context, before the switch, only
when `module_created` is set, a restriction has ever been seen in the process and the innermost record does not name the
target and the borrower that this call would record (`qore_push_lent_program_record(..., dedupe = true)`: the record that
`Program::callFunction()` made before the call entered the Program is that one; a caller that re-enters the Program from
inside such a call, for example the callback of another tenant that an event dispatcher of the Program runs, is another
borrower and gets a record of its own, so that its calls do not answer for the first caller: the temporary directory,
the exemption of code creation and the fetched-value checks of the first caller's Program); it is removed with the context (`EXIT_LENT_RECORD` in `finishExitWork()`, which the constructor's throw path runs
too). A call within a Program never reaches the switch, so the call and map paths read nothing new.

Limits:
- The other switches (`QoreProgramContextHelper`, the commit and parse helpers, `ProgramRuntimeParseContextHelper`) do not
  push the record, so the global variable initializers and the top-level code that a commit or `Program::run()` of such a
  Program runs would answer for the Program itself, as the host's code does. No restricted caller reaches them: a Program
  that module code creates while a restricted caller is on the stack takes the caller's restrictions (the code does not
  parse), and the code-creation check refuses module code that adds code to a Program it created earlier while a
  restricted caller is on the stack (`SANDBOX-ACCESS-ERROR`; `module-created-program-lent.qtest`:
  `restricted-reparse-refused`, with `unrestricted-reparse` as the control). Code that the module committed before, and
  the initializers of the module's own load, run for the host that loads or runs them.
- An innermost record that names the Program and the same borrower is kept as it is (the call that the Program API made
  already decided it); the record of a caller that is not restricted from external information is not pushed (the may-read
  check), so a stale record of an outer restricted caller still answers for code that such a caller runs inside the
  Program: it fails closed, as the records of the Program API do.
- A child that module code makes with `ProgramControl::createEvalProgram()` of a host Program is marked too
  (`addCreatorChain()`), and so is a child that host code makes from a module-created Program (its creator is the
  module's): both only add restrictions.
- The reported Program ID of the walk (`QoreSandboxContext::pgm_id`, `get_cancel_scope_pgm_id()`) is not the module
  Program's any more when a manager of a caller further out ends the walk: it is the caller's (see the sandbox rule
  below). `cancel_thread()` that the code of such a Program calls while it runs for a sandboxed caller is scoped to the
  threads that the caller's sandbox governs, not to those of the module Program; module code that cancels the threads of
  its own Program must call from its own code, outside such a call.

Known limit (C++ modules): the creator chain, and with it the mark, is set only by `setParent()` (a child Program, which
the `Program` class constructor makes with the creating Program as its parent) and by `program_set_independent_creator()`
(an independent Program that the `Program` class constructor makes). The public constructors `QoreProgram()` and
`QoreProgram(int64)` make an independent Program with no creator at all, so a Program that C++ code of a binary module
makes with them is never marked, whichever code is on the stack when it does: a binary module that keeps such a Program
for all of its callers still lets its code answer for the host, and its own manager still governs it alone. A Program
that module code makes through the `Program` class (`new Program` in a user module, or its constructor called from C++
while the code of a user module is on the stack) is marked as above. There is no call that marks a Program afterwards.

Test: `examples/test/qore/security/module-created-program-lent.qtest` (every execution mode and the IR tier).

### The own sandbox of such a Program adds to the caller's (qore#8703)

`visit_thread_sandbox_stack()` walks the Programs on the thread's stack from the innermost outwards and ends at a
Program with a non-additive SandboxManager of its own (`try_pgm()`), because that manager governs the code of the
Program alone. A `module_created` Program is the module's, kept for every caller; its manager is not the sandbox of the
caller that uses it, so it does not end the walk: it adds to the sandbox of the caller further out, whatever the caller
is (the stricter policy wins), and a call that the caller's own file or network policy refuses is refused when the
module-created Program's code makes it, whatever its own manager allows. The rule has no test of restriction: a caller
that is sandboxed but not restricted from external information, with a non-additive manager that trusts uncontrolled
APIs, is visited as well (the walk of the code that it calls does not stop at the module Program), where before only the
module Program's manager applied; a caller without a sandbox changes nothing. It is not a capability grant either: the
caller gets only what the manager allows, and the module Program's code is never allowed more than before. The walk of a
Program that the host created and that has a manager of its own is unchanged (its manager governs alone).
The rule covers the Programs that the framework recognizes as module-created (the known limit above: a Program that C++
code of a binary module creates for host code or with no Program on the stack is not, and its own manager still governs
alone).

Test: `examples/test/qore/security/module-created-program-policy.qtest` (method, closure and destructor, file and
network policy, every execution mode and the IR tier; the controls are an unrestricted caller, the restricted caller's
own direct call and the calls after the restricted ones; also a caller that is sandboxed with a trusting manager but not
restricted from external information).

