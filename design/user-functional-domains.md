# Functional-domain declarations on Qore code (qore#5803)

Functions and methods written in Qore declare the functional domains they provide, as builtin code does in qpp, and
a user module declares the domains its own code uses.  User documentation: `doxygen/lang/200_functions.dox.tmpl`
(`function_domains`) and `doxygen/lang/120_modules.dox.tmpl` (`user_module_declarations`, key `domains`).

## Syntax

```
public sub register(string name, code c) [dom=PROCESS_CONTROL] { ... }
string sub fetch(string url) [dom=NETWORK,FILESYSTEM;] { ... }
static setLogger(*LoggerInterface l) [dom=PROCESS_CONTROL] { ... }
int count() const [dom=PROCESS_CONTROL] { ... }
abstract reg(string name) [dom=PROCESS_CONTROL];
constructor(string s) [dom=PROCESS_CONTROL] : Base(s) { ... }
static Cls::m() [dom=PROCESS_CONTROL] { ... }                 # out-of-line
```

- The attribute list follows `)` and `const`, and precedes a base class constructor list and `returns`.
- `key=value,...` elements separated by `;`, optional trailing `;`.  Only key: `dom`.  Domain names are qpp's
  (`dmap` + `dnmap` in `lib/qpp.cpp`), case-insensitive, without `QDOM_`; the table is `source_domain_names` in
  `lib/QoreProgram.cpp` (`qore_get_source_domain()`, `qore_describe_source_domains()`), checked against `QDOM_ALL`
  by a `static_assert`.
- **Scanner token.**  `[` followed by `ws* dom ws* =` (not `==`, `=~`) is `TOK_ATTR_OPEN` (`lib/scanner.lpp`).  With
  plain `'['` the out-of-line form `Cls::m(args) [` conflicts with an index expression `Cls::m(x)[i]` (the
  out-of-line rules share the call prefix, see the note above `outofline_methoddef`); the token makes every form
  conflict-free (bison reports only the pre-existing r/r conflict).  Cost: `x[dom = y]` is no longer an index
  expression (release note); an unknown key `[foo=...]` is a plain syntax error.
- `method_qualifier` is a `CallableQualifier {mod, dom}` (`include/qore/intern/ParserSupport.h`); `sub_def` /
  `scoped_sub_def` take `callable_attrs_opt`.  Destructor, `copy`, `memberGate`, `methodGate`, `memberNotification`
  refuse a domain (`set_method_dom()`); closures have no attribute list (syntax error).
- tree-sitter: `callable_attributes` / `callable_attribute` nodes (`grammar.js`), highlighted in `highlights.scm`,
  shown in hover (`CSTSearcher::buildFunctionSignature()`), kept by `QoreCodeFormat` (`callableAttributes`), and
  documented by qdx with qpp's `@par Restrictions:` paragraph (`AstProcessor::addDomainRestrictions()`).

## Storage

`UserVariantBase::declared_domain` (set by the parser before the variant is added to its function, and by the AOT
reader); `getFunctionality()` of user variants returns `declared_domain | class domain`.
`QoreFunction::parseGetUniqueFunctionality()` computes the AND over the variants on each call: user variants added
while parsing (`addPendingVariant()`) never updated the cached `unique_functionality`, so it was always 0 for user
functions.

## Parse-time checks (direct references)

The existing `parseAddDomain()` sites use the variant's (or the function's unique) functionality: calls, static
calls, typed method calls, constructors (`new`, variable declarations, base class constructor lists), `\f()`.  Added:
`\Cls::m()`, typed `\obj.m()`, `\m()` / scoped self references (`check_call_reference_domain()` in
`lib/CallReferenceNode.cpp`); `\Cls::m()` now checks `parse_context.pgm`.  Messages name the denied domains and the
restricting option (`invalid_access()`, also for builtins).

## Run-time checks (indirect calls)

`qore_get_variant_denied_domains()` (`lib/Function.cpp`) is used by `runtimeFindVariant()`, `checkVariantDomain()` and
`runtimeGetCallVariants()`.  A user variant's **declared** domains are checked against the caller's restrictions, not
against `getParseOptions()` (the variant's own body options, which made a declaration meaningless at run time); the
rest (class domain, builtins) is checked as before.

- Caller = `CodeEvaluationHelper::caller_runtime_po` (taken before `init()` switches to the callee's Program;
  includes the restrictions module code inherits from a sandboxed caller).
- **Call references run with the permissions of their creator** (David, 2026-11-11): the value reference types
  (`FunctionCallReferenceNode`, `StaticMethodCallReferenceNode`, `MethodCallReferenceNode`, the run-time method
  references, and the static reference `get_call_reference()` returns) capture
  `runtime_get_effective_program_parse_options()` when created (`ResolvedCallReferenceNodeIntern::
  captureCreatorParseOptions()`); `execValue()` marks the call with `QoreCallReferenceCallHelper(rc, args,
  creator_po)`, a marker in the thread's `RuntimeConfig::Impl` (a plain load on every call; a `thread_local` cost a
  `__tls_get_addr` per call, as libqore is `dlopen()`ed and cannot use initial-exec TLS).  The first
  `CodeEvaluationHelper` set up takes the marker, before it evaluates arguments (`rc_take_call_reference_call()`):
  it is always cleared, so it never applies to a later call, and the creator's options apply only if the helper's
  argument list is the marked one; otherwise the call is checked against its caller, the stricter check.  A
  cross-Program call that evaluates the arguments first (`QoreCallProgramEntryHelper`) hides the marker while they
  are evaluated and re-targets it to the evaluated list (`QoreCallReferenceArgEvalHelper`).  In-place references
  (parse-tree `Local*`/`Deferred*` nodes) record nothing.
- Variants bound at parse time are not checked again (as builtins), except a module's own variants that declare a
  domain, which check the calling code when they are entered (qore#6337, below).
- **Module code may use the domains its module declares** (C2, David 2026-11-12: a header declaration means the
  module itself ensures safety for restricted callers): the restrictions that a declared domain is checked against
  do not include the domains that the module of the **calling code** declares in its header and that apply to it
  (`module_trusted_dom`, set when the declaration applies: library code).  The calling code's Program is taken with
  the caller's options before `init()` switches Programs (`runtime_take_call_caller_parse_options(code_pgm)`, one
  thread-data lookup for both, so the call path got cheaper: release callgrind on the call benchmark, ast -0.61%,
  ir -0.28% outside malloc) and kept in `CodeEvaluationHelper::caller_code_pgm`; the relief is computed only for a
  variant with declared domains (`qore_relieve_module_declared_domains()` in
  `qore_get_variant_denied_domains_intern()`).  A reference that module code creates while it runs with a sandboxed
  caller's restrictions (`runtime_get_module_call_program()` is its Program) is relieved too; one that the caller's
  code creates to module code is not, although the current Program can be the module's then.  The current Program
  at the check (already the callee's) and the stack location's Program do not tell the calling code; the first
  attempt used the former and let the caller's own `call_function()` of a tagged module function through.  Test:
  `user-functional-domains-modes.qtest`, with and without a `SandboxManager` (the module's own `call_function()`,
  untyped calls and references of its tagged code; the caller's closure run on a module thread stays refused; an
  untagged method using `thread_yield()` works for the restricted caller by every route).  Review fixes: the
  iterator helper of `foreach` (`AbstractIteratorHelper::getCheckVariant()`), the type-based lookups
  (`checkVariantDomain()`) and `runtimeGetCallVariants()` decide the calling code from the current Program, which is
  the calling code's there (no switch; `runtime_caller_code_program()`, qore#8634).  Reflection's own domain check (`QoreReflectionCaller::allowsDomain()`) relieves the caller's
  options for the module's own code when the module call override is the module's Program
  (`qore_relieve_running_module_code_declared_domains()`, qore#8643), as `create_object()` and the by-name `new` paths
  do (`qore_class_private::runtimeCheckInstantiateClassByName()`); the caller's options themselves are not relieved,
  as they also decide its access to other Programs.  This relieves `Class::newObject()`/`newObjectArgs()` and member
  reads (`StaticMethod::call()` of a builtin static method of a declared domain was relieved already).
  `QoreReflectionCallCheckHelper`, which the reflection calls install (the function path before its `allowsDomain()`
  check), replaces the thread's override with one of the caller's
  restrictions without a module Program, which dropped the relief for `Function::call()`/`callArgs()` of a builtin
  function and in the body of a builtin that checks again (`create_object()`); it keeps the module call override
  instead when the caller is the running module's code and the target is the module's own Program
  (`qore_reflection_call_keeps_module_override()`, qore#8656): that override applies the sandboxed caller's
  restrictions already.  A target in any other Program, and the caller's own code (also a `Function` of the caller's
  Program that module code calls), get the replacement override (fail closed); so does a module's `Function` that the
  module returns to its caller, when the caller calls it (unlike a call reference that the module creates, which keeps
  the relief).  A `Function` of the module's own Program that the caller gives to the module, which the module calls,
  is relieved, as `call_function()` with a name that the caller gives is: a module that calls what its caller names
  lets the caller reach the builtin code of its declared domains.  The module's own code that declares a
  domain is still refused
  for a restricted caller through reflection (`Function::call()`, `Class::newObject()`): it is checked against the
  code that calls the module when it is entered (qore#6337, `declared-domain-relief.qtest`).  The run-time domain check
  of a builtin constant that has a functional domain, such as `BuildHost` (`ConstantEntry::checkRuntimeDomain()` and
  `runtimeAllowsDomain()`), relieves the module's own code in the same way (qore#8712), so that a direct read is
  decided as the read with reflection is.  An AOT image binds variants at
  load time without a domain check (`qore_aot_resolve_variant_from_arg_type_signature()` falls back to
  `parseFindVariantNoDiagnostics()`); the image-level `FUNCTIONAL_DOMAIN` check governs there, so the current Program
  passed by `checkVariantDomain()` does not matter for it; the creator relief tests `::getProgram()`, the Program
  running the code, not the reference's `getProgram()` (the object's Program for a method reference: a module's
  `\o.m()` on an object of a caller subclass was refused).  Implicit base class constructors stay checked against
  the code running `new` (see below: no module code runs for a module subclass without its own constructor); an
  explicit base constructor list in the module is module code.  A module that hands out a generic dispatcher (`\call_function()`
  or a `call_object_method()` wrapper that it creates) lets its callers reach the builtin code of its declared domains
  through it, but not its own code that declares a domain (qore#6337, below).
- **The relief covers the builtin code of the declared domains** (qore#8523): for a sandboxed caller, module code runs
  with the caller's restrictions (the module call override), and a builtin function or method of a declared domain
  resolved at run time (`call_function()`, a call reference that the module code creates, a method call on an untyped
  value, `call_object_method()`) was refused although the same call resolved at parse time worked.
  `qore_get_variant_denied_domains_intern()` relieves the options that a builtin variant is checked against with the
  declared domains of the calling code's module when the call runs in that code's Program (`run_pgm`, the Program
  whose runtime parse options are checked: `pgm` of the run-time search and of the fixed-call check, the current
  Program of the type-based lookups); a call that entered another Program keeps that Program's restrictions, which the
  module's declaration does not lift.  The calling code is the code that makes the call (`caller_code_pgm` of the
  run-time search), also for a call through a call reference, whose `user_dom_code_pgm` is nullptr so that the domains
  declared on a user variant are checked against the reference's creator: the options of the code making the call are
  what a builtin variant is checked against.  Code that the caller gives to the module (a call reference to
  a builtin function, a closure, a method reference) runs as the caller's code: a builtin function reference and a
  closure enter the caller's Program, and a builtin method reference is checked against its creator's options
  (`qore_get_entered_builtin_method_denied_domains()`), so the module's calls of them stay refused; a dispatcher that
  the module offers (`call_object_method()` with a method name and an object from the caller) uses the module's
  domains for its caller, which the module's declaration decides.  The builtin code that serves a member access of a
  class without a Program (`qore_check_builtin_member_code_domain()`, qore#8026) is relieved the same way.  The
  direct-call fast paths of `QoreClass.cpp` (`qore_eval_direct_user_constructor()` and the builtin constructor without
  arguments) check without the relief and fall back to the general path, which applies it.  Tests:
  `user-functional-domains-modes.qtest` (builtin methods: a static method reference, an untyped `GetOpt::parse3()`
  call directly and with `call_object_method()`) and `module-cpp-api/uncontrolled-api/declared-domain-relief.qtest`
  (builtin functions with `call_function()` and a call reference, and the member accessors of `InfoFieldProbe`), with
  and without a sandbox, with source and AOT modules in every execution mode, and the module code that a restricted
  tenant's code calls while it runs in a Program of the host (qore#7202); the caller's own calls stay refused, also
  when the caller gives its code to the module to call, directly and on a thread of the module.
- **A method that asks for the domain only in some cases decides as the check of a builtin variant does**
  (qore#10133): `CancellationScope::cancel()` has no functional domain, as a scope of the caller's own thread needs
  none, and asks for `THREAD_CONTROL` itself for the scope of another thread.  It relieves the options with
  `qore_relieve_running_module_code_declared_domains()`, so the declaration of `THREAD_CONTROL` works for it as for
  `cancel_thread()`, also for a restricted caller and outside a trusted call; see "Cancellation scopes" in
  `design/cooperative-cancellation.md` for the visibility of the thread that it needs then
  and for the code that the request applies to.  Test: `cancellation-scope-module.qtest`.
- **The relief is for the module's own code only** (qore#8634): whether the code making a call is the module's own is
  decided where the options of that code are taken, `runtime_take_call_caller_parse_options()` and
  `runtime_get_call_caller_parse_options()`, before the call enters another Program or sets a module's override: for
  the Program of a module that declares domains, the Program of the code is returned only if
  `runtime_runs_library_own_code()` holds, decided as the library relief of uncontrolled APIs decides it (qore#7832),
  and nullptr otherwise, which relieves nothing (`qore_relieve_module_declared_domains()`) and fails closed.  The code
  is the module's own if the options in effect are those of a call of the module's code (an override set for its
  Program, `QoreRuntimePoState::override_pgm`) or, without an override, those of its Program running its code, and
  the foreign-code marker of qore#7202 (`QoreRuntimePoState::code_pgm`) is not set by a call that is not of the
  module's code.  Not relieved, then: code compiled in another Program that runs in the module's Program; the
  options of an override set for anything else, such as the check of a reflection call
  (`QoreReflectionCallCheckHelper`), which carries the restrictions of the code that makes it, also when that is the
  module's code, as in step 1; a thread without thread data.  A callback that C++ code makes on behalf of a module's
  Program (`QoreCallbackCallerHelper`) is decided with the options of that Program and relieved; the only such callbacks
  are those of `DebugProgram` objects, whose code runs with the restrictions of its own Program.  The module's code that
  foreign code calls is the module's own again: the call sets the module's override and keeps the marker
  (`qore_set_module_call_runtime_po_override()`).  Deciding before the call matters for a call that the module's code
  makes into another Program whose variant is found at run time: the options of the calling module's code are checked
  after the call has entered the callee's Program and set its override (`CodeEvaluationHelper::initImpl()`), so a test
  of the thread's state there would refuse the module's own call.  The decision costs one load for the Programs of
  modules that declare no domain.  The relief lifts only the domains that the decision read
  (`qore_program_private::getModuleTrustedDomainsForDecision()`), which the capture returns with the Program of the
  code (`QoreCallerCode`), never the domains of the Program when the options are checked (#8778): a call made while
  the Program declares none is not decided, and domains applied before its options are checked relieve nothing for
  it.  A module's own Program gets its domains while its header is parsed, before any code runs in it; a Program
  container that a library module is loaded into (`Program::loadApplyToUserModule()`) can already run code, so the
  relief fails closed there.  The other reliefs are decided the same way (#9013): the module's code that runs with
  its own override (`qore_relieve_running_module_code_declared_domains()`) is decided when the relief is made
  (`runtime_caller_code_program()`), and a builtin call reference that runs in the module's Program (#8553) is
  relieved with the decision on the code that created it, taken when it was created
  (`ResolvedCallReferenceNodeIntern::captureCreatorParseOptions()`, which records the decision as
  `QoreCallRefCreatorOptions::code` beside the creator's options): a reference that code of another Program running in
  the container created, or that the container's own code created before the module's domains were applied, is not
  relieved.  The creation takes one decision, and the creator's options of module code that runs with its own override
  are relieved with the same decision.  The call passes the reference's creator explicitly down the run-time variant
  search (`call_ref_creator`, as for #7832) to `qore_get_variant_denied_domains_intern()`, which relieves a builtin
  variant only by `call_ref_creator->code` and only if its Program is the Program that the call runs in; every other
  check passes no creator, so it gets no relief for one (fails closed).  The Program of the decision is only compared
  by address: the reference keeps the Program that its call runs in from before its creation was decided.  The fast
  call paths through a reference (`ResolvedCallReferenceNodeIntern::creatorContextIsCurrent()`) are taken only if the
  decision on the code running is the creator's when the creator's decision read domains; one that read none relieves
  nothing, so the predicate compares the options (`QoreCallRefCreatorOptions::operator==()`, which does not compare
  `code`, so that a call from code of another Program with the same options keeps the fast path) and compares the
  decision only then.  The decision is separate from the #9172 flag that the creation records
  (`creator_library`, `qore_creating_code_is_library_code()`: the creator is the Qore code of a library module in a
  frame of its own), which marks the frame of a call that library code makes through a reference that other code
  created.  Both are taken when the reference is created, and each governs only its own check: the relief of the
  domains follows the decision alone and the mark the flag alone, so where they disagree neither widens the other.  A
  reference that the module's own code created without a frame of its own (its top-level code) has the decision's
  relief but not the flag, so library code that calls it marks its frame; a reference that the code of another
  Program running in the container created in a frame of its own has the flag, which tests the frame and the Program
  and not the code, but no relief.  The fast-path predicate requires both to be those that the code running would
  record.  The rule is a
  second line behind #7202 for Qore code, which runs in the Program that compiled it (a class's methods in its
  source Program, closures and call references in their compiling Program), so that the code of another Program
  reaches the module's Program only with the marker, and the restrictions of that code are refused by #7202 in any
  case.  Tests: `ut_module_trust_relief_uses_decided_domains()` (`run_unit_tests()`; domains applied between the
  decision and the relief by the DEBUG hook `qore_dbg_after_caller_code_decision`, for both captures (the take and the
  read of the caller's options), a variant fixed by the caller, a call of the function, an iterator method
  (`AbstractIteratorHelper::getCheckVariant()`), the builtin code serving a member access
  (`qore_check_builtin_member_code_domain()`), the variant found by argument types, the variants listed for a call, a
  callback made for the container, the domain declared on a user variant, a builtin method of a Qore class of another
  Program, a builtin call reference that runs in the container and a builtin constructor, each making exactly one
  decision in the container), `ut_builtin_call_ref_relief_uses_creator_decision()`,
  `ut_call_ref_fast_path_requires_creator_decision()` and `ut_running_module_relief_uses_decided_domains()`
  (`run_unit_tests()`; the two reliefs of #9013 and the fast-path predicate),
  `qore/security/call-ref-nested-arg-domain-check.qtest` (calls through references in the arguments of a call
  through a reference, in every execution mode: unrestricted, and for a sandboxed caller with builtin references that
  a module that declares the domain created, which keep their creator's relief with calls through other references in
  their arguments, while the caller's references in them are refused), `declared-domain-relief.qtest` (a sandboxed
  caller calls builtin references: the one that the module's own code created runs in the module's container and is
  relieved, and the one that the container created before the module's domains were applied to it is refused, in every
  execution mode; the one that a restricted tenant's imported class created runs in the tenant's own Program and stays
  refused by the tenant's restriction, a guard only: a reference that code of another Program running in the container
  created is checked by `run_unit_tests()`),
  `ut_module_trust_relieves_own_code_only()` (`run_unit_tests()`; the
  states, as both captures take them, the options taken before a call enters another Program,
  and three of the checks that take the calling code's Program from the current Program, `runtimeGetCallVariants()`,
  `checkVariantDomain()` and `qore_check_fixed_call_variant_domains()`, with `is_file()`; the fourth,
  `AbstractIteratorHelper::getCheckVariant()`, is tested with `FileLineIterator::next()` by the decided-domains test),
  and in
  `declared-domain-relief.qtest` the module code that uses the builtin code of the domain of a class that another
  module owns (a member read, an object created), for a restricted caller, sandboxed or not, with the source and AOT
  modules in every mode, and as a guard the code of a tenant's class that the host imports into the module's
  container (`Program::loadApplyToUserModule()`), which the module's code calls and which runs in its source Program
  with its restrictions.
  User variants that declare a domain are never cached, and the variant caches of other calls (the AOT method
  dispatch cache, the IR inline cache) are per call site, keyed with the options in effect before the relief.
- **Object creation by name is relieved like `new`** (qore#8643): `create_object()`, `create_object_args()`, every
  by-name or deferred `new` and reflection's `Class::newObject()`/`newObjectArgs()` check the class's domain in
  `qore_class_private::runtimeCheckInstantiateClassByName()` (and `QoreReflectionCaller::allowsDomain()`, which
  `allowsClassDomain()` calls first) against
  the current Program's runtime options, which are the sandboxed caller's in module code; the module's declared
  domains are lifted from them while the module call override is the module's Program
  (`qore_relieve_running_module_code_declared_domains()`, also used for the creator options of call references), so
  module code creates the objects of its own and of builtin classes of its declared domains as `new` does, also on
  the threads that it starts.  A module without the declaration, a module loaded by its path, and the caller's own
  creation stay refused, also through a reference to `create_object()` or `Class::newObject()` that the caller gives
  to the module, which runs in the caller's Program.  A reference to `create_object()` that the module creates and
  hands to its caller keeps the relief, as every reference that module code creates does: it creates any class of the
  declared domains whose name resolves in the module's Program, so a module should not hand one out.  A reflection
  call (`Function::call()`) of `create_object()` from module code is relieved too (qore#8656): a reflection call of
  the module's own Program keeps the override of the module call, so the module's own user code that it calls still
  runs with the sandboxed caller's restrictions; a reflection call into another Program keeps the caller's sandboxed
  state but not the module's options nor its relief (qore#8670).  A binary module must give `QoreClass` its
  namespace path in the full `::Ns::Class` form: the AOT image records a builtin parent by that path (qore#8648).
- **A declared restriction class does not lift the caller's from uncontrolled APIs** (qore#7832): the #8523 relief
  removes a module's declared `FILESYSTEM`/`NETWORK`/`EXTERNAL_PROCESS` from the options that its own builtin calls of
  those domains are checked against, but the restriction classes of an uncontrolled API
  (`qore_uncontrolled_api_implied_denied()`, `qore_builtin_member_uncontrolled_api_denied()`) are checked against the
  options before that relief: at the four sites in lib/Function.cpp that relieve at check time (the member check of
  the own Program and its caller re-check, the variant check and the entered builtin method, which the fixed-call
  check calls with the decision on the calling code from the caller's Program, a `QoreCallerCode` with the Program of
  the code and the domains that the decision read (#8634, #8778)), for an object created by name, whose class's
  domain is checked with the #8643 relief and whose restriction classes without it
  (`qore_class_private::runtimeCheckInstantiateClassByName()`), and for a call reference that the module's code
  creates, whose creator options are relieved when the reference is created (`qore_current_creator()` in
  lib/CallReferenceNode.cpp, with the decision on the creating code, #9013): the reference records
  both (`QoreCallRefCreatorOptions`: `po` with the relief, `class_po` without), the call passes the reference's
  `QoreCallRefCreatorOptions` down the run-time variant search (`call_ref_creator`) to the entered builtin method
  check, which reads `class_po` from it, and `creatorContextIsCurrent()` compares both, so that the call paths that
  apply nothing of the creator are not taken for a reference whose creator had a class that the relief removed.  A
  sandboxed caller's `PO_NO_EXTERNAL_PROCESS` still refuses an uncontrolled API that a module declaring
  `UNCONTROLLED_API,EXTERNAL_PROCESS` calls, directly or through a method or static method reference that its code
  creates and that the host calls later (also in another thread, or through the module's own code), as for a module
  that declares only `UNCONTROLLED_API` (uncontrolled-api-restriction-classes.qtest, `library-module-ext-decl-*`;
  uncontrolled-api-declared-class-refs.qtest with source and AOT modules in every mode).  Whether a declared class
  should lift it is open (qore#8624 part 2); until it is decided the check fails closed.
- **A module's own code that declares a domain is checked against the calling code when it is entered** (qore#6337,
  David's decision (a): domains are checked against the restricted code that started the call chain, so an
  undeclared function, method or constructor of the module does not reach its declared code for that code; threads
  keep the restriction; no opt-out).  The C2 relief above remains for builtin code and for the variant lookups; a
  user variant of a module's Program with `declared_domain` raises INVALID-FUNCTION-ACCESS at the top of
  `UserVariantBase::evalIntern()` (`checkCallerDomain()`) if `qore_caller_denied_user_domains()` gives any of its
  domains: the restricting options of the nearest Program on the stack that is not a module's (as
  `qore_caller_restricts_domain()`, #6257), and those of a sandboxed caller that the module code runs with.  Every
  mode reaches `evalIntern()` for such a variant because `isStaticallyFastCallEligible()` refuses it, which excludes
  it from the JIT and AOT fast-call, batch and summary paths and from IR interpreter inlining.  Exceptions and
  extensions:
  - the initialization of library module code is not a call by the code that loads it: the walk stops at the
    module initialization barrier (`QoreModuleInitSandboxBarrierHelper`, not under a lift), and the caller
    restrictions of a sandboxed caller are not taken there, so `init: registered` stays allowed
  - a thread that module code starts has only the module's Program on its stack: `QoreThreadRuntimeParseOptions`
    captures the calling code's restricting options (`caller_domain_restrictions`, also when the module has no
    override in effect: `currentRestrictsNothing()` is false then), and `QoreThreadRuntimeParseOptionsHelper`
    installs them as `ThreadData::thread_caller_restrictions` (not in `QoreRuntimePoState`, which every user call
    saves and restores) and restores the previous value, which the walk uses when it finds no Program that is not a
    module's.  `qore_caller_restricts_domain()` uses the same fallback, so the SqlUtil checks of #6257 hold on such
    threads too.  The capture stops at the module initialization barrier as the check does: a thread that the
    initialization of library module code starts is not started for the code that loads it (review finding: with the
    capture past the barrier, such a worker refused every caller if a restricted Program loaded the module first,
    and served restricted callers if an unrestricted one did); test case `init_thread`.  Work handed to an existing
    module thread (through a queue) is outside the call chain: it runs with the restrictions of the code that the
    thread was started for
  - a call reference that module code creates and the caller calls is refused the same way: the calling code is on
    the stack; `user-functional-domains-modes.qtest` cases `own`, `own_dyn`, `closure`, `ref_module*`, `own_cf`,
    `own_iter`, `own_ref_obj`, `own_thread` and `own_thread_ref` are refused for a restricted Program, with and
    without a `SandboxManager`, and allowed for one without the restriction
  - `sqlutil-caller-database.qtest`: a module that opens a table for the caller (`module-chain`) is now refused by
    the `[dom=DATABASE]` constructor variant when it is entered (INVALID-FUNCTION-ACCESS), before SqlUtil's own
    data-dependent check (PERMISSION-DENIED)
- **Deferred module initialization** (qore#6337 A, prof 2026-11-17 for David: the init exemption extends to deferred
  initialization, strictly qualified, no opt-out for user code).  A closure records `module_init` when it is created
  (`QoreClosureBase::createdByModuleInit()`): the innermost non-lift module initialization barrier names the library
  module's Program (`qore_module_init_set_program()`, called where `library_module` is set: source, separated and AOT
  modules), the closure's defining Program (the closure's own variant, not `::getProgram()`, which is the caller's for
  a closure created in a method of the caller's object) is that Program, and only library module code runs between
  the barrier and the code that creates it (`qore_module_init_runs_only_module_code()`).  `is_module_init_closure()`
  tests it; `call_module_init_closure()` (no arguments) runs it under a library module initialization barrier that
  names the closure's Program (so the closures that it creates qualify too) and raises MODULE-INIT-CLOSURE-ERROR for
  any other code, or when the code that calls it is not a library module's.  DataProviderActionCatalog::makeLazyCall()
  and ConnectionSchemeCache::registerPendingScheme() test a deferred initializer when it is registered and wrap a
  qualifying one in a closure of their own that calls call_module_init_closure(), which tests it again.
  INVALID-FUNCTION-ACCESS is a transient failure of a lazy registration.  Review findings fixed in the head:
  - a closure that restricted code got from the module while a deferred initialization called it back (a catalog
    change listener) qualified: the creation chain check
  - a module that restricted code loaded by its path counted as module code in the walks, so its callback could call a
    library module's declared code during the library module's initialization and get a qualifying closure: only
    library module Programs (`qore_program_is_library_module()`) are module code in `qore_get_caller_domain_restrictions()`
    and the creation chain check; a module that is not library code has its loader's restrictions and is calling code
  - restricted code could run any qualifying closure that it obtained: `call_module_init_closure()` requires a library
    module caller
  - third review: stopping the walk at a module that is not library code laundered the options of the Program that
    loaded it first (such a module is one Program shared by every Program that loads it): the walk adds the
    restrictions of the modules that are not library code and goes on to the nearest Program that is not a module's;
    `call_module_init_closure()` ends the process as out of memory (`ExceptionSink::outOfMemory()`, fail-closed)
    if it cannot record its own barrier
  - **state that restricted code creates keeps its creator's restrictions (qore#6520; decided rule, the third
    review's open design question):** under a module initialization barrier, code that runs only in library module
    Programs is not checked against the code that loaded the module, so state that restricted code put into a library
    registry before would run with the exemption when a later library initialization fires it.  The restrictions are
    recorded when such state is *created* (automatic and fail-closed: an opt-in registry API would leave every registry
    that does not call it exempt), with the creation provenance that the sandboxing already keeps
    (`QoreSandboxContext`, applied by `QoreSandboxProvenanceHelper` on every invocation path):
    - an object of a class of library module code (`qore_capture_sandbox_provenance(code_pgm)` in
      `qore_object_private`), a call reference to library module code (the run-time call reference classes call
      `qore_capture_call_reference_origin()` from `captureCreatorParseOptions()`) and a closure of library module code
      (the closure constructors) record `QoreSandboxContext::origin_restrictions`: the restrictions that a domain check
      would apply to the creating code (`qore_creation_origin_restrictions()`: a sandboxed caller's, the calling code's
      and those already recorded for the code that runs), nothing when they are empty (the common case, which costs
      the caller walk only) or when the code is not a library module's (code of a restricted Program is found by the
      walk itself);
    - while the code of such state runs (its provenance frame: the call reference and closure dispatch methods, the
      direct closure paths of the IR interpreter and the JIT, method calls and the destructor of the object),
      `qore_caller_denied_user_domains()`, `qore_caller_restricts_domain()` and the capture of a thread's caller
      restrictions add the recorded restrictions of the frames above the module initialization barrier
      (`qore_get_provenance_origin_restrictions()`), so a library initialization that fires it runs it for its creator;
    - `examples/test/runner/test_call_reference_provenance.py` requires the provenance helper in every dispatch
      method of the call reference and closure classes and in the direct closure paths (with the exemptions it names);
      `library-registry-origin.qtest`: a call reference, a closure, a method call and a destructor of library state
      that a restricted Program created and that the initialization of another library module runs are refused
      (INVALID-FUNCTION-ACCESS), and run for an unrestricted creator, in ast, ir and jit;
    - plain data that restricted code puts into a registry carries no provenance; code that the library runs with such
      data is the library's own and is checked as such
- qlib internal paths for restricted callers (qore#6337): `ProviderIndexUtil::loadIndexModule()` (the index lookups;
  `tryLoadModule()` keeps PROCESS_CONTROL), `DataProviderModuleLoader` (not public: `loadKnownFactories()` for DPQL,
  `tryLoad()`/`loadModule()` for the module's loads; `registerKnownFactories*()` keep their domain),
  `DataProviderActionCatalog::removeAppFileApi()` (the rollback of a file API registration), and SqlUtil
  `TableCache::getCached()`.  Review findings fixed: `ImplicitModuleTransaction::savepoint()`, `rollback()` and
  `commit()` act on the rollback closures of other loads and declare PROCESS_CONTROL (a rollback runs every closure,
  even if one raises an exception), and they refuse code that a sandbox governs (`DATA-PROVIDER-REGISTRATION-DENIED`,
  qore#9062); the scopes of `keepRegistrations()` (an object that ends the scope when it is released) declare no
  domain but only the `ConnectionProvider` module may open them (a scope reaches no closure added before it); the
  module's loads use `DataProviderModuleLoader::loadModule()`, which rolls back only its own failed load (a public
  `loadModule()` would load any module or path for restricted code); the table cache key is the description that a
  datasource gives, which a subclass chooses, so `TableCache::get()` declares PROCESS_CONTROL as `put()` does and
  `getCached()` gives code restricted from the domain only tables of its own datasource and does not cache what it
  resolves;
  `ProviderIndexUtil::writeDataProviderIndex*()` declare PROCESS_CONTROL as the index builder does, as restricted code
  could make the index name a module path of its choice (they declare PROCESS_CONTROL only, not FILESYSTEM, which the
  modules' headers do not declare; code restricted only by PO_NO_FILESYSTEM can still call them: follow-up). Test:
  `qlib-restricted-callers.qtest`.
- The thread's module definition context (`ThreadData::qmd`) applies only while its module's Program is parsed
  (`QoreModuleDefContext::getDefinitionProgram()`, `get_module_def_context()`): a Program that a module's `init`
  closure parses applied its own `module` block to the loading module (qore#5938: a nested `version` key raised
  "given multiple times", a nested `url` key asserted, and a nested `domains` key would have added domains to the
  loading module); test `nested-module-parse.qtest`.  A `%try-child-module` in such a Program is ignored (the
  thread's module context name is still set, as for the re-parse of an AOT module), where it used to add a child
  to the loading module.
- Implicit base class constructors are resolved at run time and checked against the code running `new`.
- No-domain fast path: `qore_get_variant_denied_domains()` returns at once for functionality 0.

IR/JIT/AOT: the IR analysis passes skip user variants before looking at functionality.  Variants with declared
domains are never put in a run-time dispatch cache (IR interpreter inline method cache:
`tryExecuteInterpreterInlineIRDotEvalMethod()`; AOT/JIT polymorphic dispatch cache in `JITRuntime.cpp`), so each
run-time resolution is checked; hits for other variants are unchanged.

## Overrides

`MethodFunctionBase::checkDomainOverrides()` (next to `checkConstOverrides()`): an override of a user method variant
with declared domains must declare all of them (`DOMAIN-METHOD-ERROR`); it may add domains.  Static methods do not
override.  Builtin base methods are not covered (their class domain is inherited by subclasses).

## Module opt-in (`domains` module key)

A module Program that is not library code inherits the loader's restriction options, so module code using a tagged
API (or a builtin of a domain) cannot be loaded by a restricted Program.  Since qore#6874 a library module inherits no
options from its loader (`design/module-parse-option-masks.md`), so it loads in a restricted Program whatever loads it
first, and the declaration no longer decides whether a restricted Program can load it; it still documents the domains
of the module's own code, relieves its `init`/`del` closures of the header's lockdown, lets its code use the declared
builtin domains for a sandboxed caller and for calls resolved at run time (C2, `module_trusted_dom`), and the public
members that hand such a capability to callers declare it (`[dom=...]`) or check the caller (qore#6954).
`module X { ...; domains = "PROCESS_CONTROL"; }` (`QoreModuleDefContext::setDomains()`):

- only restriction domains (not `INJECTION`, `DEBUGGER`, `IN_MODULE`);
- recorded always (`qore_program_private_base::module_own_dom`, written to the AOT `MODULE_DOMAINS` section);
- **applied only to library code**: a module whose file is under a process-wide module directory
  (`QoreModuleManager::isTrustedModulePath()`, the rule already used for sandbox provenance), read from the module
  load frame (`qore_module_load_is_trusted()`).  Applying removes the restrictions from the module Program's options
  and their `%ifdef PO_NO_*` defines; `QoreUserModuleDefContextHelper::close()` keeps them removed when it restores
  the pre-header options;
- the header's own lockdown (`MOD_HEADER_PO`, applied to the `init`/`del` closures) does not restrict the declared
  domains, unless they are inherited (`QoreUserModuleDefContextHelper::applyDomains()`);
- the header's own lockdown does not restrict the domains declared **on user code** either, whatever the module
  declares: an `init` closure that registers a factory (`DataProvider::registerFactory()`) is the common pattern, and
  modules outside qlib must keep loading.  The bits that `MOD_HEADER_PO` adds to the module's options are recorded
  (`qore_program_private_base::mod_header_dom`) and subtracted from the parse-time denial of user-declared domains
  (`qore_program_private::parseDeniedDomains()`); header closures are parse-initialized after the header with the
  options saved when they were parsed, so the record stays for the module's parse.  Inherited restrictions are not
  in it and still apply;
- each module declares its own (no propagation to its dependencies).

AOT: the loader reads `MODULE_DOMAINS` and, for a trusted qmod, removes the domains from the module Program and from
the inherited options before the `FUNCTIONAL_DOMAIN` check (`AOT-MODULE-RESTRICTED`).

## AOT format

v33 (v25 before the merge of develop, whose batch F used v25-v28; v29 on develop, renumbered in batch I after v29-v32): signature flag bit 4 (`0x0010`) + `i64` declared domains after the variant parse options
(`writeVariantSignature()`, `readAndSetupVariantSignature()`, `skipAOTVariantSignature()`); included in the variant
declaration digests.  `MODULE_DOMAINS` section (33).  AOT identity changes (generated from the format sources).

## qlib

37 static registration and setter APIs in DataProvider, AbstractDataProvider, DataProviderActionCatalog and
WebhookSupport declare `[dom=PROCESS_CONTROL]` (those with `isSandboxed()`/`checkNotSandboxed()`/`checkRegistration()`
refusals, `registerFactory()`, and the builder/scheme setters guarded in module init); the `isSandboxed()` refusals
stay (a sandbox does not imply `PO_NO_PROCESS_CONTROL`).  The 150 modules that call them declare
`domains = "PROCESS_CONTROL"`.
The base and concrete static `registerChild()` methods, the `deregisterChild()` methods beside those that register a
generator, and both catalog change listener mutations declare `PROCESS_CONTROL` (#5844). Static methods do not inherit
the base declaration. `registerLazyValue()` remains a module-initialization API: governed initializers build the value
eagerly. Read-only catalog lookups keep their existing domains.

### qlib module audit (PO_NO_LOCALE_CONTROL, PO_NO_UNCONTROLLED_APIS; qore#6954)

`QlibAllModulesLoad-1.qtest`, `-3.qtest`, and `-4.qtest` (one time-balanced third of the modules each) also restrict
`PO_NO_LOCALE_CONTROL` and `PO_NO_UNCONTROLLED_APIS` (and all parts fail on any unexpected load error other than an
absent optional binary module in `OptionalBinaryModules`):

- **`LOCALE_CONTROL`:** `RestSchemaValidator`, `OpenApi3`, and `Swagger` declare `domains = "LOCALE_CONTROL"` for `setTimeZoneLocaleImpl()` / `getTimeZoneLocaleImpl()` (`set_thread_tz()` / `get_thread_tz()`). `AbstractRestSchemaValidator::setTimeZoneLocale()` / `getTimeZoneLocale()` and the three concrete `private` overrides (`NullRestSchemaValidator`, `OpenApi3Schema`, `SwaggerSchema`) declare `[dom=LOCALE_CONTROL]` so callers restricted by `PO_NO_LOCALE_CONTROL` (including subclasses) are refused at parse time and run time (`LocaleControlDomain.qtest`).
- **`UNCONTROLLED_API`:**
  - `FilePoller` removed its `UNCONTROLLED_API` dependence by switching `FilePollerDataProviderBase::updateConnectionObjects()` from `SandboxManager::isGoverned()` to `SandboxManager::isSandboxed()`, which also refuses directory updates when a sandboxed caller enters through a policy barrier or system-policy capability (`FilePollerSymlinkConfinement.qtest`).
  - `QoreModelRegistry` and `DataProviderML` declare `domains = "PROCESS_CONTROL,UNCONTROLLED_API"` for `OnnxIoBinding::bindOutputsDevice()` / `bindOutputDevice()` (and `QoreModelRegistry`'s `private:internal` startup `createSystemPolicyCall()` helpers), and guard device output binding with `!SandboxManager::isUncontrolledApiAllowed() || SandboxManager::isLentToRestricted(DOM_UNCONTROLLED_API | UNCONTROLLED_API_RESTRICTION_DOMAINS)` so unsandboxed callers restricted by `PO_NO_UNCONTROLLED_APIS` or any `UNCONTROLLED_API_RESTRICTION_DOMAINS` class (including through lent objects) are also refused (`QoreModelRegistry.qtest`, `DataProviderMLProcessors.qtest`).

### qlib module audit (PO_NO_PROCESS_CONTROL, PO_NO_THREAD_CONTROL)

A module declares the domains its own code uses so that a Program restricted like a Qorus interface
(`PO_NO_PROCESS_CONTROL | PO_NO_THREAD_CONTROL`) can load it; before, such a Program could use these modules only if
a less restricted Program had loaded them first (a loaded module is not checked again: `QoreUserModule::addToProgramImpl()`).
A declaration must not turn the module's public API into a bypass, so for each module:

- **tag** (`[dom=...]`) the public functions and methods whose effect is the restricted capability itself:
  process-wide state (environment variables, registrations, process-wide limits and settings), exiting the process,
  signal handlers; a restricted caller is then refused at the API, at parse time or at run time;
- **declare without tagging** what the module does for its own work: threads it starts for its own operations
  (`background`, timers and tasks: the scheduling builtins are `MODULE_OWNED` and refuse a restricted caller's own
  code, and `background` in module code is checked against the module's options, see `222_sandboxing.dox.tmpl`),
  thread data it keeps, waits between retries or polls (`usleep()`, `sleep()`: these let a caller wait, as
  `Counter::waitForZero()` with a timeout already does; decided (David, 2026-11-12): modules that wait declare `PROCESS`;
  a module loaded from outside a process-wide module directory inherits the loader's restrictions (C1); since
  qore#6874 a library module inherits none, so the modules left undeclared below load in restricted Programs too,
  and only their members that declare a domain are refused to restricted callers;
- **guard** module code that would use a capability for its caller: QUnit exits the process for a usage error and
  installs its `SIGUSR1` handler only if no Program in the call stack restricts process control
  (`QUnit::Priv::callersMayControlProcess()`), as `ConnectionSchemeCache::deregisterScheme()` and
  `DataProviderRetryUtil::setTransportRetryDelayUnit()` already did;
- the scheduling wrappers `AsyncSocketIoController::submitTask()`, `addTimer()` and `cancelTimer()` are not tagged:
  module code arms its own timers for restricted callers (`ir/ModuleOwnedAsync.qtest`; WebSocketClient and
  DiscordWebSocketClient do), and for a sandboxed caller (a Qorus interface has a `SandboxManager`) the
  `MODULE_OWNED` checks of the builtins refuse the caller's own code and timers; a Program restricted only with
  parse options has no such composition, so its closures can run on module threads (C4: kept as designed and
  documented, David 2026-11-12: parse options restrict a Program's own code, a `SandboxManager` contains it);
- C3, accepted (David, 2026-11-12; documented in `222_sandboxing.dox.tmpl`): DataProvider declares `THREAD_CONTROL` for its own `background` threads, but its default
  `*Async()` methods and `DataProviderPipeline` run the caller's code (overrides, callbacks) on them; the same holds
  for overridable methods that other declared modules run on their threads (`HttpServerUtil`'s
  `StreamResponseProducer::run()`, the `eventLoop()` methods of the OpenAI and Anthropic stream providers,
  ConnectDataProvider's `streamLoop()`/`datagramLoop()`, `McpClient::handleServerRequest()`, and the callback that
  `NatsUtil::NatsClient::subscribe()` runs for each message on a thread of its own: `callbackLoop()`, started with
  `background` in module code), and a
  `SandboxManager` does not stop it, as `background` in module code is checked against the module's options;
- C5, kept as designed and documented (David, 2026-11-12): a module that module code loads at run time (`load_module()`, the on-demand factory and type
  loading of DataProvider) is loaded with the restrictions that the loading module's Program has, which a
  `domains` declaration relaxes, not with those of the restricted caller; the explicit "load everything" APIs
  (`ProviderIndexUtil::tryLoadModule()`, `DataProvider::registerKnownFactories*()`) declare `PROCESS`, but the root
  fix is in the core (add the caller's restrictions to a run-time module load made for it);
- WebSocketHandler requires HttpServerUtil, not HttpServer, and loads in restricted Programs: it declares
  `THREAD_CONTROL` for the heartbeat and idle timers that it arms with the `AsyncIoController` builtins for each
  frame of its HTTP/2 and HTTP/3 streams (#6836: without a controller wrapper per frame).  Undeclared, a restricted
  Program could not load it (the builtins are tagged `THREAD_CONTROL`), and with the wrapper, which is not tagged,
  a sandboxed Program restricted with `PO_NO_THREAD_CONTROL` that loaded it first left its Program without thread
  control, so the builtins' `MODULE_OWNED` check refused its own timers; a closure of the caller's own is still
  refused (`qlib/WebSocketHandler/WebSocketHandlerRestrictedTimers.qtest`).  As in C3, the module's timers call
  methods that a caller's subclass may override (the handler's log methods, the connection's close path), as its
  stream workers already call the caller's `gotMessage()`;
- Connect declares `THREAD_CONTROL` for the timers of the checks of the minimum send rate that it arms with the
  `AsyncIoController` builtins for the data of its own HTTP/2 and HTTP/3 server streams (qore#7280); the timers run
  module code only (the classes of the checks are in the module's private `ConnectPriv` namespace), and a sandboxed
  Program restricted from thread and process control that loads it first still sends its streams and has them
  bounded (`qlib/Connect/ConnectH2SendMinRateRestricted.qtest`);
- the core `AsyncIoController::setLogger()`, `setAutostop()` and `cancelByOwner()` act on the process-wide
  singleton but are only `dom=NETWORK` (`set_async_io_logger()` is `PROCESS`); the AsyncSocketIo wrappers
  `setLogger()` and `setAutostop()` declare `PROCESS`, and the builtins should too (follow-up);
- **leave undeclared** (refused to restricted loaders) a module that is not meant for them: QLS, QoreRepl,
  DebugUtil, DebugCmdLine, DebugProgramControl, VscDebugAdapter, the servers HttpServer, HttpServerAsyncIo and MllpUtil
  (its listener) with the handlers that require them (A2aServerHandler, GraphQLHandler, McpServerHandler,
  ServerSentEventHandler, DebugHandler, DebugMcpServer), UrlDownloader (its public `cancel()` cancels the thread running a download with `cancel_thread()`),
  and QoreMLUtils, whose searches reseed the process-wide random number generator with `srand()`.
  Since qore#6874 such a module, found by the module search, is parsed with its own options and loads in a restricted
  Program, so its members that reach a domain for the caller declare it (qore#8205): the language server's transport
  and file searches, the REPL's interactive loop and thread cancellation, the debugger's output capture, command
  files, sessions, program control and debug sessions, and the downloader's cancellation.  A member that reaches a
  domain only for some of its arguments or commands does so through a private member that declares the domain, so
  that the entry check refuses a restricted caller before anything is done and the other uses stay available: the
  debugger's session load reads its file this way (it loads nothing without a file), the creation of a debugged
  program reads its script from a file or standard input this way, before the program is created (a script given as
  text needs neither; a local debug session creates the program before it captures the process's output), the
  debugger gives the source of a program that it created from that text and reads the files of other programs, which
  the code that parses a program names, this way, for the commands of its clients and for the stops of its threads
  (so a debugger restricted from the file system gets no source of such a file, and the same refusal for a missing
  one; a trusted debugger reads them for its stops and sends the source to all its clients, which it trusts), the
  debug adapter looks for and reads the files of sources this way, and the
  REPL's `/cd` command changes the process's working directory this way and reports the refusal as the error of the
  command (a REPL that restricted code creates has its restrictions, which refuse the command first for a caller
  restricted from the file system).
  `examples/test/qore/security/LibraryMemberRefusal-*.qtest` calls each such member by every route.

The audit loads every qlib module, with its own header removed, in a Program restricted with each of the two
options, in a process of its own (so that no earlier load hides a use), and lists the uses in the module's own files.

The poller, WebSocket, SSE, Discord, parallel-dispatch and extraction modules use the same source for all
loaders. A copy loaded outside the module path under a thread restriction is refused at parse time if it uses
`background`. Supplying a start callback at construction does not affect that parse.

## Program state: EMBEDDED_LOGIC (qore#9125)

Code restricted with `PO_NO_EMBEDDED_LOGIC` may not use the code, data or settings of another Program, also when it
holds a Program, Expression or debugger object that other code gave it.  The builtin APIs that reach them carry
`QDOM_EMBEDDED_LOGIC`, so the existing parse-time and run-time domain checks (direct calls, untyped calls,
`call_object_method()`, call and method references, AOT rebinding) refuse them; there is no receiver check.

- qpp class property `method_dom=<domains>` gives every method of the class those domains, unless the method declares
  `[dom_exempt=<domains>: <reason>]`.  qpp rejects an exemption without a reason, without `method_dom` on the class,
  or naming a domain that is not in `method_dom`; a `method_dom` without a domain is an error.  The added domain is
  documented by qpp's `@par Restrictions:` paragraph as a `dom` is.  `Program` and `Expression` use it (exempt: the
  informational methods of Program, its static methods about the current Program, `copy()`, the destructor and
  `Expression::eval()`, which runs the expression for its creator as a call reference does).
- `ProgramControl`, `DebugProgram` and `Breakpoint` have `EMBEDDED_LOGIC` in their class `dom`.
- The reflection `forName(Program, ...)`, `findAllRegex(Program, ...)` and `PluginRegistry::get(Program, ...)` variants
  and `load_user_module_with_program()` are tagged.
- `QoreReflectionCaller::checkProgramAccess()`: after the own-Program and created-by exemptions, a caller with
  `PO_NO_EMBEDDED_LOGIC` is not privileged for another Program except for `Access::Structural` and module Programs;
  library code reflecting into its own caller keeps its relief.
- Module code: a typed call of a tagged method in module code is checked against the module's own options, and a
  run-time-resolved one against the caller's only for sandboxed callers; so a public module function that calls a
  tagged method on a Program that its caller gives would proxy the domain.  Such a function declares
  `[dom=EMBEDDED_LOGIC]` (`WebUtil::StaticTextTemplateBase::add()`, `QoreRepl::constructor()`, whose `program` option
  is such a Program).  A call of a builtin by its written name in module code whose variant is found at run time (on
  an optional, untyped, container-element or cast receiver, or with an argument of an unknown type) is checked as one
  whose variant is fixed at parse time (see "Written Calls of Module Code" below).  A call by a name given as a value,
  through reflection or through a call reference is checked against a sandboxed caller's restrictions less the domains
  that the module declares, so a module that makes such calls for Programs that it creates itself declares
  `EMBEDDED_LOGIC` in its `domains` key, with a comment naming those Programs (`ConnectionProvider`,
  `WebUtil`, `DatasourceProvider`, `DataProvider`, `QUnit`, `QLS`, `QoreRepl`, `Schema`, `DebugMcpServer`).  The
  declaration authorizes the domain only for those Programs: the proxy check below is independent of it, so a
  declaring module cannot be a conduit for a Program that a caller gives.
- qpp class property `delete_dom=<domains>` (Program, Expression, ProgramControl, DebugProgram, Breakpoint):
  `qore_class_set_delete_domain()` sets `qore_class_private::delete_domain`, which subclasses inherit
  (`inherit_builtin_member_gates()`, also on AOT class commit); `qore_operator_delete_object()` and
  `qore_check_object_delete()` (container deletion, take-over) refuse the deletion with `INVALID-FUNCTION-ACCESS` when
  `runtime_get_parse_options()` denies one, after the shared-object and sandbox-owner rules.  Releasing the last
  reference is not a deletion.
- `examples/test/runner/test_program_state_domains.py` enforces it: `method_dom`/class `dom` on the five classes;
  the exempt list (`EXEMPT`, with reasons) equals the `dom_exempt` methods both ways; every qpp function or method
  of `lib/` and `modules/*/src` that takes or returns a Program, ProgramControl or Expression, or is a method of a
  class whose private data is a `QoreProgram`, has the domain or is in `SWEEP_ALLOWED`; no public function or method
  of a Qore module calls a tagged method (or `new Expression`) on a parameter of those types or an untyped one, also
  or on what another non-scalar parameter leads to (an element `p{k}`/`p[i]`, a member `p.x`, a method's value
  `p.get()`), directly or through a local (typed with a state type, `auto` or untyped), through calls of other
  definitions of the same file, or stored in a member on which its class calls a tagged method, unless it declares the
  domain or inherits a debugger class, whatever domains its module declares (`PROXY_ALLOWED` lists reviewed sites;
  empty).  A method of a class that is not public counts when a public class of its module inherits it (also
  `private`, through any number of classes, but not through a `private:internal` base class), with the exemptions of
  that public class.  Unlike rule 6, it does not count a class that is not public and is reached only through an
  object that a public definition returns: the only such classes with sites today, `QoreRepl`'s
  `ReplEventDispatcher`, `ReplEventDelivery` and `ReflectionCompletionProvider` (21 sites if every class counted), are
  created by `QoreRepl`, whose constructors declare the domain, and kept in its private members, in a private
  registry or in a local engine of a private method, so a caller restricted from the domain does not get them.  It
  does not follow values through other files, closures, globals, or containers built in the function and
  read back.  A module whose code calls a tagged method on a variable, parameter or member of a state type, or creates
  an Expression, declares the domain (`MODULE_DOMAIN_ALLOWED`: `DebugProgramControl`, a debugger of the Programs that
  the host registers with it, and `LineCoverage`, a debugger whose `create_recorder()`, which creates one for its
  caller, declares the domains of a debugger under rule 6 below).  No public function or method of a Qore module gives
  its caller an object of a class of the domain that the module creates (rule 6: returned, also inside a value or as
  the value of a call of another definition of the same file of any visibility, in a member that a subclass can see,
  passed to a method that a subclass can override or to a callable that the caller gives, or assigned to a reference
  parameter), unless the definition or the class's constructors declare the domain or the definition is a method of a
  class of the domain (a definition that gives the value of one of those counts, as a caller's missing
  `PO_ALLOW_DEBUGGER` is not checked through module code and the class domain of an object that the module creates is
  checked against the module; `DOMAIN_OBJECT_ALLOWED`: empty).  The methods and members of every class count, public
  or not: a caller reaches those of a class that is not public through a public class that inherits it and through an
  object of the class that a public definition returns.  A call's value that is only the receiver of a call, member
  access or index does not count.  A call counts every method that it can reach, as Qore 3.0 resolves it in modules
  parsed with bare references (`%new-style`, as all of them are), searching a class and its base classes depth first,
  in the order of declaration, and skipping a base class's `private:internal` methods: `Class::name()` in a method of
  a class related to `Class` (`Class`, a base class or a subclass of it) is the caller's own `private:internal` static
  method (or, in a non-static method, its own `private:internal` non-static method if it also has a static one), and
  otherwise the static methods, then, only in a non-static method of a related class, the non-static ones, and with
  no such method the function (also when the qualifier is a namespace); a bare `name()` in a non-static method is the
  non-static methods (the class's own first), then the static ones, in a static method the static ones, and then
  the function; the caller's own `private:internal` static method beats only the inherited non-static methods, not
  the class's own.  A root-qualified `::name()` is the function and `::NS::Class::name()` is `NS::Class::name()`,
  also right after a colon (`{"a":::f()}`).  A bare call of a non-static method also reaches the overrides in the
  subclasses at any depth (it is dispatched on the object), not `private:internal` ones, also when the class declares
  it `abstract` (an abstract method has no body, so the scan counts the overrides whenever the class and its base
  classes define no method of the name); but none when the class has an own `private:internal` non-static method of
  the name, as Qore then calls the class's own (or an inherited) method without dispatch, also for another variant of
  the name (`h(1)` beside the own `private:internal h()`).  `self.name()` and `$.name()` count as a bare `name()`.
  The variants of a method are merged over the hierarchy: a method of a class searched first hides one of a base class
  only with the same parameter types; the arguments of a call are not matched, so every variant that a call can reach
  counts.  It does not see the methods of classes in other files (a qualified call of such a class also counts the
  function of the name), and it does not follow values through other files, closures, globals, containers read back
  (also a local container that the definition returns), parameters passed on to other definitions, calls through an
  object or a call reference, `call_function()` with a function name, or `create_object()` with a class name that is
  not a literal.

## Performance

Release callgrind, `calls.q` (20000 iterations of direct, typed and untyped method, static, call reference, method
reference and `call_function()` calls, plus `map` with a call), develop c160ce9369 vs this branch, min of 3/5
alternating runs:

| mode | develop | branch | delta |
|---|---|---|---|
| ast | 2,425,272,617 | 2,426,583,019 | +0.054% |
| ir | 2,234,907,734 | 2,217,315,791 | -0.79% |

The AST delta is `__strcmp_avx2` (+1.27M at identical call counts and callers: string/code layout); the changed code
nets ~0 (`CodeEvaluationHelper` marker +2.1M, `execValue()` +0.76M, `findVariant()` +0.5M against
`runtimeFindVariant()` -1.8M, `getParseOptions()` -1.6M).

## Review findings (independent review, 2026-11-11)

Fixed: marker leak to later calls (take always clears; argument evaluation hides it), `get_call_reference()` static
reference without creator, creator capture now uses the effective options, the per-call TLS cost.  Open decisions at the
time of review included run-time-resolved calls of a trusted module's own declared code for a sandboxed caller (refused: sandbox restrictions are composed into module code at run time).

## Written Calls of Module Code

Which variant a call uses is fixed at parse time when the types of the receiver and of the arguments are known, and
found at run time otherwise.  The fixed variant is checked against the options of the module's own Program at parse
time, and against a sandboxed caller's restrictions only for `QORE_CALL_DECIDED_DOMAINS`.  A missing declared type must
not change what module code may do, so a variant found at run time is checked in the same way if the module's code
writes the call (`qore_relieve_written_call()`, `lib/Function.cpp`).  All of this must hold, and a call that does not
prove it gets the full check:

- the variant is a builtin's: the domains declared on Qore code are always checked against the caller
- the calling code is module code that runs in its own Program (`QoreCallerCode::pgm`, decided before the call changes
  the thread's state)
- the frame of the called code took the location of a call expression (`QoreCallerCode::written`, set from
  `take_runtime_call_location()`).  The AST nodes (`QoreRcCallSiteHelper`), the IR interpreter and native code set it
  for the call that they make.  `call_function()`, `call_object_method()`, `create_object()`, the reflection module and
  their relatives take it for their own frame, so the code that they call for a name finds none
- the call is not one of a call reference: `rc_take_call_reference_call()` clears `written`, as the reference can be the
  caller's
- the call is not made by a call reference that a binary module implements (a function of another language): no Qore
  frame takes the location of the call of such a reference, so it is hidden while the reference runs
  (`NativeCallbackPolicyScope`, `lib/CallReferenceNode.cpp`); otherwise the first call that the foreign code makes, such
  as the construction of an object, would take it

Only the name must be the module's.  An untyped receiver that comes from a caller means that the caller chooses the
class, and so which builtin method of that name the module calls for it, without the caller's restrictions: a module
that does not want that declares the type of the receiver.

`QORE_CALL_DECIDED_DOMAINS` stay restricted in a written call.  A cached decision (the JIT dispatch cache, whose key has
the runtime parse options) is of one call site, and "written" is a property of the site; a refused call is not cached.
`examples/test/qore/misc/module-written-calls/` has a row for each form.
