# Reflection Caller-Privilege Model

Copyright (C) 2026 Qore Technologies, s.r.o.

## Overview

The `reflection` module (`modules/reflection`) lets Qore code call functions and methods, construct objects, read and
write members, constants and global variables, and navigate namespaces, classes, functions and types — of its own
Program or of another Program it holds a reflection handle for. Every such operation must be checked against the
sandboxing restrictions of the **calling** code, not those of the reflection module, and must not let code reach
code or data it could not reach directly.

Before this work, reflection switched into the reflection object's Program before any check ran, so the caller's
restrictions were never seen; a pre-selected method/function variant skipped the functional-domain check entirely;
and navigation from a class a Program inherited could walk into the *declaring* Program's namespace tree and read or
overwrite its globals, constants, classes and functions. This document describes the model that closes those holes.

It builds on the cross-Program privilege model libqore already uses for `QoreProgram::callFunction()`
(`lib/Function.cpp`, the `defer_domain_po` path) and on the class-domain rule of `create_object()`
(`QoreClass::runtimeCheckDomain()`). See [module-sandboxing-audit-guide.md](module-sandboxing-audit-guide.md) for the
two sandbox mechanisms and [thread-sandbox-inheritance.md](thread-sandbox-inheritance.md) for the related thread
work.

## The model

Every reflection entry point that checks cross-Program access captures the caller first — a
`QoreReflectionCaller` (`qore/QoreReflection.h`), built **before** the Program-context switch — and then applies one
of the checks below.

### 1. Calls (functions, method variants, constructors, copy, destructor)

The functional domain of the code to run must be allowed by **both** the caller and the Program the reflection
object belongs to, by the same rule the parser applies to a builtin named in source code
(`qore_parse_options_allow_domain()`): the parse options must not restrict a domain they can restrict (e.g.
`FILESYSTEM`/`PO_NO_FILESYSTEM`), and must allow every domain that must be allowed explicitly (e.g.
`DEBUGGER`/`PO_ALLOW_DEBUGGER`).

- When the variant is already fixed (a `FunctionVariant`/`MethodVariant`/`ConstructorMethodVariant` handle, or a
  class for a constructor/copy/destructor), the check is made directly against the variant's or class's domain.  The
  variant of a method is also checked against the Program that owns its class
  (`QoreReflectionCaller::allowsClassDomain()`: the class's source Program, or the Program whose namespace a builtin
  class without one was added to), which runs its code as for a direct call: that Program need not be the reflection
  object's, as for the class of an object that has no Program (`Class::getClass()` of an object of a language bridge
  class).
- When the variant is selected at run time for the arguments (`Function::call`, `Method::call`, `newObject`, …), the
  domain check inside libqore's variant resolution must run against the caller + target rather than the module
  Program. `QoreReflectionCallCheckHelper` (and the `QoreExternalFunction::evalFunction()` overload that takes a
  `QoreReflectionCaller`) set the thread's runtime parse options to `QoreReflectionCaller::getCallRestrictionOverride()` for
  the duration of call checking: the target Program's options, with every domain the caller restricts also restricted and
  every explicitly-allowed domain the caller lacks removed. The reflection API enters the target Program before the
  call, so a method of a class that the target Program owns without a source Program (a builtin class added to its
  namespace at run time) makes no switch to that Program's options itself (`qore_get_method_pgm_context()` switches
  only into a Program other than the current one): for such a class, `QoreReflectionCallCheckHelper` (with the class)
  switches to the target Program's options when the caller runs in another Program, as a direct call of the method
  does; a call that enters the Program of the class's code switches to that Program's options itself. The body then
  runs under the target Program's own options (as a cross-Program `callFunction()` does), so a call the caller is
  allowed to make still executes with the target's privileges. Calls therefore also require Program access before
  dispatch, with the class-specific permission for imported public module classes described below.

- A call that runs code of another Program is decided as the same call made with a call method of the Program
  object (`Program::callFunction()` and the others, qore#8670):
  - the entry into the Program (`QoreExternalProgramContextHelper`, which every reflection entry that runs code makes)
    records the call as a lent Program call (`QoreLentProgramInfoHelper`, qore#7678) before it enters the Program,
    in the library, so that a reflection module built without a record of its own, and any other binary module that
    enters another Program with the helper, makes it; the record is decided in the caller's context, as
    `Program::callFunction()` decides it, so the code of the target answers the questions of external information for
    a restricted caller, also in its threads and timers (qore#7693);
  - the call is not lent only when the code of the target itself makes it: on a thread or in a timer that module code
    starts, no Program of the caller is on the stack, and the call Program context of the reflection object's method
    names the target (the object's Program), which is not code of the target; the call is then recorded with a
    borrower that is not known (fails closed), as the same call with `Program::callFunction()` is
    (`QoreLentProgramInfoHelper::init()`);
  - the override of `QoreReflectionCallCheckHelper` is set by `RuntimeParseOptionsOverrideHelper::setReflectionCall()`,
    which keeps the state of a sandboxed caller on the thread (`sandboxed`, `app_pgm_id`, `caller_restrictions` and
    their generation, `code_pgm`), so that the module code that the call runs inherits the caller's restrictions as
    in a direct call, and clears the module call state (`module_pgm`, `override_pgm`, `override_replace`), so that
    code that is not the calling module's gets neither the module's own options nor the relief of its declared
    domains; the restrictions of the caller are then kept without a module Program, which
    `QoreThreadRuntimeParseOptions::capture()` carries to a thread or timer as restrictions of the calling code
    (`caller_domain_restrictions`), as `RuntimeParseOptionsOverrideHelper::set()` takes caller restrictions only with
    a module Program.  A reflection call of the calling module's own Program keeps the module call override
    (qore#8656);
  - a reflection call of a sandboxed caller whose call state records an application (including `0` on a thread started
    by module code, `QoreThreadRuntimeParseOptions::captureForThread()`) marks the state
    (`QoreRuntimePoState::reflection_app`, qore#8682):
    - the module code and the builtins on module Programs that the call runs directly (a function, a static method, a
      constructor, a module-Program builtin) run for the caller's recorded application, as in a call with a call
      method of the Program object, whose override keeps the module Program;
    - so do the callbacks that the builtin code it runs directly registers (a timer), which are captured with the
      state;
    - explicit system-policy elevation (`qore_sandbox_policy_elevated()`, qore#7148) and
      `SandboxManager::callGoverned*()` calls by a trusted host still act for the host or governed Program, and the
      mark is then not set;
    - a module's own `callWithSystemPolicy()` below an un-elevated host or helper Program keeps the sandboxed caller's
      application;
    - module code that the call enters sets an override of its own;
  - that override records the caller's application (including `0` on a module-started thread) whatever restrictions
    the caller has (qore#8704):
    - with restrictions that the module does not have, it is recorded in the module Program of the state
      (`module_pgm`);
    - with a sandbox alone, which sets no module Program, it is recorded with the module whose code runs
      (`override_pgm`);
    - either is an application recorded for the module code that a call method or a variant reflection call enters in
      another Program, which `runtime_module_call_records_app()` tests for `runtime_get_module_call_app_id()`,
      `runtime_get_sandboxed_call_app_id()` and `runtime_get_sandboxed_module_call_app_id()`;
  - `runtime_get_module_caller_app()`, which tells the timer cancel restriction which application the calling module
    code runs for, still tests the module Program only: a timer is tagged with the application that
    `AsyncIoControllerPriv::callerAppId()` decides, which does use the recorded application, so a sandbox-only
    caller's module code cannot cancel a timer of another application either way;
  - `reflection_app` is only set when no trusted host elevates the call: `setReflectionCall()` asks
    `qore_caller_is_elevated_or_governed_host()` only when the state records an application, as a call that records
    none (the common call of an unsandboxed caller) has nothing for the host to withdraw.

This is stricter than a pure "caller only" rule (it also enforces the target Program's restrictions), which was
chosen (D1, David 2026-10-21) so that a call through reflection can never exceed either Program's restrictions while
nothing a trusted caller legitimately does is newly refused.

### 2. Reading or writing a class's members or constants

The class's functional domain is checked the same way (caller and target Program), via
`reflection_check_class_value_access()`. For a normal member, the object's own Program is also checked for navigation
access (below), because the value belongs to that object.

### 2a. Member access of sandboxed and restricted callers

The language's member access is split into a read/navigation side and a write/call/creation side (`qore#7938`):

- **Reads and navigation** (`QoreReflectionCaller::appliesMemberAccess()`, `appliesModuleExports()`): apply only to
  restricted code that a sandbox governs (resolved as `QoreSandboxManagerHelper::All`, so a policy barrier or a
  system-policy capability does not hide the sandbox, and excluding code governed only by a trusted sandbox that allows
  uncontrolled APIs, `qore#7737` — including a trusted sandbox with restricting parse options). Code restricted only by
  parse options without a sandbox is not refused read or navigation access; likewise, a library module loaded by
  sandboxed code passes its initialization when reflecting on module declarations.
- **Writes, calls and object/typed-hash creation** (`QoreReflectionCaller::appliesWriteMemberAccess()`,
  `appliesWriteModuleExports()`): keep the base condition — enforced for both restricted sandboxed code and any code
  whose runtime parse options restrict a functional domain (other than `QDOM_IN_MODULE`). This covers `setValue()` on
  static members, normal members and global variables, all method/variant/function calls, object construction/copy/
  destruction, and `TypedHash::doCast*()`. Functional domain checks (`allowsDomain()`, `allowsClassDomain()`,
  `getCallRestrictionOverride()`) and trusted-module state write restrictions (`MODULE-VARIABLE-READ-ONLY`) still apply
  to all restricted callers.

For callers subject to the applicable check, `QoreReflectionCaller::checkClassElementAccess()` /
`checkClassElementWriteAccess()`
allows a `private` element from the class context of the caller when the declaring class and that context are in one
hierarchy, either way (`qore_class_private::runtimeCheckPrivateClassAccess()`, as in the language, so a base class
reads a member that a subclass declares `private`, as `AbstractDataProvider::readGenericApiCallMember()` does),
and a `private:internal` element only from the declaring class itself.

The class context is the one of the code that called the reflection API. A builtin method runs with its own class
as the thread's class context, so `CodeContextHelperBase` records the class context it replaces as the caller's
(`runtime_get_caller_class()`), and `QoreReflectionCaller` captures it when it is constructed at the top of the entry
point.

Every value and call entry point checks the element it uses: `NormalMember`/`StaticMember` `getValue()`/`setValue()`,
`AbstractMember::getDefaultValue()` for a class member, `AbstractConstant::getValue()` for a class constant, every
method variant call (in `reflection_check_variant_call()`), and the method-level calls (`NormalMethod`,
`StaticMethod`, `ConstructorMethod`, `CopyMethod`, `DestructorMethod`, `PseudoMethod`, and `Class::newObject()`,
`newObjectArgs()` and `callConstructor()`), which select a variant for the arguments at run time and so require every
variant of the method to be accessible (`reflection_check_method_access()`). Declaration inspection is unchanged.

Other callers keep full access to every element through reflection, as debuggers (`DebugUtil`), serializers and
tests rely on (D2, David 2026-11-08). Capabilities therefore cannot rely on `private:internal` alone against trusted
code; see the storage rule in [module-sandboxing-audit-guide.md](module-sandboxing-audit-guide.md).

### 2b. The export boundary of user modules (#5692)

For the same callers as 2a (`QoreReflectionCaller::appliesMemberAccess()`), reflection on a user module Program
(`PO_IN_MODULE`) other than the caller's own, and not one the caller created, reaches only what the module exports:
`QoreReflectionCaller::appliesModuleExports()`. Without it, a sandboxed caller holding an object that module code
created got the module's namespace tree from `Class::getClass(obj).getNamespace()` and could call non-exported
functions, read non-exported constants and globals, and call the static methods of non-exported classes: the module
Program passed `checkProgramAccess()`, because a user module Program has no sandbox manager of its own (see
[Sandbox managers](#sandbox-managers)). The export list is the module's interface for every caller (qore#5664 relies
on it), so reflection must not widen it.

"Exported" is what an importing Program receives (`qore_ns_private::copyMergeCommittedNamespace()`): the declaration
is `public` or builtin, and every namespace from its own to the root is the root, builtin, `public`, or imported by the
module from another module (`QoreReflectionCaller::canSeeNamespace()` / `canSeeDeclaration()`). A declaration the
module imported keeps its `public` flag: it is that other module's export, which any caller may use. A class is
checked against its declaring Program and namespace (`QoreClass::getSourceProgram()`, shared by imported copies), so a
handle of a non-exported class bound to any Program is refused (`canSeeClass()`).

A class can outlive its declaring Program, which releases it (`qore_class_private::deleteClassData()`): the class then
records that this Program was that of a user module, and the Programs that created it (`released_in_module`,
`released_creators`). For sandboxed code the boundary applies to such a class as it did before the release, with the
same exemptions (the Program itself and its creators); for code that has only restrictive parse options the target
Program of the lookup decides (qore#9252).

|!Operation|!Non-exported declaration
|Lookup by name in a namespace (`Namespace::get*()`), by path (`*::forName()`, constructors) or by pattern (`*::findAllRegex()`)|Not found: the exception of a declaration that does not exist (`UNKNOWN-FUNCTION`, `UNKNOWN-CONSTANT`, ...)
|Listing (`Namespace::get*s()`, `getVariants()`)|Left out
|A user variant without `public` of a function that has public variants: listing (`Function::getVariants()`, `Namespace::getVariants()`), lookup by types (`getVariant*()`), call resolution (`Function::call()`)|Left out, not found (`VARIANT-MATCH-ERROR`), not selected (the call is resolved among the public variants, `RUNTIME-OVERLOAD-ERROR` if none matches; the error lists only the public variants)
|A handle created otherwise (by the module itself, or `Class::getClass(obj)` for a non-exported class): function and function-variant calls, global reads and writes, constant reads, typed hash casts|`REFLECTION-ACCESS-ERROR`
|Non-exported class: construction (`newObject*()`, `callConstructor()`, constructor methods and variants), static methods and variants, static members, class constants, member defaults|`REFLECTION-ACCESS-ERROR` (`reflection_check_class_export()`)
|Non-exported class: normal methods and members, copy and destructor with an object|Allowed (member access applies), as `obj.m()` is in the language

Function lookups by path and pattern need the namespace of the function: `QoreProgram::findFunction(path, pns)` and
`QoreProgram::findAllFunctionsRegexNs()` return it, like the hashdecl, enum, global and constant lookups already do.
The function check on a handle is in `QoreExternalFunction::evalFunction()` with a caller, which every reflection
function call uses.

A given variant can also be left by the fallback of CodeEvaluationHelper::init(): when its arguments do not match,
the call selects another variant for them; that search takes the call's variant filter (`QoreFunction::evalFunction(...,
variant_filter)`, `QRFV_EXPORTED_ONLY` from reflection when the boundary applies), and it keeps the arguments (it
discarded them, so the other variant ran without arguments, on develop too).

A call reference to a builtin method (`\\f.call()`) used to run with the object's Program as its Program context
(RunTimeResolvedMethodReferenceNode passed `obj->getProgram()`), so a reflection handle, which belongs to the Program
it describes, saw that Program as its caller and checked nothing, and any restricted Program could use a privileged
Program's builtin object (a parent's `File`) past the checks of a direct call.  The reference now records the Program
that created it (a weak reference) and runs as a direct call there; references to user methods are unchanged.
A reference to a method that the object's class inherits (`\\o.m()` with `m()` inherited, `\\m()` in a base class's
code for an object of a subclass) is resolved when it is called (RunTimeObjectMethodReferenceNode); it ran in the
Program that called it, so a restricted Program's reference to a privileged Program's object (a parent's `File`
subclass) ran with the caller's privileges, and a reference that a privileged Program handed out lost them.  It now
also records the Program that created it (a weak reference unless that is the object's Program, which the object
holds) and, called from another Program, runs there (`qore_class_private::evalMethod(..., pgm_ctx)`), as the direct
call `o.m()` at the creation site would; user methods run in the Program that defines their class either way, and a
sandbox still restricts every call that a sandboxed Program makes (sandbox provenance).

Typed hash initializers and member defaults (`TypedHash::doCast()`, `AbstractMember::getDefaultValue()`, also through
`Type::getType(value).getTypedHash()`) are decided on visibility, not on the handle's Program: allowed if the caller
could name the typed hash in the language (system, or declared in, imported into or inherited by the caller's Program;
`reflection_can_see_typed_hash()` looks it up in the caller's Program), and then run under the caller's restrictions
(QoreReflectionCallCheckHelper) and sandbox, as a cast by the caller does; refused otherwise.

Variants are exported one by one: a module function can have `public` and private variants, and an importer receives
only the public ones (the `QoreFunction` copy constructor). A check of the function (`hasPublic()`) is not enough, and
neither is a check of the variant after resolution: resolving among all variants can select a private variant where an
importer's call selects a public one (an exact `string` match over a `softint` conversion). So
`QoreFunction::runtimeFindVariant()` takes a variant filter (`QRFV_ONLY_USER`, the former `only_user` flag, and
`QRFV_EXPORTED_ONLY`), which skips the private user variants in the search and in the "no variant matching" error;
`evalFunction()` resolves with it when the boundary applies and no variant is given, and refuses a given private variant
(`canSeeVariant()`). The type-vector lookup `QoreExternalFunction::findVariant(type_vec, pgm, caller, xsink)` and the
module's listings (`append_variant_objects()`) use the same filter. A zero filter costs the runtime search nothing.

A function handle records the namespace it was found in (`QoreReflectionFunction::ns`), and its calls pass it to
`evalFunction(..., ns, caller, xsink)`, so a handed-out handle of a `public` function in a non-public namespace is
refused, as the function is invisible to an importer. A typed hash handle is checked against the hashdecl's own Program
and namespace (`reflection_can_see_typed_hash()`), as a class is: `Type::getTypedHash()` binds the handle to the type's
source Program, else to the caller's own, where the boundary would not apply. Its member default values
(`AbstractMember::getDefaultValue()`) are checked like its casts. Module code reflecting on its own Program, and callers to which 2a does not apply, are unchanged.
A `PO_NO_*` caller is refused by `checkProgramAccess()` when the module Program has fewer restrictions; when the module
Program inherited the caller's restrictions (the caller loaded it first), only this boundary refuses.

#### Library module code acts for its application (typed hash initializers)

Library module code evaluates typed hash initializers for the application Program that calls it (qore#7154):
DataProvider's `HashDataType::addField()` and `HashDataType(TypedHash)` read the member defaults of the typed hash
that a sandboxed Program passes to them, and a sandboxed Program could cast to its own typed hash itself.
`reflection_check_typed_hash_init()` allows it only if all of these hold:

- the caller has access to the handle's Program (`checkProgramAccess()`, as before);
- `QoreReflectionCaller::getModuleCallerProgram()` (`qore_reflection_get_module_application_program()` in
  `lib/thread.cpp`) returns an application Program, and it **is** the handle's Program: a handle of any other Program
  (another tenant's, the host's, one taken from the type of a value that the tenant passes) is decided by the rules
  that applied before, so a value or name that the tenant supplies cannot select another Program;
- that Program could name the typed hash (by identity: a typed hash with the same path in another Program is another
  typed hash; `TypedHashDecl::equal()` compares the original declaration).

`qore_reflection_get_module_application_program()` takes the application from the thread's call chain only and fails
closed (no Program, so the earlier rules decide, which refuse a sandboxed caller):

- the caller must be library module code (`qore_program_is_library_module()`); a module loaded by its path is
  calling code, as for the caller-domain walk, and so is one reached on the walk before the application;
- no module initialization barrier (`QoreModuleInitSandboxBarrierHelper`) may be active, and none may have failed to
  be recorded (`module_init_barrier_unrecorded`): the code that loads a module does not call its initialization;
- the walk does not cross the innermost module lifecycle barrier (init and del closures), and returns nothing if one
  could not be recorded (`module_lifecycle_unrecorded`);
- module code with no application Program on the chain (a thread that module code started) finds none.

The initializers then run under the restrictions and sandbox of the calling code, as before.  A handle of a Program
that reaches other code (the Program handed it out, and it was stored in a library module, for example) is used for
that Program only while module code runs for it: its initializers are then that Program's own code, run in it.  The
module initialization barrier covers what the lifecycle barrier does not, such as the static member initializers
of a module being loaded; `examples/test/qore/misc/reflection-typed-hash-module-caller.qtest` checks each rule.

### 3. Access is classified per operation

`QoreReflectionCaller::Access` distinguishes structural navigation (`Access::Structural`), read value access
(`Access::Value`), member-default and typed-hash initializer evaluation (`Access::MemberDefault`), and write/call/
creation access (`Access::Write`).
Cross-Program navigation and read access checks (`Access::Structural`, `Access::Value`) apply only to code that a
sandbox governs (including restricted code whose sandbox manager is masked or absent, failing closed; `qore#7938`);
unsandboxed code is not refused cross-Program navigation or read access, while functional domain checks still apply.
A value that a read returns can be an object, a closure or a call reference of the other Program, and its caller can
then use it directly in the language; that is intended.
Write, call and object creation checks (`Access::Write`) and initializer-evaluation checks (`Access::MemberDefault`,
for `AbstractMember::getDefaultValue()` and `TypedHash::doCast*()`) keep the base condition and apply to
parse-option-restricted code without a sandbox as well (preventing a less-privileged Program from writing values,
executing code, or running initializers through handles of a more privileged Program, even for public elements). When
checked, every operation first permits access from the target itself or from its creator chain (including independent
Programs). A child Program has its parent's chain; one that the code of another Program creates for a Program
(`ProgramControl::createEvalProgram()`, as a debugger does for the Program that it debugs) also has the chain of the
creating Program. Other callers must restrict no functional domain the target allows and must have no governing sandbox
manager other than the target's own (see [Sandbox managers](#sandbox-managers)). `PO_IN_MODULE` is an
execution-context marker, not a restricting capability.

|!Operation|!Explicitly-allowed domains|!Execution and values
|Structural navigation (`Structural`)|Not compared (enforced for sandbox-governed code only)|Only declarations and handles; no initializers or target state
|Value reads (`Value`)|Caller must allow every such domain the target allows, or return through an active module call chain (enforced for sandbox-governed code only)|Read-only access to target values; a returned object, closure or call reference can then be used directly (`NormalMember::getValue()` of a member with accessors also runs its getter)
|Writes, calls and object creation (`Write`)|Caller must allow every such domain the target allows, or return through an active module call chain (base condition: also enforced for PO-restricted callers without a sandbox)|Full write/call access; class calls also permit an exact imported public module class
|Member defaults and typed-hash casts (`MemberDefault`)|Full comparison except for trusted user-module code (base condition: also enforced for PO-restricted callers without a sandbox)|Evaluates the initializer in the target context

Thus code without injection or debugger capability can inspect a foreign Program's structure without acquiring its
capabilities. Obtaining a function, method, member or typed-hash handle does not authorize calling it, reading its
values, assigning its state or constructing values with its initializers. Denial raises `REFLECTION-ACCESS-ERROR`.
The existing domain checks still apply to classes and callable variants. Builtins require full access too: a builtin
`Program` constructor can create a child with the target's options, and `create_object()` can execute a target class's
constructor. A builtin's own domain therefore does not prove that it cannot exercise the target's privileges.
Normal methods, copy and destructor calls also check the object's own Program, including inherited methods.

#### Callbacks through modules

A module may reflect back into a Program already participating in its active call chain without duplicating that
Program's explicitly-allowed options. For example, `RestClientIo::copyWithUrl()` constructs an application-defined
subclass through reflection while the application is calling the library. The check starts at the captured module
caller, excludes context switches introduced by the reflection API, and walks outward through module contexts.
The first non-module Program may be the target, but the walk never crosses it. An intervening application Program
therefore cannot borrow a more privileged outer caller's authority. An unrelated target, including a Program
created by that outer caller, is not authorized by this rule.

Restricting domains, the sandbox-manager rule, callable domains, and the runtime restriction override remain in
force. This rule grants no general module exemption and does not expose inactive Programs to module callbacks.
The context walk checks cooperative cancellation every 100 entries.

#### Calls to imported public module classes

A module can also construct or call a public class exported by another user module when the first application
Program on the active call chain has imported that exact class. This preserves
`AbstractDataProviderFactory::create()` and `createWithTemplate()`: DataProvider's module Program need not have
the injection or debugger options of the module defining the provider class, and the provider module need not
be active on the stack. The application could already name and construct the imported class directly.

This permission is limited to class calls (`QoreReflectionCaller::checkClassCallAccess()`). The class must be
non-builtin and module-public, its source Program must be the reflection handle's target module Program, and
the application must resolve the class's path to the same class ID and source Program. A same-named unrelated
class does not qualify. The walk stops at the first application even if an outer application imported the class.
That application's restricting domains must also be compatible with the target. The captured caller's domain
checks, the sandbox-manager rule and runtime restriction override remain enforced. Normal methods, copy and
destruction still check the object's Program separately.

This does not grant access to globals, static members, constants, functions, private module classes or builtin
constructors, nor to an unrelated application Program merely because it contains the same imported class.

#### Modules act for their application

A user module's Program inherited the parse options of the Program that loads it first (since qore#6874, only a module
that is not library code does)
(`QoreModuleManager::loadSeparatedModule()`, and for an AOT module `qore_aot_module_init`), including explicitly-allowed
options such as `PO_ALLOW_INJECTION`, so whether one module had full access to another depended on load order. For example, a host
loads `DataProvider` before its core Program enables injection and a provider module afterwards, so
`AbstractDataProviderFactory::create()` was refused (#5556 follow-up). `qore_reflection_has_module_caller()` now also
grants access to a target user module when the first application Program on the module call chain restricts no domain
the target allows and allows every explicitly-allowed domain it allows: the modules act with that application's
privileges, which it could use itself. A non-module caller is compared with the target as before, so a Program without
injection cannot call into a module that has it. The application is the nearest one on the chain: a restricted
Program's closure called back by module code for a privileged Program is judged as the restricted Program. Module code
that runs for no application finds none and is judged strictly: a thread that module code started has no application
frame, and a module's init and del closures run behind a barrier (`QoreModuleLifecycleBarrierHelper`, for source
modules in `QoreModuleDefContext::init()` and `QoreUserModule::runDelCallback()`, for AOT modules around the compiled
`MODULE_INIT` function) that the walk does not cross.

#### Defaults and module compatibility

This implements option (a) in issue #5483: retain the trusted-module exception **only for member-default evaluation**.
`AbstractMember::getDefaultValue()` and `TypedHash::doCast*()` may evaluate arbitrary member-initializer expressions.
A non-module caller without the target's explicitly-allowed domains is refused before evaluation. A user module (`PO_IN_MODULE`, which user code cannot set)
can continue evaluating defaults handed to it by a Program using injection or debugging. Restricting domains and
the sandbox-manager rule are still checked. This preserves `DataProvider::HashDeclDataType` with both source and AOT
modules, whose module Programs need not inherit their loader's explicitly-allowed domains. The general module
exception for navigation and all value access has been removed; the default-specific exception is intentional.

A caller-restriction override alone is not used as permission to execute a foreign initializer: defaults can enter
user functions and nested Program contexts. Supporting that alternative would require proving the restrictions
survive every execution backend and nested call. `TypedHash::doCast*()` also evaluates missing-member initializers
and uses the same default-specific exception: DataProvider calls it when converting records. Other callers still
require full access before any initializer is evaluated.

#### Constants and other value APIs

Namespace and class constants retain full value-access checks. Source constants are initialized during parsing or
module initialization, but `ConstantEntry::getReferencedValue()` also resolves deferred AOT constant references and
walks containers. Constants may contain objects and call references, so returning them is not structural inspection,
even when no expression is evaluated on this particular read. `Constant::forName(pgm, ...)` must retain **pgm** in
its private reflection handle, rather than accidentally recording the lookup caller.

Global and static-member reads retrieve stored values; normal-member reads use `getReferencedMemberNoMethod()` and
do not invoke member gates. These remain value access: object/call-reference values can confer capabilities.
`AbstractVariant::getDefaultArgs()` returns stored default expressions/values, not just parameter types; because
copying a returned default expression evaluates it in the target context, it uses write access (`Access::Write`,
`reflection_check_program_write_access()`), which applies to parse-option-restricted callers without a sandbox too. Enum member values, in contrast, are already-fixed scalar declarations and use structural
access. `Type::getDefaultValue()` returns the type's intrinsic empty/zero default, not a hashdecl member initializer.
`TypedHashMember::getValue(h)` reads the caller-supplied hash, not Program state.

#### Conversions to a type are not checked (qore#9726)

`Type::acceptsValue()` converts the supplied value as an assignment does. A hash that is an element of a container is
converted to the container's hashdecl element type, and the members that it does not give are initialized
(`typed_hash_decl_private::newHashFromType()`), so the conversion can evaluate member initializers. A hash that is not
in a container is not converted to a hashdecl; it is refused.

The rule: code that is given a type, a data provider type, or a typed value or object of a hashdecl can have the
member initializers of the hashdecl run and can see their values. A check in the reflection API would not define a
boundary, because the language makes the same conversion without reflection (a store into a typed member of a host
object, an argument of a host method), and because a type can be kept and converted to later:

|!Operation|!Evaluates initializers|!Keeps the type for later conversions|!Check of the caller
|`Type::acceptsValue()`|Yes, of hashdecls in containers|Yes, if the result is a typed container|None
|`AbstractDataProviderType::acceptsValue()`|Yes, as the type implements it|Yes, in the data provider type|None for the type itself; `HashDeclDataType` converts the values given for the members, which can evaluate initializers of hashdecls in containers in them, and then uses `TypedHash::doCast()`, which checks
|`Type::getDefaultValue()`|No|Yes, if the result is a typed container|None
|`TypedHash::create()`|No|Yes, as the types of the members|None
|`Class::callConstructor()` with type arguments|Only as the constructor converts values|Yes, as the type arguments of the object|Access to the class, none for the type arguments
|`TypedHash::doCast*()`|Yes, of the hashdecl and of those that its members contain|Yes, as the types of the members|`MemberDefault` access to the hashdecl of the handle
|`AbstractMember::getDefaultValue()`|Yes, of the member|No|`MemberDefault` access

The policy in force where the conversion is made governs the initializers while they run (filesystem and network
policy, limits). This is the policy of the sandboxed code for its own conversions and for those of the host code that
it calls, but not in these cases:

|!Conversion|!Policy of the initializers
|Code and return value of a `createSystemPolicyCall()` capability (both variants)|The system policy
|Code and return value of a trusted callback called with `callWithSystemPolicy()`|The system policy; a callback with sandbox provenance keeps its policy
|Code and return value of a `createTrustedBuildCall()` capability|Those of the trusted build: no sandbox of the caller, and no charge to its memory limit; its wall time limit applies
|The initialization of a library module that sandboxed code causes to be loaded|No sandbox (module initialization barrier); the limits of the loading call count the work. A module that is not library code is initialized under the sandbox of the code that loads it
|A value of sandboxed code that the host's code converts later, with no sandbox on the stack|None; the value decides which members are missing

The arguments of these three elevated calls are evaluated and converted to the parameter types under the policy of the
caller, before the elevation (qore#9731; see "Arguments of an elevated call" in `design/sandbox-provenance.md`). Default
values of the parameters are fixed expressions of the callback and are elevated; a caller decides only if they run.

`callWithFilesystemRoot()`, `callGoverned()`, `callGovernedComposed()`, `callDetached()` and `bindCall()` convert the
arguments under the policy that they apply to the call, and a `createSystemThreadCall()` capability takes no arguments.

The restricting parse options of the calling Program do not govern the initializers, as an initializer runs with the
options of the Program that declares the hashdecl. Restrictions that must hold there need a SandboxManager.

`TypedHash::doCast*()` and `AbstractMember::getDefaultValue()` keep their checks: they are not conversions of the
language but evaluate the initializers of a declaration that the caller selects through reflection, so the rules for
access to that declaration and its Program apply. They protect the declaration; a host must not rely on them to keep the
value of an initializer confidential once it hands over a type, value or object of the hashdecl.

The user documentation is in `doxygen/lang/222_sandboxing.dox.tmpl` (`sandbox_hashdecl_initializers`);
`examples/test/qore/security/hashdecl-initializer-sandbox.qtest` checks the rule and which policy governs the
initializers.

Separately (**N1**), a class, typed hash or enum declared in one Program and inherited by or imported into another
keeps referring to the namespace where it was declared, which belongs to the declaring Program. `getNamespace()` on
such a symbol reached in Program P no longer returns the declaring Program's namespace: it returns the namespace with
the same path in **P's own** tree (`qore_program_find_namespace()`), or raises `UNKNOWN-NAMESPACE` if P has none. So
navigation never leaves the reflection object's own Program by following an inherited symbol's declaring namespace —
which was the namespace-navigation exposure.

### Sandbox managers

A `QoreSandboxManager` is not bound to code statically: the manager that governs filesystem and network access,
interrupts and thread limits is resolved for each operation by walking the call stack — the current Program, then the
calling Programs, then the sandbox inherited by the thread
([thread-sandbox-inheritance.md](thread-sandbox-inheritance.md)). The caller captures its governing manager in
`QoreReflectionCaller`, and `checkProgramAccess()` compares it with the target Program's own manager:

|!Target Program|!Caller without a governing manager|!Caller with a governing manager
|Has its own manager|Allowed (subject to the other checks)|Allowed only if it is the same manager
|User module Program (`PO_IN_MODULE`) without a manager|Allowed|Allowed: the module's code runs under the caller's manager
|Any other Program without a manager|Allowed|Refused

A user module Program never has a manager of its own: whichever Program loaded it, sandbox resolution walks out of
it to the code that calls it, so module code is governed by its caller's sandbox — reached through reflection exactly
as when the caller calls the module directly. A sandboxed application can therefore use a factory in one module
(`DataProvider`) that constructs a provider class of another (`CsvUtil`) through reflection; the provider's
filesystem and network access in its constructor and methods is still checked against the application's sandbox.
User code cannot set `PO_IN_MODULE`, so an application Program cannot claim this. An application Program without a
manager is not governed by a sandboxed caller's manager for its own state, so a sandboxed caller is refused.

### Sibling caveat

The "at least as privileged" rule lets **two sibling Programs with identical parse options and no sandbox manager**
reach each other through a reflection object one hands the other: each is as privileged as the other, neither has a
manager. This is deliberate and documented: such Programs can already call each other's code through handed-over call
references, so reflection grants nothing new. It matters only when one Program deliberately gives another a reflection
handle.

**Tenant isolation.** Consider a sandboxed interface Program that forbids reflection outright (`PO_NO_REFLECTION`
is part of `PO_LOCKDOWN`) and has its own `QoreSandboxManager`, so it is never "equally privileged and unmanaged"
with respect to another tenant or to the host, and it cannot use reflection at all. Module code that an interface
calls does use reflection on its behalf — a `DataProvider` factory constructing a provider class of another module —
under the [sandbox-manager rule](#sandbox-managers): the provider module's code runs under the interface's sandbox.

## Entry points

The following inventory covers every Qore-visible method declared in `modules/reflection/src/QC_*.qpp`; each name
includes all overloads. Inherited methods follow the row of the class that declares them. Constructors here create
reflection **handles**, not target instances; abstract constructors simply reject construction. Serialization hooks
encode declaration paths and resolve them in the deserializing Program, without executing target constructors.

- **Structural:** declaration metadata, type relations and handles. Existing metadata-only accessors on a supplied
  handle retain their behavior; namespace navigation and explicit foreign-Program lookup use `Structural` checks.
- **Value:** full access; class values also check class domains. An object member additionally checks its object's
  Program. No general user-module exception.
- **Default:** `MemberDefault` access, with the narrowly retained trusted-module exception described above.
- **Call:** Program access plus caller-and-target domain checks, including builtin functions, constructors and
  pseudo-methods. Public user-module classes additionally permit the exact imported-class check above.
  Normal/copy/destructor calls also check the object's Program.
- **Cast:** member-default access before constructing a typed hash or evaluating any missing-member initializer;
  the same trusted-module exception preserves DataProvider record conversion.
- **Input value:** operates on a supplied value, not foreign Program state.  A conversion to a type is that of an
  assignment and can evaluate the member initializers of the hashdecls in the type, without a check (see above).

|!Class (source file `QC_<Class>.qpp`)|!Entry points (all overloads)|!Class of operation
|AbstractClass|`constructor`, `getName`, `getLanguage`, `isEqual`, `getModifiers`, `getModifierList`, `isBuiltin`, `isUser`, `isAbstract`, `isInjected`, `isModulePublic`, `isPseudoClass`, `getId`, `getHash`, `hasMemberGate`, `hasMethodGate`, `hasMemberNotification`, `getDomain`, `getDomainStringList`, `getVariant`, `getVariantArgs`, `getMethod`, `getMethods`, `getVariants`, `getParentClasses`|Structural
|AbstractClassMember|`constructor`, `getModifiers`, `getModifierList`, `getAccessModifierString`, `isBuiltin`, `isUser`, `isStatic`, `isTransient`, `getClass`|Structural
|AbstractConstant|`constructor`, `getName`, `getModuleName`, `isEqual`, `getModifiers`, `getModifierList`, `isClassConstant`, `isBuiltin`, `isUser`, `getType`, `getSourceLocation`|Structural
|AbstractConstant|`getValue`|Value
|AbstractMember|`constructor`, `getName`, `isEqual`, `getType`, `getSourceLocation`|Structural
|AbstractMember|`getDefaultValue`|Default
|AbstractMethod|`constructor`, `isStatic`, `getMethodTypeName`, `getVariant`, `getVariantArgs`, `getVariants`, `getClass`|Structural
|AbstractMethodVariant|`constructor`, `isAbstract`, `isFinal`, `isConstMethod`, `getMethod`, `getClass`, `getAccessModifierString`|Structural
|AbstractReflectionFunction|`constructor`, `isEqual`, `getName`, `getModuleName`, `isBuiltin`, `isUser`, `isInjected`, `isMethod`, `isPseudoMethod`, `numVariants`, `getCodeFlags`, `getCodeFlagList`, `getDomain`, `getDomainStringList`|Structural
|AbstractVariant|`constructor`, `isEqual`, `getCodeFlags`, `getCodeFlagList`, `getModifiers`, `getModifierList`, `getFunction`, `getDomain`, `getDomainStringList`, `isBuiltin`, `isUser`, `isNamedCallable`, `isInjected`, `hasBody`, `empty`, `isMethodVariant`, `isPseudoMethodVariant`, `numParams`, `getParamString`, `getReturnTypeString`, `toString`, `getReturnType`, `getParamTypes`, `getParamNames`, `getNamedParameterNames`, `getSourceLocation`|Structural
|AbstractVariant|`getDefaultArgs`|Write
|Class|`constructor`, `getPathName`, `getModuleName`, `getTypeParameters`, `findMethod`, `findNormalMethod`, `findStaticMethod`, `hasConstructorMethod`, `hasDestructorMethod`, `hasCopyMethod`, `getNormalVariant`, `getNormalVariantArgs`, `getStaticVariant`, `getStaticVariantArgs`, `getConstructorVariant`, `getConstructorVariantArgs`, `getDestructorVariant`, `getCopyVariant`, `getNormalMethod`, `getStaticMethod`, `getConstructorMethod`, `getDestructorMethod`, `getCopyMethod`, `getNormalMethods`, `getStaticMethods`, `getAllNormalMethods`, `getAllStaticMethods`, `getAllMethods`, `getNormalVariants`, `getStaticVariants`, `getConstructorVariants`, `getIfDestructorVariant`, `getIfCopyVariant`, `getType`, `getOrNothingType`, `getClassHierarchy`, `getMember`, `getNormalMember`, `getStaticMember`, `getMembers`, `getConstant`, `tryGetConstant`, `getConstants`, `getNamespace`, `instanceOf`, `getInheritanceAccess`, `forName`, `getClass`, `findAllRegex`, `getTypeParameterBounds`, `getTypeParameterDefaults`|Structural
|Class|`newObject`, `newObjectArgs`, `callConstructor`|Call
|ClassConstant|`constructor`, `getClass`|Structural
|Constant|`constructor`, `getNamespace`, `forName`, `findAllRegex`|Structural
|ConstructorMethod|`constructor`|Structural
|ConstructorMethod|`call`, `callArgs`|Call
|ConstructorMethodVariant|`constructor`|Structural
|ConstructorMethodVariant|`call`, `callArgs`|Call
|CopyMethod|`constructor`|Structural
|CopyMethod|`call`|Call
|CopyMethodVariant|`constructor`|Structural
|CopyMethodVariant|`call`|Call
|DestructorMethod|`constructor`|Structural
|DestructorMethod|`call`|Call
|DestructorMethodVariant|`constructor`|Structural
|DestructorMethodVariant|`call`|Call
|Enum|`constructor`, `isEqual`, `getName`, `getPathName`, `getModuleName`, `isBuiltin`, `isUser`, `getSourceLocation`, `getType`, `getOrNothingType`, `getBaseType`, `getNamespace`, `getMember`, `getMembers`, `isValidValue`, `forName`|Structural
|EnumMember|`constructor`, `getName`, `getValue`, `getType`, `getEnum`, `isBuiltin`, `isUser`|Structural
|Function|`constructor`, `getVariants`, `getVariant`, `getVariantArgs`, `forName`, `findAllRegex`|Structural
|Function|`call`, `callArgs`|Call
|FunctionVariant|`constructor`|Structural
|FunctionVariant|`call`, `callArgs`|Call
|GlobalVar|`constructor`, `isEqual`, `getName`, `isBuiltin`, `isUser`, `isModulePublic`, `getSourceLocation`, `getType`, `getNamespace`, `forName`, `findAllRegex`|Structural
|GlobalVar|`getValue`, `setValue`|Value
|Namespace|`constructor`, `getName`, `getModuleName`, `getPathName`, `isEqual`, `getModifiers`, `getModifierList`, `isBuiltin`, `isUser`, `isModulePublic`, `isImported`, `isRoot`, `getParentNamespace`, `getConstant`, `getConstants`, `getNamespace`, `getNamespaces`, `getClass`, `getClasses`, `getFunction`, `getFunctions`, `getVariant`, `getVariantArgs`, `getVariants`, `getGlobalVar`, `getGlobalVars`, `getTypedHash`, `getTypedHashes`, `getEnum`, `getEnums`, `forName`, `findAllRegex`|Structural
|NormalMember|`constructor`|Structural
|NormalMember|`getValue`, `setValue`|Value
|NormalMethod|`constructor`|Structural
|NormalMethod|`call`, `callArgs`|Call
|NormalMethodVariant|`constructor`|Structural
|NormalMethodVariant|`call`, `callArgs`|Call
|PluginRegistry|`get`, `getProcessRegistry`, `getProcessModules`, `getActiveModules`, `getTypes`, `getOperations`, `resolveOperation`|Structural
|PluginRegistry|`getRecentFallbackSites`, `clearFallbackSites`|Value
|PseudoClass|`constructor`, `forValue`, `forType`|Structural
|PseudoMethod|`constructor`|Structural
|PseudoMethod|`call`, `callArgs`|Call
|PseudoMethodVariant|`constructor`|Structural
|PseudoMethodVariant|`call`, `callArgs`|Call
|StaticMember|`constructor`|Structural
|StaticMember|`getValue`, `setValue`|Value
|StaticMethod|`constructor`|Structural
|StaticMethod|`call`, `callArgs`|Call
|StaticMethodVariant|`constructor`|Structural
|StaticMethodVariant|`call`, `callArgs`|Call
|Type|`constructor`, `getName`, `getPathName`, `isEqual`, `isOutputCompatible`, `isCompatible`, `isAssignableFrom`, `getBaseTypeCode`, `canConvertToScalar`, `hasDefaultValue`, `getDefaultValue`, `isOrNothingType`, `getBaseType`, `getOrNothingType`, `getMandatoryType`, `getElementType`, `isParameterized`, `getTypeArguments`, `getTypedHash`, `isTypedHash`, `isTypedCode`, `getCodeReturnType`, `getCodeParamTypes`, `codeHasVarargs`, `isUnion`, `getUnionMemberTypes`, `hasType`, `getType`, `getAcceptTypeHash`, `getReturnTypeHash`|Structural
|Type|`acceptsValue`|Input value
|TypedHash|`constructor`, `isEqual`, `getName`, `getPathName`, `getModuleName`, `isBuiltin`, `isUser`, `getSourceLocation`, `getType`, `getTypeParameters`, `getOrNothingType`, `getNamespace`, `getMember`, `getMembers`, `getParentTypedHash`, `inheritsFrom`, `forName`, `findAllRegex`, `getTypeParameterBounds`, `getTypeParameterDefaults`|Structural
|TypedHash|`doCast`, `doCastWithOverrides`, `doCastValues`, `doCastValuesWithOverrides`|Cast
|TypedHashMember|`constructor`, `isBuiltin`, `isUser`|Structural
|TypedHashMember|`getValue`|Input value

## libqore support

|!Symbol|!Header|!Purpose
| `QoreReflectionCaller` | `qore/QoreReflection.h` | capture the caller (Program, runtime parse options, sandbox manager) at an entry point
| `QoreReflectionCallCheckHelper` | `qore/QoreReflection.h` | set the runtime options for a run-time-selected call into a target Program
| `QoreExternalFunction::evalFunction(…, const QoreReflectionCaller&, …)` | `qore/QoreReflection.h` | call a function checked against the caller and the function's Program
| `qore_parse_options_allow_domain()` | `qore/QoreReflection.h` | the parser's domain rule, shared by all checks
| `qore_program_find_namespace()` | `qore/QoreReflection.h` | map a namespace to the one with the same path in a Program's tree (N1)
| `QoreReflectionCaller::appliesModuleExports()`, `canSeeNamespace()`, `canSeeDeclaration()`, `canSeeClass()`, `canSeeVariant()`, `checkModuleExport()` | `qore/QoreReflection.h` | the export boundary of user modules (2b)
| `QoreExternalFunction::findVariant(type_vec, pgm, caller, xsink)`, `evalFunction(variant, args, pgm, ns, caller, xsink)` | `qore/QoreReflection.h` | variant lookup and calls within the export boundary (2b)
| `QoreProgram::findFunction(path, pns)`, `QoreProgram::findAllFunctionsRegexNs()` | `qore/QoreProgram.h` | function lookups that return the namespace, for 2b
| `QoreClass::runtimeCheckDomain()` | `qore/QoreClass.h` | the class-domain rule (also used by `create_object()`)
| `qore_program_private_base::creator_ids` / `programCreatedBy()` | internal | the creator chain for `checkProgramAccess()`

The reflection module wraps these in `reflection_check_class_call()`, `reflection_check_class_value_access()`,
`reflection_check_variant_call()`, `reflection_check_program_access()`, `reflection_check_structural_access()` and
`reflection_program_namespace()`
(`modules/reflection/src/AbstractReflectionObject.{h,cpp}`).

## Compatibility

New exceptions are raised only where the caller could not have reached the code or data directly:
`INVALID-FUNCTION-ACCESS` / `CREATE-OBJECT-ERROR` for a call or construction the caller's or target Program's
restrictions forbid (previously the variant path and cross-Program calls bypassed this), and
`REFLECTION-ACCESS-ERROR` / `UNKNOWN-NAMESPACE` for navigation or value access into a Program the caller is not
entitled to. Trusted, equally- or more-privileged callers — including a host building interface objects by class name
in an interface Program whose restrictions allow the class — are unaffected.

## Regression coverage

`reflection-module-exports.qtest` (2b) runs every lookup, listing and handle operation above against exported and
non-exported declarations of a fixture module, from a trusted, a sandboxed and a `PO_NO_PROCESS_CONTROL` caller, in
each execution mode, with the module loaded from source and compiled with qcc; it also checks that refused writes
leave the module's state unchanged and that object-level use and a handed-out call reference still work.

`reflection-operation-access.qtest` checks each operation class with independent sibling Programs using injection,
debugging and both capabilities. It asserts that structural inspection has no initializer side effects, full access
is required at execution/value boundaries, denied writes and calls leave state unchanged, and restricting domains
and a caller governed by a different sandbox manager than an application target still deny structural access. It
covers fixed and selected call variants, all four typed-hash casts, builtin Program construction and object
factories, object members/copy/destruction, enum scalar values and the constant-handle Program identity.
`HashDeclDataTypeCallerPrivilege.qtest` uses an expression initializer to exercise the retained module-default
exception and record conversion; the ordinary non-module reader remains denied. The `ReflectionAccessProbe` test
module proves the exception does not grant module callers global reads, writes or arbitrary function calls. Existing
caller-domain and namespace-navigation tests cover builtin calls, creators, transitive creators and equal siblings. `QoreRepl.qtest` covers tooling-created Programs;
`AOTDataProviderExecutable.qtest` covers compiled executable use of DataProvider.

`FactoryCallerPrivilege.qtest` exercises a provider module with injection and debugger capabilities that the
DataProvider caller lacks: both factory creation paths, the single-constructor fallback, all seven reflection
constructor entry points and a static method variant. It rejects an intervening application without the import,
a same-named unrelated class, restricting-domain mismatches, private classes, builtin constructors, global reads and
a handle bound to an unrelated Program that imported the same class. A sandboxed importer constructs the class
through every entry point, and the provider's file and loopback-network access in its constructor is allowed or
denied by the importer's own sandbox. A caller governed by another manager is refused for a Program with a manager
of its own and for an application Program without one, and allowed with the target's own manager. The fixtures are tested
from source and compiled modules across AST, IR, JIT and tiered execution.
