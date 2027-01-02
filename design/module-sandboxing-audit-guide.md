# Module Sandboxing Audit and Implementation Guide

## Purpose

This document supports:
1. **Auditing** existing Qore modules (C++ and Qore-language) for sandboxing compliance
2. **Implementing** missing or incomplete sandboxing functionality

## Security Context

Qore's sandboxing system enables **safe execution of untrusted or partially trusted code**. Use cases include:

- **Multi-tenant SaaS platforms**: Users upload and execute custom Qore code
- **Plugin/extension systems**: Third-party code runs within a host application
- **Web applications**: User-provided scripts execute server-side
- **IDE/notebook environments**: Interactive code execution with safety constraints
- **CI/CD systems**: Running user-defined build/test scripts

### Threat Model

The sandbox defends against malicious or buggy user code attempting to:

| Threat | Mitigation |
|--------|------------|
| **Read sensitive files** (credentials, configs, other users' data) | Filesystem security manager |
| **Write/delete files** (corruption, defacement, persistence) | Filesystem security manager |
| **SSRF attacks** (accessing internal services, cloud metadata) | Network security manager |
| **Data exfiltration** (sending data to external servers) | Network security manager |
| **Denial of service** (infinite loops, memory exhaustion, fork bombs) | Resource limits |
| **Hanging the system** (blocking operations that never complete) | Interrupt mechanism + timeouts |

### Security Principle

**Every module operation that accesses external resources must respect sandbox restrictions.** A single unprotected operation creates a sandbox escape vulnerability that compromises the entire security model.

---

## Sandboxing Architecture Overview

Qore's sandboxing system consists of four subsystems, all managed through `QoreSandboxManager`:

| Subsystem | Class | Purpose |
|-----------|-------|---------|
| Filesystem Security | `QoreFilesystemSecurityManager` | Controls file/directory access |
| Network Security | `QoreNetworkSecurityManager` | Controls network connections |
| Resource Limits | `QoreSandboxManager` | Memory, CPU, threads, recursion |
| Interrupt Mechanism | `QoreSandboxManager` | Graceful termination of operations |

### How Sandboxing is Activated

1. A `QoreSandboxManager` is created and configured with policies
2. It's attached to a `QoreProgram` via `setSandboxManager()`
3. Code executing in that program context is subject to all configured restrictions
4. Modules access the sandbox manager via `QoreSandboxManagerHelper`

### Module Loading in Sandboxed Environments

When a module is loaded into a sandboxed program, all operations performed by that module on behalf of user code must respect sandbox restrictions. This is why module auditing is critical:

- **User code calls module function** → Module performs I/O → **Sandbox must be checked**
- If the module bypasses sandbox checks, malicious user code can exploit this to escape the sandbox

Modules that have not been audited and verified for sandbox compliance should not be made available in sandboxed environments.

#### Read-only module resources during initialization

Qore modules may package immutable resources such as application logos, schemas, and protocol definitions as files beside the
module. During module loading and initialization only, the runtime permits a module to read files beneath its own module
directory even when the importing program's sandbox otherwise denies filesystem access. This narrow capability allows module
constants such as `File::readTextFile(get_script_dir() + "/app-logo.svg")` to be materialized safely.

The exception has strict boundaries:

- only `QSEC_READ` access is permitted;
- the module's file or directory must exist: without it, no directory is taken for the module's. A module in a compiled
  program has the path of its source when it was built: if that exists on the host, it is the module's directory;
- both the module directory and target are canonicalized, so `..` traversal and symlinks cannot escape the module directory;
- write, create, delete, execute, and network operations remain governed by the importing program's sandbox;
- the capability ends when module initialization ends; ordinary module functions and methods always inherit the caller's
  sandbox policy.

Module resources should therefore be stored beside the module and read during initialization. Modules must not defer resource
file reads until an action or method is invoked.

#### Module initialization: library code from the module path

A module found in a directory of the process-wide module path (`QORE_MODULE_DIR` and the standard module directories,
fixed when the library is initialized; `QoreModuleManager::isTrustedModulePath()`) is library code. Its initialization
(class static initializers, global and constant initializers, the `init` closure) runs under a
`QoreModuleInitSandboxBarrierHelper`: sandbox resolution for every purpose (interrupts, limits, policy, provenance)
does not look beyond the code that loads the module, so the initialization belongs to no sandbox, also when sandboxed
or restricted code loads the module first, and what it creates (objects, callbacks, catalog and registry entries,
threads) carries no tenant's sandbox. A Program entered during the initialization that has a sandbox manager of its
own still governs its code. A source module's Program does not take the loading Program's manager, nor what code that
is not trusted chose (see below). Every later call into the module is governed by its caller.

A module loaded by path, or through a Program's own `%prepend-module-path` / `%append-module-path`, is chosen by its
caller: it is initialized under the loader's sandbox, and a source module's Program keeps the loader's manager.

Code that is not trusted (`qore_caller_is_untrusted()`: sandboxed, or with restricting runtime parse options, or
library code that such code loaded, while it is initialized) cannot change which modules are library code, nor which
modules library code gets:

- the directories of library code are recorded once by `QoreModuleManager::init()` (`trusted_module_dirs`, as
  configured and canonical, immutable and read without a lock); `isTrustedModulePath()` and `findTrustedModule()` read
  only that record. A directory added later is searched but holds no library code, and such code cannot add one: an
  unquoted `%append-module-path` is a parse error (`mayChangeModulePath()`), and `addModuleDir()` /
  `addModuleDirList()` ignore it;
- trust is decided once, and the module is loaded from the path that was checked (the canonical path unless the name
  given is under a directory as configured); the decision is recorded on the module (`QoreAbstractModule::isTrusted()`,
  through the thread-local load frame that `QoreModuleManager::addModule()` reads) and used by `addToProgramImpl()`;
- the barrier records whether the loader is trusted and its sandbox; while library code that code that is not
  trusted loaded is initialized, its loads are checked as that code's own, and a module that is not library code is
  initialized under a lift (the barrier is set aside, so the module is governed by the loader's sandbox, and its
  Program takes that sandbox, `inherit_module_sandbox_manager()`);
- a library module's Program is marked (`qore_program_private::library_module`); one loaded by code that is not
  trusted does not inherit that code's module path lists (source loaders, `inheritAOTModulePathLists()`), so its
  `%requires`, `%try-module` and `%try-child-module` resolve through library code's own paths, and inherits only the
  defines that the loading Program's host set (`source_defines` holds the others: `%define` in source and
  `Program::define()` by code that is not trusted); such code cannot mark imports for re-export
  (`Program::importClass()`, `Program::importHashDecl()`), so `inheritParseImports()` carries only the host's;
- a library module that such code loads into a Program container of its own is not library code (the container's code
  and defines shape it); a container load that is not private cannot have a library module's name.

Feature names are process-wide (`QoreModuleManager::map`), so a module that such code chose is fenced off in both
orders (`QoreModuleManager::checkShadowingLoad()`):

- such code cannot load a module from outside the directories of library code (by path, through its own module
  paths, or from source) under the name of a library module (`findTrustedModule()`, which looks for every form that
  the module search loads, with no pattern matching); the load raises `LOAD-MODULE-ERROR`;
- a directory that such code adds to its own module path (`%prepend-module-path`, `%append-module-path`, and the
  compiled directives that an AOT script image or module restores: `applyModulePathListsToProgram()`,
  `inheritAOTModulePathLists()`) is recorded in `qore_program_private::tenant_module_paths`, by its spelling, which
  the Programs and module Programs that take the lists copy, and the directories that the host's code added are not:
  the search marks a module found there (`QoreModuleFoundIn::tenant_path`), which `isTrustedModulePath()` never
  treats as library code, wherever the directory points (a subdirectory or another spelling of a library directory;
  a library directory that the code adds itself makes the library modules found there by name refused to it).  The
  one exception is a directory of the process-wide module path that it adds by the same spelling, for a name whose
  module is found first there among the directories of library code (`findTrustedModule()`, compared by canonical
  path): the module found is then the library module of the name, the one that every other user gets, so the search
  does not mark it, and a dependency that the code's own module finds through its own module path directive in the
  process-wide module path is library code; the same directory for a name that another library directory has first
  stays the code's choice (`tenant-dir-library-dependency.qtest`).  `findTrustedModule(name, &dir, true)` finds the
  first directory as the search finds the module (`qore_find_build_qmod()` for an AOT module, which in a build tree
  skips a link into another build that this build does not have and finds a link whose target is gone when it has),
  so that the two agree; the check of a library module's name (`checkShadowingLoad()`) also counts the AOT modules
  that the search skips (fails closed).  The lists of a Program (`prepended_module_paths`, `appended_module_paths`,
  `tenant_module_paths`) are read and changed only under its `module_path_lock`, as a parse in it can add to them
  while another thread searches.  The module path directives in the metadata of an AOT module that is not library
  code, which the loader applies for the module's dependencies before the module is mapped (`QoreModulePathScope`),
  are the choice of code that is not trusted that loads it or that it is loaded for (a restricted target Program),
  as they are once its Program exists: such a scope reports them as directories that the code added
  (`qore_program_private::getEffectiveTenantModulePaths()`), for a `.qmod` and for a statically linked module.
  Cases that stay refused although the module loaded could be the library module, as the check does not repeat the
  search's other decisions (fails closed): a source module that the search falls back to from an AOT module that is
  out of date or that cannot be loaded, when the source is in another tenant-added directory than the first
  directory of the name, and a load into a Program container (`mpgm`), for which the search passes over the binary
  forms in a directory; neither is needed for a library module, which the process-wide module path gives the code
  without its own directive;
- a path that a parse directive of such a target's source gives (`%requires <path>`, `%try-module <path>`;
  `QoreModuleManager::parseLoadModule()` records the directive's Program for the load) is the target's choice in the
  same way (`qore_module_path_is_target_directive_choice()`); a path that trusted code gives `Program::loadModule()`
  is the trusted loader's;
- the `LOAD-MODULE-ERROR` of such a load says where the module comes from as the check judged it: "from a module
  directory that it added to its module path itself" for a module found in such a directory, "by a path that a parse
  directive of its own gives" for a target's directive path (both whatever they point to, also a directory of the
  module path or another spelling of one), and "outside the module path" for any other path that is not library code;
- trusted code that parses code in, or loads a module into, a Program of such code is the loader: the decisions of
  the module loader leave that Program out while it is the switched-in target
  (`qore_caller_is_untrusted_module_loader()`).  A module found in a directory of the target's code is still the
  target's choice (`qore_switch_target_is_untrusted_module_loader()`, the walk with the target counted): it cannot
  take a library module's name, and with a name of its own it is tenant-chosen, owned by the target (the current
  Program), so no other Program gets it (`mayUseTenantModule()` counts the target too); a module requested by its
  path is the trusted loader's;
- library code that trusted code loads for such a target is loaded as for the target's own code
  (`qore_caller_or_switch_target_is_untrusted_module_loader()`: the `untrusted_loader` of the source loaders, the
  `path_pgm` of the binary loader and the module initialization barrier's `loader_untrusted`): it does not take the
  directories that the target's code added (`inheritModulePathLists(..., host_dirs_only)`), so the names that it
  requests are not searched there, while the directories that the host added stay available to it; a compiled
  (`.qmod`) library module gets none of the target's lists, as the binary loader clears `path_pgm`;
- a module that such code did load from outside them is marked when it is registered
  (`QoreAbstractModule::isTenantChosen()`, with the loader's sandbox as `tenantOwner()`, a reference, and, for code
  with no sandbox, its Program as `tenantOwnerProgramId()`), and `loadModuleIntern()` gives it only to code that is
  not trusted and has the same sandbox, or the same Program (`mayUseTenantModule()`); never to library code while it
  is initialized or while a library module's children are attached (`attachChildModules()` sets a barrier for a
  library parent), so a module that a tenant loaded first does not satisfy a library module's `%requires`,
  `%try-module` or `%try-child-module`; a request from other code, a reload included, raises `LOAD-MODULE-ERROR`;
- the code of a module that code with no sandbox chose acts for the Program that chose it: the module's Program holds
  that Program's ID (`module_owner_pgm_id`, set by `QoreModuleManager::setModuleOwnerProgram()` from the load frame
  before the module is parsed or initialized), and `qore_caller_owner_program_id()` returns it, so that the module can
  require, or load at run time, another module of that Program.  `qore_module_owner_program_id()` gives the ID only
  when restricted code loads the module into its own Program, or the code of such a module does; never for a load by
  any other module (library code included), by unrestricted code that serves restricted code, or during the
  initialization of library code, as these can load modules for several callers whose modules must stay apart; a
  Program container keeps its own ID.  Both functions give the ID only if all restricted code on the call stack
  belongs to that Program, itself or as the code of its modules (`qore_restricted_callers_owner()`): code that runs for
  another caller can load what that caller chose.  Code with a sandbox, also one that trusts its code, counts as other
  code, and a module initialization barrier or a trusted build hides none of it.  Restrictions recorded without their
  Program (those of a thread's starter, or of the creator of an object or call reference) count as other code, too.

Two more rules close the remaining routes:

- every define of a Program that code that is not trusted creates is in its `source_defines`, and a child Program
  copies its parent's `source_defines`, so neither a child Program nor a Program built by a tenant passes its defines
  (parse option defines included) to library code;
- `mayChangeModulePath()` allows an unquoted `%append-module-path` in a library module's own source
  (`qore_program_private::library_module`), whoever loads it first: the rule depends on the source being parsed. The
  directory it adds is searched but holds no library code; an application whose modules must be library code puts
  their directories in `QORE_MODULE_DIR` or adds them with `ModuleManager::addModuleDir()` before `qore_init()` (Qorus
  adds `$OMQ_DIR/qlib` and `$OMQ_DIR/user/modules` that way in `exec/qorus_lib.cpp`; its unquoted directives only
  repeat them as a fallback);
- a load into a library module's Program (a run-time `load_module()` in library code) never takes a module that a
  tenant chose, and `runTimeLoadModule()` skips its committed-feature fast paths for such a target, so a module that
  a tenant's call put there cannot reach other callers.

What this means for an audit:

- a module's initialization may build shared state (registries, factories, types, worker capabilities) without
  running into its first loader's sandbox, and must therefore not use input that the loading code controls: no I/O
  whose target comes from caller data or from parse defines, only the module's own files and the process environment;
- the loader's parse options still restrict the module, and the loader's call time limits still count the
  initialization;
- the read-only module resource exception below matters only for modules that are not library code.

#### How the active manager is resolved (program-context propagation)

A Qore-language (`.qm`) module executes its functions/methods in the **module's own**
`QoreProgram`. A source module that a caller loaded by path inherits the importing Program's `SandboxManager`, so
its constants and other initialization execute under the same policy; a module from the module path does not (see
above). Compiled modules can have shared module Programs and therefore cannot retain one importing user's
manager.

Every `QoreSandboxManagerHelper` names its purpose; the no-argument constructor is deprecated, because the two
purposes resolve differently inside a system-policy capability (`SandboxManager::createSystemPolicyCall()`, which
pushes a policy barrier):

- `QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy)` for every filesystem, network or process
  **policy** check (`checkFilesystemAccess()`, `checkNetworkAccess()`, `checkNetworkBind()`, and the policy of
  `filesystem()` and `network()`): resolution stops at the barrier, so a capability is subject to the system policy,
  not to its sandboxed caller's; Programs entered inside the barrier (a callback into sandboxed code) are still
  governed by their own managers;
- `QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All)` for the **governing** sandbox: interrupts and
  force-termination, cancel callbacks, resource limits such as nesting depth, and whether a sandbox governs the
  thread at all (for example, running a child process in its own process group), none of which a capability
  suppresses.

A policy check made with the governing manager denies a capability what the system policy allows; that is how
`stat()`, `is_writable()`, `rename()` and the other global filesystem functions were denied in a capability while
`File` and `Dir` were allowed (`examples/test/qore/security/sandbox-capability-filesystem.qtest`).

For ordinary module calls, both purposes also walk the
thread's **program-context (call) stack** from the innermost (current) program outward
through each enclosing caller, and uses the first program that has an active manager. This
is what makes the rule above hold for both source and compiled modules: when sandboxed
application code calls a module function that performs I/O, the helper finds the
application's sandbox even though the I/O executes in the module's program.

- The Program-stack rule is **nearest-enclosing wins**: with nested sandboxes
  (`p1` sandbox → `p2` sandbox → module), the helper returns `p2`'s manager — matching how
  other per-program policies (e.g. `%no-debugging`) are resolved by the same context walk.
- Object and callback creation provenance is intersected with that Program-stack result. A tagged module object
  or callback cannot escape its creating sandbox when a trusted caller invokes it later; every policy must allow
  the access. Interrupt checks and thread-slot reservations include all contributing managers.
- If neither the Program stack nor active or inherited provenance contributes a manager, the helper resolves
  to false and the operation runs unrestricted.
- A `Policy` lookup **fails closed** (issue #6942): when it resolves no manager while the current Program is
  governed by a policy sandbox (`qore_program_has_policy_sandbox()`), it retries the lookup once and then returns a
  deny-all manager, so every check made with it is refused instead of allowed.  Code that no policy sandbox governs
  (also a Program created in a system-policy capability) and a library's module initialization
  (`qore_module_init_library()`, as for sockets, #6913) still get no manager.  The
  rule costs unrestricted code one relaxed load of a process-wide flag (`qore_sandboxed_code_active()`, set once code
  in the process is sandboxed) on the null path.  Debug builds can drop the resolved policy of the calling thread with
  `dbg_sandbox_drop_policy()` (`examples/test/qore/security/sandbox-policy-lookup-fail-closed.qtest`).
  The deny-all manager is created once, before the gate of sandboxed code (`qore_sandboxed_code_present`) first
  opens (`qore_sandbox_prepare_deny_all()`, called by `qore_program_private::setSandboxedFlag()` and first thing by
  `setOwnSandboxManager()`), so the lookup, which runs inside a policy check, only takes a reference and never
  allocates; a failure to create it fails the operation that sandboxes the Program with `std::bad_alloc` before the
  gate opens (qore#8286).  It is not created at library initialization: a manager's constructor marks the process as
  one with sandboxed code, which would take the trusted fast paths from every process (qore#7374).  Debug builds
  show it with `dbg_sandbox_deny_all_state()` and fail its creation with `dbg_sandbox_deny_all_fail()` and
  `dbg_sandbox_deny_all_fail_set_manager()` (`examples/test/qore/security/sandbox-deny-all-eager.qtest`).
  Every place that resolves a policy without the helper applies the same rule
  (`qore_sandbox_policy_fail_closed()`): a capture of the sandbox (`QoreSandboxCapture`, the context that a thread,
  task or operation continues), the creator policy of a Program that the code creates, and the policy that a
  datasource records for the code that configures it.  The `Policy` check of uncontrolled APIs
  (`qore_sandbox_allows_uncontrolled_apis()`, which visits the managers without combining them) refuses them when
  no manager is visited for such code.
- The walk itself fails closed at each Program that it visits (issue #8133), as a defense in depth: a manager set on
  a Program is always referenced by it (its slots are written under `sm_lock`, and a manager is released only after it
  is taken out of its slot), but a policy lookup that found one that it could not reference
  (`qore_program_private::getSandboxManagerRefs()` with `policy` true) would get the deny-all manager in its place,
  so the checks of trusted code that runs for a sandboxed caller would deny, as the checks of the caller's own code
  do.  A policy barrier or a system-policy
  capability is honoured: the Programs that it hides are not visited.  Debug builds simulate such a Program with
  `dbg_sandbox_unresolve_program()` (`examples/test/qore/security/sandbox-policy-walk-fail-closed.qtest`).
- The explicit `QoreSandboxManagerHelper(QoreProgram* pgm)` constructor still means "this
  specific program" and does **not** walk the stack; use the no-arg form for I/O on behalf
  of user code.

#### Reading the calling Program's parse options

`SandboxManager` is not the only per-Program restriction a module has to honor: the parse
options carry the coarse domain restrictions (`PO_NO_FILESYSTEM`, `PO_NO_NETWORK`, ...), and a
C++ module that acts on its caller's behalf reads them with
`getProgram()->getParseOptions()`.

For this to be correct, a builtin method must execute in the Program context of the code that
called it. A builtin class is a single object shared by every Program that imports the module
defining it, so nothing about the class itself may be used to decide which Program is running:
`QoreClass::setSystem()` therefore clears the ambient Program that the class captured when it
was created, and `execConstructor()` falls back to the executing Program for a builtin class
with no source Program. Do not reintroduce a Program switch keyed off a builtin class's
namespace or creation context — a module's restriction check would then read an unrelated
Program's parse options and silently pass.

Note that the coarse check is a complement to, not a substitute for, the `SandboxManager`
check: parse options are all-or-nothing per domain, while the manager expresses path- and
host-level policy. Module code that touches the filesystem on the caller's behalf should do
both, in that order.

Network and filesystem access are governed by the `SandboxManager` alone for module code: user
module code does not inherit `PO_NO_NETWORK` or `PO_NO_FILESYSTEM` from its caller
(`get_module_own_access_parse_options()` in `lib/Function.cpp`; a module that a host gave a
Program is a capability it granted, and Qorus enforces the restrictions of sandboxed users with
`SandboxManager` configuration).  User module code (functions, methods and closures alike) runs
in the module's own Program, so a C++ builtin that reads `getProgram()->getParseOptions()` there
sees the module's static options, and only a sandboxed caller's restrictions reach module code,
through the effective runtime options (`qore_get_module_call_runtime_po_override()`); for network
and filesystem access, rely on the `SandboxManager` check.  Parse options alone are not a run-time
boundary for module code: a caller that is restricted only by its parse options can use every
module it imports with all the functionality the module's code uses.

#### Compiling code for the caller

A Program that module code creates while restricted code is on the call stack takes and locks the
functional-domain restrictions of that code, whoever creates it, and no code is parsed for such code
in a Program that exists already and lacks one of them (`PROGRAM-ERROR`); a parse that goes on locks
them in the Program (see `qore_caller_program_creation_restrictions()` in `lib/thread.cpp` and the
`program_creator_restrictions` section of the Program class).  A module that is not library code
takes them when it is loaded, and no module parse option mask strips them.  The rule follows the call
stack, so a module that compiles source that its caller gives it must:

- compile it within the caller's call: create the Program and parse the source before the call
  returns, as WebUtil's `StaticTemplateManager::add()` does;
- or, if it compiles the source later (from a queue, a timer, a thread of its own, a cache that it
  recompiles), when the caller's code is no longer on the call stack, create the Program with the
  caller's restrictions when it takes the source, and compile it there, or refuse the source;
- never compile the caller's source in a Program that it keeps for all of its callers: the parse is
  refused for a restricted caller, and a parse that goes on locks the Program's options for good (also
  if the parse fails): its holder can no longer give it options that give more freedom or import system
  code into it, so restricted code that holds a Program can lock it (a denial of service of that
  Program's later uses, not an escape);
- never load, in the initialization of a library module, a module that data that other code could set
  chooses (an environment variable set before the module is first loaded, a path in a registry): the
  initialization does not run for the code that loads the module, and restrictions are not tracked in
  data.

A module that must create a Program as the host for any caller (a provider loader that loads a module
that the host configured) creates it with a `SandboxManager::createTrustedBuildCall()` capability
that only loads what the host's configuration names and takes no code or object of the caller; the
objects that the module then gets from the Program are obtained by the caller's code (see the
provider loaders of `ConnectionProvider`, `DatasourceProvider` and `DataProvider`).

#### Evaluating input in a governed call

In `SandboxManager::callGoverned()` and `callGovernedComposed()` the host's code keeps its own functional domains, so
`SandboxManager::isCallerRestricted()` and a declared domain (`[dom=...]`) give the host's answer there.  Input that
the host's code evaluates as code in the call is the governed Program's, however: a module that evaluates input as
code (a command-line value with `%EVAL=`, a template, a migration script) checks it with
`SandboxManager::isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC)`, which counts the restrictions of the governed
Program in the call and in the threads, objects and closures created in it, as
`CommandLineValues`' `check_tool_caller()`, `WebUtil`'s
`StaticTextTemplateBase::addIntern()` and `Schema`'s `MigrationExecutor::executeScript()` and
`SchemaAccessCheck::effectiveAccessLevel()` do.  `examples/test/runner/test_embedded_logic_governed_checks.py`
refuses an `isCallerRestricted()` check of `EMBEDDED_LOGIC` in the modules and an `EMBEDDED_LOGIC` declaration that
`embedded-logic-governed-checks.txt` does not list with the reason why the host's answer is right for it (see
`design/governed-call-embedded-logic.md`, qore#9727).

#### The policy barrier: a sanctioned exception to inheritance

Inheritance is correct by default, but it is wrong for trusted infrastructure that must use
a **system** resource while acting on a sandboxed caller's behalf — reading a service
account credential to authenticate an outbound API call, say. There the caller must not be
able to reach the resource, but the infrastructure must; inheriting the caller's policy
denies the read and the feature is simply unavailable to sandboxed users.

`SandboxManager::callWithSystemPolicy()` (C++: `QoreSandboxPolicyBarrierHelper`) establishes
a **policy barrier** for the duration of a call: policy resolution stops at the program
context that was current when the barrier was established instead of walking out to the
callers beyond it, so the caller's policy is not inherited. Three properties keep it from
becoming a general bypass, and all three are asserted in
`examples/test/qore/classes/SandboxManager/policy-barrier.qtest`:

- It does **not** lift the policy of programs entered inside the barrier. Code that
  re-enters a sandboxed program — a callback — is still checked against that program's
  sandbox, and so is any module code that callback calls, because the walk still visits
  the programs entered after the barrier was established and stops only where it was
  established (issue #5514; before it, the walk stopped at the current program, so module
  code called by such a callback was not governed).
- It applies to **filesystem/network policy only**. Interrupt and force-terminate checks
  resolve with the full walk, so a barriered call stays cancellable. Use
  `QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)` for a policy check;
  the no-arg form for anything else. When auditing a call site, ask which of the two it is:
  a site that uses the manager's *presence* to drive cancellation behavior (process-group
  setup, for example) is **not** a policy site and must keep the no-arg form.
- It is restricted to `PO_NO_UNCONTROLLED_APIS`, so sandboxed code cannot establish one: at parse time with the
  parse option, and at run time by the refusal of uncontrolled APIs to code that a sandbox governs (qore#5741).
  `callWithSystemPolicy()`, `isGoverned()` and `getGoverningPolicies()` are judged at run time by the Program of
  the code that calls them, not by the whole call stack (`is_caller_judged_uncontrolled_api()` in
  `lib/Function.cpp`): the code of a Program that is not sandboxed (`qore_program_is_sandboxed()`: the host's code,
  a library module, a closure that such code created) calls them for a sandboxed caller further down the stack, for
  an object or callback with sandbox provenance, and in a thread that sandboxed code started; the code of a
  sandboxed Program (one with a sandbox, or one that sandboxed code created or loaded by a path of its own) is
  refused them unless every governing sandbox allows uncontrolled APIs. A closure or a call reference runs in the
  Program that created it, so one created by sandboxed code is refused also when trusted code calls it. Every
  other uncontrolled API (`createSystemPolicyCall()`, `createSystemThreadCall()`, the debug hooks, Java and Python)
  is judged by every governing sandbox.

The barrier cannot lift object or callback provenance. Trusted resource operations register a fixed callback with
`SandboxManager::createSystemPolicyCall()` during trusted startup, before any sandbox governs execution. The
capability enters that registration Program, masks pre-existing filesystem/network policy for its operation, and
preserves interruption and thread accounting. A tenant callback invoked inside it reactivates its own provenance.
The callback must validate its arguments and avoid granting arbitrary file, network, or callback execution access.
Its parameters have no type or simple types: it validates the arguments first and converts them to types that contain
a hashdecl after that, as the conversion runs the hashdecl's member initializers (see "Conversions to a type are not
checked" in `reflection-caller-privilege.md`).

- **Outputs of trusted code, a policy barrier, or a system-policy capability reach the caller unchecked:** the core
  does not filter the return value, an exception (`err`, `desc`, `arg`, and the `next` chain), values written into
  reference (lvalue) arguments or caller-supplied objects, or module globals, static members, and thread-local data
  that the caller can read.  Such operations must expose plain data through all of these channels, not objects of
  Program-owned uncontrolled-API classes (for example classes imported from a language runtime; qore#8632).

##### Work done for sandboxed callers on a trusted thread

A system-policy capability masks filesystem and network policy only: what trusted code creates while it serves a
sandboxed caller still keeps the caller's sandbox, interrupts included, and a thread it starts there inherits the
sandbox and counts against the sandbox's thread limit. Shared state built for every caller (a schema type, a catalog
entry) therefore cannot be built on the caller's thread. `SandboxManager::createSystemThreadCall()` returns a
capability, created during a module's initialization only, that starts a fixed callback in a new thread of the
module's Program that no sandbox governs: the sandbox's interrupts and limits do not reach it, and it is not counted
against them. The capability takes no arguments; work reaches the thread only through the module's own state (a
queue the module created during its initialization), and the thread may run only operations the module fixed during
its initialization (for example, the registrations that trusted modules made), never code supplied by the caller. No
such thread starts once the exit hooks have started; the module stops it from its exit hook. The DataProvider catalog
worker is the reference user (`design/data-provider-rest-schema-apps.md`).

**Store a capability where no other code can read it.** Anyone who can read a `createSystemThreadCall()` or
`createSystemPolicyCall()` capability can use it, and Qore's `private` members are visible to subclasses: a sandboxed
`class Evil inherits TrustedClass` can read and call a capability kept in a `private` static member, and assign the
state that the trusted thread trusts (its queue, its flags, its TID). Keep capabilities, and all state that a
trusted thread or a trusted decision relies on, in `private:internal` members (not visible to subclasses), never in
public or `private` members or in global variables. Audit every trusted class that sandboxed code can subclass for
such state.

Reflection applies the same member access to code that a sandbox governs (also under a policy barrier) and to code
whose parse options restrict a functional domain, so neither can read such a member through the `reflection` module
either. Trusted code that restricts no domain keeps full access to every member through reflection (debuggers and
serializers need it): `private:internal` keeps state from sandboxed and restricted code, not from trusted code. A
trusted thread that a capability starts must therefore also check that it was started for the module's own reason:
the DataProvider catalog worker runs only when the catalog reserved its start, and ends at once otherwise
(`design/data-provider-rest-schema-apps.md`).

##### Methods that a sandboxed subclass inherits from a trusted class

An object that sandboxed code creates carries the creating Program's sandbox as its provenance, also when its class
is a sandboxed subclass of a trusted class and the method called is one the subclass inherits from the trusted
class. Every method of such an object runs under the sandbox, whoever calls it: trusted code with no sandbox on its
stack that calls `o.connect()` is denied as sandboxed code would be. A framework base class whose "charge", "log" or
"connect" method uses a system resource therefore fails as soon as a tenant subclasses it.

```qore
%new-style
class Base {
    connect(int port) { Socket s(); s.connect("127.0.0.1:" + port, 5s); }
}
Program p(PO_NEW_STYLE);
SandboxManager mgr();
mgr.setNetworkDefaultPolicy(True);
mgr.blockPrivateNetworks();
p.setSandboxManager(mgr);
p.importClass("Base");
p.parse("class Sub inherits Base {} object sub make() { return new Sub(); }", "child");
object o = p.callFunction("make");
o.connect(9);   # NETWORK-ACCESS-DENIED, called from the unsandboxed parent Program
```

Which mechanism applies:

| How the trusted code uses the system resource | Result |
|---|---|
| directly in the inherited method | denied: the object's provenance applies |
| `SandboxManager::callWithSystemPolicy()` around the operation, in the inherited method | denied: a policy barrier masks the policy inherited from callers, not provenance |
| `SandboxManager::callWithSystemPolicy()` around the call of the method, in trusted code | denied: the method still runs with the object's provenance |
| a capability from `SandboxManager::createSystemPolicyCall()`, registered during trusted startup, that performs the operation itself, called by the inherited method | allowed: the capability masks provenance for its fixed operation |
| such a capability that calls a method of the sandbox-created object | denied: the method reactivates the object's provenance |

The trusted class therefore moves the operation that needs the system policy into a function registered as a
capability during trusted startup, and its method calls the capability:

```qore
our code Connector;
sub connect_port(int port) { Socket s(); s.connect("127.0.0.1:" + port, 5s); }
class Base {
    connect(int port) { Connector(port); }
}
# during trusted startup, before any sandboxed code runs
Connector = SandboxManager::createSystemPolicyCall(\connect_port());
```

The capability is a fixed operation that validates its arguments; whoever holds it, including the tenant subclass,
can call it. Trusted code that must decide on behalf of its caller whether a sandbox governs it uses
`SandboxManager::isGoverned()` (see "Asking whether a sandbox governs the caller" below).
`examples/test/qore/classes/SandboxManager/sandbox-inherited-methods.qtest` checks each row of the table.

Creation does not track later tenant configuration of a pre-existing object. Registration must retain the
interface-Program wrapper or use `SandboxManager::bindCall()` in the interface context. Do not retag a shared object.
Native callback callers use `ResolvedCallReferenceNode::invoke()`; a native subclass called directly applies
`QoreSandboxProvenanceHelper`, including during cleanup that can execute Qore code. Ordinary foreign-runtime I/O
without Qore policy checks remains outside this mechanism. See `design/sandbox-provenance.md` and the
`sandbox-provenance.qtest` regression suite for composition, revocation, capabilities, hooks and asynchronous work.

#### Asking whether a sandbox governs the caller

Trusted code that decides on behalf of its caller - whether an API may be used, which tenant's resources a name
refers to - must not rely on state it keeps itself (thread-local data set up when a request starts, for example):
any path where that state is not set up, such as a callback the framework runs outside its normal request
handling, silently loses the restriction. `SandboxManager::isGoverned()` resolves the sandbox exactly as the
filesystem and network checks do (`QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)`): the Programs on
the call stack, object and callback provenance, the sandbox a thread inherits from the code that started it, policy
barriers and system-policy capabilities. Trusted code can therefore fail closed whenever its caller is sandboxed:

```qore
hash<auto> sub admin_reset(string name) {
    if (SandboxManager::isGoverned()) {
        throw "ACCESS-DENIED", sprintf("%y: not available to sandboxed code", name);
    }
    return do_reset(name);
}
```

`SandboxManager::getGoverningPolicies()` returns the configuration (`SandboxConfigInfo`) of each sandbox that governs
the access, as copies; more than one governs when, for example, sandboxed code calls a method of an object that
another sandbox created, and an access is then allowed only if each allows it. A combination of managers
(`QoreSandboxComposition`) has no policy of its own, so its members are returned.

Both are restricted to `PO_NO_UNCONTROLLED_APIS`, like the other APIs that expose or mask policy, and are judged at
run time by the Program of the code that calls them, as the barrier is (see above). Inside a policy
barrier or a capability, the caller's sandbox no longer governs the access, so `isGoverned()` returns `False` there
unless a sandbox governs the code entered inside it: ask in the code that acts on behalf of the caller, before
entering the barrier. `examples/test/qore/classes/SandboxManager/sandbox-inherited-methods.qtest` covers each
resolution path.

#### Identifying the calling code's Program in a builtin

A builtin function or method of a binary module that decides by the code that calls it gets that code's Program with
`qore_get_builtin_call_site_program()` (`_QORE_HAS_BUILTIN_CALL_SITE_PROGRAM`, `include/qore/QoreSandboxManager.h`),
called in the builtin's own C++ code before it pushes a stack location of its own or calls Qore code.  It returns
the Program that compiled the calling code: the Program that the builtin call's frame records, or for code that runs
in another Program than the one that compiled it, that Program (`qore_foreign_calling_code_program()`).  `getProgram()`
and `qore_get_call_program_context()` do not name the calling code when the call entered another Program: a method of
a class that the module created for a Program with `QoreBuiltinClass(QoreProgram*, ...)` runs in that Program, whoever
calls it.

- A closure, call reference or callback is the code of the Program that created it, wherever it is called and whoever
  calls it: a function's, closure's or method's body makes its calls with its own Program as their Program context
  (qore#7394), so the frame of a builtin call that it makes records its Program.
- Library code is not resolved to the code that it serves (unlike `qore_get_caller_program()`): a builtin that a
  module's code calls reports the module's Program, which the module resolves itself if it must.
- A call reference to a builtin is the code of the Program that created it: a Program that hands out such a
  reference hands out its own identity for the module's checks.  A reference to a builtin that calls by name
  (`call_function()`, `call_function_args()`, `call_builtin_function()` and similar) hands it out for every builtin
  of every module.
- The builtin must have been called by Qore code, directly or through builtins that make their calls in the same
  Program (`call_function()` with a name): a builtin that makes its calls in another Program
  (`Program::callFunction()` of a builtin) is not the code that the call is made for, and gives `nullptr`.  A builtin
  call with no frame of Qore code below it (the first call of a thread, the call that a `background` expression makes
  itself, also through `call_function()` with a name) reports its frame's Program; for a `background` expression,
  only if it is the Program that the expression runs in (the `CT_NEWTHREAD` frame `ThreadData::bg_expr_frame`).
- A call reference or closure records the Program that its call enters, which is not the creating code's for a
  reference obtained from another Program (`Program::getCallReference()`) or a closure that an expression of another
  Program creates (`Program::getExpression()`): a frame entered through a call reference or closure whose sandbox
  provenance does not govern the frame's Program gives `nullptr`.  `QoreSandboxProvenanceHelper`'s constructor for a
  call reference, which every call of a reference or closure applies, records the call with the frame of the code that
  makes it, that code's Program and the Program that the call enters, when the reference or closure has provenance
  (`ThreadData::call_site_records`, by `QoreCallerSandboxHelper::applyCallProvenance()`, out of line and cold, so that
  a call without provenance costs nothing more; also when the same provenance is already in effect: the helper then
  holds the context off the provenance chain, with no previous helper), and its destructor pops the record.  The
  call-site API checks the recorded provenance (`qore_provenance_exceeds_program()`: every manager that it records
  must govern the Program, restrictions need a restricted Program, a library module's Program is the module's code)
  for each builtin frame of the walk and for the frame of the calling code.  The record holds the Program that the
  calling code runs in (`ThreadData::current_pgm`, which its builtin calls record; the frame of that code records the
  Program of its own caller) and the Program that the call enters: for user code the Program that the code runs in
  (for a closure created in the code of a class the source Program of that class, its class context, as for a method,
  which is not the Program of the closure's object when that is an object of a subclass that another Program declares;
  for another closure its own Program; a function's Program; the Program that defines the class of the method that the
  call runs; `qore_call_entered_program()`), which is not the reference's or the object's Program for code that a
  Program inherited or imported from another one (qore#8010, qore#8025); the calling code's for a method whose call
  can run a variant inherited from another class, as the variant and its Program are chosen only when the call is
  dispatched (qore#8025: such a variant runs as code of the Program that compiled it in the Program of the subclass,
  which the API reports, and the records judge that report as well); the calling code's for a builtin, as the own
  frame of a builtin method or static method that a reference calls records the calling code's Program, which is the
  Program that created the reference if that is sandboxed, as the call then enters it first (qore#9709).  A builtin
  call that reports the calling code's Program, of a call that enters another Program, is an argument expression of
  the call (which the calling code evaluates inside the call or before it, depending on the mode and path; the called
  code and its default argument values run in the Program that it enters) and is not judged by the record.  Every
  other builtin call of a recorded call is judged: a call of a builtin as a whole, and a call that enters the calling
  code's own Program, where an argument evaluated inside the call cannot be told from a default argument value of the
  called code (it fails closed in the modes that evaluate it inside the call).  `dbg_fail_next_call_site_records()`
  (debug builds) makes the next records fail as if no memory could be allocated, for the test of the lost state.  A
  `background` expression's builtin fails closed if the sandbox that its thread inherited
  (`ThreadData::thread_start_sandbox_context`) does not govern the expression's Program.  A reference or closure that
  a Program's own code creates while sandboxed code called it records that sandbox, so it fails closed too, while
  `Program::callFunction()` of the same user function by that sandboxed code still reports the Program (its builtin
  calls are that Program's code).  If a call cannot be recorded for lack of memory, the API fails closed in that
  thread while that call runs (`ThreadData::call_site_lost`, cleared by its helper's destructor).
- A host that lets a sandboxed Program inherit its public user code (without `PO_NO_INHERIT_USER_FUNCTIONS` and
  `PO_NO_INHERIT_USER_CLASSES`) or imports code into it exposes the builtin calls of that code as the host's when the
  sandboxed code calls it directly, as for any host code that it hands to sandboxed code; a call through a reference
  that the sandboxed code made to it fails closed (qore#8010).
- `nullptr` (no Qore thread, the innermost frame is not a builtin's, the builtin was not called by Qore code as
  above, or the frame records no Program) is unknown code: refuse what a sandboxed caller would be refused.
- The answer is meaningful only in the C++ body of the builtin variant that the library called: other module C++ code
  that runs inside a builtin (a module call reference that `call_function()` or `sort()` runs, a private-data hook)
  gets that outer builtin's call site.  A builtin destructor's call site is whatever code released the last
  reference, so a destructor must not decide by it.
- The Program is not referenced: it is valid during the call; a module that keeps it takes a reference of its own
  during the call.

The same frame reading backs the library's own checks, which share `qore_innermost_builtin_frame()` in
`lib/thread.cpp`: `qore_builtin_caller_program()`, `qore_builtin_caller_is_sandboxed()`,
`qore_builtin_caller_is_restricted()`, `qore_builtin_caller_is_library_code()` and
`qore_innermost_frame_is_builtin()`; `thread_capability_call_refusal()` and the call-site API share the test that the
frame below a builtin's is the calling code's (`qore_frame_called_by_code()`).

A Program also keeps the sandbox of the code that created it or added code to it, which governs its code together
with its own manager; `QoreSandboxManagerHelper(QoreProgram*)` returns only its own manager, and
`qore_program_get_creator_sandbox()` (`_QORE_HAS_PROGRAM_CREATOR_SANDBOX`) returns both managers of the creating code
(the governing one and the policy one, each referenced or `nullptr`).  A module that decides whether a Program's code
is sandboxed checks all three.  The teardown of a Program releases all of its managers as its last step
(`releaseSandboxManagers()` after `del()`): the statements, expressions, defines, constants and variables of the
Program and the errors of the modules that it failed to load can hold the last reference to an object, whose destructor
then runs in the teardown and must find the sandboxes of the Program, and so must a module that asks while its data in
the Program is released.  The caller holds a reference to the Program.
A module that finds no manager that restricts the Program then asks `qore_program_lost_sandbox()`
(`_QORE_HAS_PROGRAM_LOST_SANDBOX`): it returns true for a Program that lost its own manager, also while it has one of
its creator, or the managers of its creator. Such a Program must not be taken for one that no sandbox restricts; a
living Program whose host removed its manager counts as sandboxed until it gets another one.
`examples/test/module-cpp-api/call-site-program/` covers both.

#### Process-wide registries

A registry that a module keeps in a static class member or a module variable (callbacks, hooks, handlers, listeners,
loggers, plugins) is shared by every Program in the process: a module from the module path is loaded once, and what
the registry holds runs or is used later for every caller, with that caller's data (connection settings, records,
requests).  A functional-domain tag on the registration method is not enough: it stops only a Program that has the
matching `PO_NO_*` option, and a sandboxed Program need not have it.

The rule (issue #6743, qore#7745): such a registry refuses registration, replacement and removal by code that is
restricted or acts for restricted code, with `SANDBOX-REGISTRATION-ERROR`, and refuses code that a trusted (governed)
sandbox governs values that would carry that sandbox to every later user:

- Qore code calls `SandboxManager::checkProcessWideRegistrationOf(<what>, <value>)` first in each method that changes
  the registry, with the value that it registers (a list or hash for several; no value for a removal or a setting that
  stores no code or object); where the registration is only a side effect of an operation that the caller may perform
  (a server setting its logger on the process-wide controller), it leaves the registration out when
  `SandboxManager::isProcessWideRegistrationAllowedFor(<value>)` returns `False`, instead of refusing the operation;
- C++ code calls `qore_check_process_wide_registration_of(<what>, <values>, <count>, xsink)`
  (`QORE_HAVE_CHECK_PROCESS_WIDE_REGISTRATION_OF`).

Restricted code (`qore_caller_is_restricted()`, fails closed) is refused whatever it registers, and so is code that a
sandbox with an isolation domain governs (the admission rule of `callDetached()`), also for a setting with no value.  Code that a trusted
(governed) sandbox governs is refused a value (also in lists and hashes and in the members of objects at every access
level, walked with a visited set and bounds that fail closed) that records
the provenance of a sandbox or the restrictions of the code that created it, or that runs the code of a sandboxed
Program (an object of one of its classes, its closure, function or method, or a `Reflection::Class` that describes one
of its classes, through `qore_register_sandbox_held_class_descriptor()`): a manager reaches the later users of such a value
through its provenance, which can be left out, or through the Program of its code, which cannot.  Such code creates
the objects and callbacks of library code that it registers in `SandboxManager::callDetached()`
(`qore_sandbox_call_detached()`): the code still runs governed (interrupts, limits, accounting), but the objects and
call references created while it runs do not record the managers that governed the caller when it was entered
(`QoreSandboxDetachHelper`, applied in `qore_capture_sandbox_provenance()` only for a creation that found a manager);
restricted provenance is never left out, and `callDetached()` is refused under a manager with an isolation domain.
The check runs when the value is registered; a later change through a reference that the caller kept is checked by
the registered-object rule below (qore#7882).  The owner of an object created there at tenant isolation (qore#6842) is the context
that the creation would have recorded without the call: `qore_object_private::setCreatorOwnership()` is the one place where the owner and the
provenance differ, also for an object that takes the owner of the object in whose method it is created.

The value check walks the value: the elements of lists and hashes, the members of objects at every access level
(`qore_object_private::getMemberValuesForCheck()`), the values that closures captured
(`QoreClosureBase::getCapturedValuesForCheck()`), the callbacks of capabilities, the objects of every kind of method
reference (`RunTimeObjectMethodReferenceNode`, `RunTimeResolvedMethodReferenceNode`, `MethodCallReferenceNode`), the
value of a pseudo-method reference (`RunTimePseudoMethodReferenceNode`) and the private data of builtin classes.  It cannot see into private data, so the private data of a builtin class is
judged by the rule that the class declares, and refused without one (fails closed, also for a class added later):

- a builtin class whose private data holds no Qore objects, closures or call references (scalar values only: plain
  strings, binary data and numbers, and C++ state) declares it with the qpp class flag `noQoreValues`
  (`qore_class_set_private_data_value_free()`); declare it only after reading the private data type, not its API: a
  class that holds such a value only in an option or a cache holds one, and a class that keeps a reference to
  another object (a stream over a stream, a transform's callback, a `File` or a `Socket` with its event queue) holds
  one
- a builtin class whose private data holds Qore values may register a visitor with the qpp class property
  `values_visitor=<function>` (`qore_class_set_private_data_visitor()`): it gives the values under the class's own
  lock, and nullptr if they cannot be read safely now, and each value is checked.  A visitor only makes the values
  readable for the checks of code that no sandbox governs, which check them and do not mark what they hold: whether
  an object of the class may be held by a registered object is a separate decision per class, declared with the qpp
  class flag `registrable` (`qore_class_set_private_data_registrable()`) after a review of the class (qore#6948).
  Without it, code that a sandbox governs cannot register an object of the class, and the marking walk of a
  registration does not read its private data, as for a class with no rule
- the private data of any other class makes its object refused to code that a sandbox governs, with an exception
  that names the class and says that its private data cannot be walked;
  `examples/test/runner/test_private_data_rules.py` lists those classes with the reason and fails for any other class
  without a rule.  A registration of code that no sandbox governs refuses such an object too, and every object that
  reaches one, so a class that loggers, servers or clients keep needs a rule (qore#9868)

A call reference of a class that a module derives from `ResolvedCallReferenceNode` (a function of another language that
Qore code can call) names the values that it holds in the same way: the module registers a visitor for the exact class
with `qore_call_reference_set_values_visitor()` (`QORE_HAVE_CALL_REFERENCE_VALUE_CHECK`) in its initialization, and
the checks of code that no sandbox governs, and of a publication, check each value.  The visitor follows the rules of
a visitor of private data; the marking walk does not read its values.  Code that a sandbox governs cannot register a
call reference of a module's class at all.  `examples/test/module-cpp-api/call-reference-values/` covers it.

The poll operation classes share one visitor, `qore_poll_operation_check_values()` (`lib/QorePollOperationValues.cpp`,
qore#9732), so that host code can register an object that reaches a running `HttpServer`.  They are not registrable.
Their methods that store or remove a value (a stream queue, a listener, a callback, another operation) check it against
a registered object: with `QoreRegisteredStore`, or with the write of the member that keeps it (`setMemberValue()`;
category `members` of `examples/test/runner/registered-store-setters.txt`), before any other state changes, and what is
replaced or removed is released after the locks and the pin, as a destructor can use the operation or register it.
`abort()` is not refused, as the async I/O controller calls it in the sandbox of the code that submitted the operation.
`Http2PollOperationBase::registerStreamQueue()` and `registerStreamFrameState()` do not check yet: the queue that a
handler gives for its request body is registered in the sandbox of the handler (qore#9767).  The visitor
judges the C++ operation, not the class, as a `SocketPollOperation` object holds one of many operation types:

- an operation that holds Qore values derives from the internal class `QorePollOperationValues` as well and gives them
  in `getValuesForCheck()`; the public operation classes do not change, as binary modules derive from them.  Each value
  is read under the lock that protects it, taken with `QorePollOperationValueLock`, which reports the lock as busy
  instead of waiting when the check must not wait; references are released after the locks.  A field that only the I/O
  thread uses, without a lock, is not read: it must hold no value but data received from the network, or the operation
  must be refused.  The object of a stream is held in a `PollOperationStreamObject`, which has a lock for this
- an operation that holds only its socket, strings, binary data, numbers and C++ state is listed by its exact type in
  `poll_operation_holds_socket_only()`, after its members were read
- any other type is refused, also a type that a binary module derives from a listed one
- the contents of a queue are read with its object by the rule of `Queue`.  `Http3ServerPollOperation` keeps the
  objects in members and registers the queues without them: a registration whose object is not in the member is
  reported as busy, except for a queue that has been deleted, which has no values.  The visitor gives all objects that
  the members have, as one can be stored after the walk has read the members and before its queue is registered.  A
  check that must not wait reports it as busy as long as a stream or session queue is registered, so repeating such a
  check does not help while the connection has one

The visitor of `Socket`, `qore_socket_check_values()`, gives the event and warning queues' values and their arguments,
and the values in the queues that `Socket::registerQuicDatagramQueue()`, `registerQuicConnectStreamQueue()` and
`registerQuicConnectStreamFrameState()` give to a QUIC session of the socket (qore#9742;
`qore_socket_private::getQuicValuesForCheck()`):

- the sessions are read with the lock of the socket's sessions held and without a reference to one, as the last
  reference would destroy the session, with the values in its queues, in the checking thread.  The locks of a session's
  queues are taken after it; the session's own lock is not taken, and no thread waits for it with the lock of the
  socket's sessions held, as code can run under it.  A check that must not wait tries each lock and reports a
  held one as busy: a publication that reaches the socket of a busy HTTP/3 server can get
  `SANDBOX-REGISTRATION-BUSY` and be repeated
- a session releases a queue or a frame state that is replaced or ended after its own lock and that of its queues
  (`EndedQuicConsumer`, `QuicSessionMutex::releaseUnlocked()`), as the destructor of a value in it can run any code
- the streams that an HTTP/2 or QUIC session sends are not given: a session accepts only streams that an I/O thread can
  read, and those of the library hold no Qore values (`qore_input_stream_holds_no_values()`, which has the list;
  `PipeInputStream` is not in it, as a session does not accept it).  A socket is refused while a session of it sends a
  stream of any other class, which only a binary module can have.  **A new stream class of the library whose
  `isIoThreadSafe()` returns true must be added to that list, and may be only if it holds no values**

Two gaps remain:

- an operation that keeps a socket without its object (the listening socket of `HttpAcceptPollOperationBase` once the
  inner accept operation is gone, for example) gives the values of the socket, but the `Socket` object itself is not
  judged, so code that kept that object can still change the socket
- the operations of the blocking stream methods of `Socket` are in neither list, so they are refused

A running server also reaches a `Channel` (the event channel of an SSE stream): its visitor,
`qore_channel_check_values()`, gives the values sent and not yet received, and it is not registrable either.  Its
methods that store a value, and the send case of `channel_select()`, check it by the rule of `Queue`.  A method that can
wait before it stores, as `Channel::send()`, `Queue::push()` and `Queue::insert()`, does not pin the object, as every
registration would read the value recorded on the pin as contents of the object while the method waits, also if it is
never stored: it tests the mark with `QoreStoredValueCheck` under the lock of the values right before the store, after
every wait.

The client operations of HTTP/1, HTTP/2, HTTP/3, WebSocket and ping have the same visitor (qore#9868), so that host
code can register an object that reaches a connection manager with live connections, such as a logger whose appender
sends its events over HTTP:

- the actions that complete a request implement `QoreAsyncActionValues`: they give the promise, channel, queue and
  notifier objects of the request.  An action with an event sink, or of another type, is refused.  An action's lock is
  held while credit is given to the HTTP/2 or QUIC session, whose callbacks take the locks of the streams, so the
  visitor never takes it with a stream lock held: it takes references to the actions under the stream lock
  (`QoreAsyncActionCheckRefs`), reads them after the lock is released, and releases the references on a worker, as the
  last one can run a destructor
- `AbstractHttpPollConnection` and `HttpClientConnectionBase` have a visitor of their own,
  `qore_http_poll_connection_check_values()`, which gives the objects of the ready notifiers that are registered.  They
  are recorded in the connection's link under a lock under which nothing else is locked and no code runs
- `HttpClientConnectionManagerBase` and `EventNotifier` hold no Qore values (`noQoreValues`); what a connection manager
  keeps in Qore members is checked with the members
- `AbstractConnectionPool`, the base of the REST client pools, gives the objects of the pool, the warning callback and
  its argument (`qore_connection_pool_check_values()`).  The pool creates, resets and destroys its objects without its
  lock, and releases replaced values after it, so the lock is held only for changes of the fields

A registration by host code waits for these locks, which are held only for the change of a field, so a request in
progress does not refuse it.  A publication, such as `AsyncIoController::setLogger()`, waits for no lock: it can be
refused with `SANDBOX-REGISTRATION-BUSY` while another thread uses the object, as with the locks of object members, and
can be repeated.  A connection that was opened by a call of sandboxed code records that sandbox, so an object that
reaches it, such as a logger that a tenant used first, is still refused.

The FTP operations, `PollPipeline` and `FilePollOperation` declare no rule yet and stay refused;
`test_private_data_rules.py` names them and fails for any other poll operation class without the rule.

The gap (qore#7882): a class whose private data holds Qore values and is not registrable (among them `Socket`,
`Datasource`, `DatasourcePool`, `HTTPClient`, `ThreadPool`, `Channel`, `Future`/`Promise`, the iterators and `Program`)
cannot be registered by code that a sandbox governs.  A registration of code that no
sandbox governs accepts such an object: it marks the object and does not mark what its private data holds, so a
change of that data by governed code that kept a reference to it is not checked.  The classes of them that have a
visitor (qore#6948) are read by the checks of host registrations, which refuse such an object if its private data
holds the code of a sandboxed Program or a value with sandbox provenance; only a reviewed `registrable` declaration
per class lets governed registrations accept them and the marking walk mark what they hold.

The reflection classes Type, Class and PseudoClass are value-free: their private data holds a type or a class and its
Program.  A Class object is judged by the class that it describes (the class descriptor); a Type object can name a
class of a sandboxed Program without that check, but runs no code of the class by itself.

The publication of a process-shared lazy value applies the same walk when code that a sandbox governs created the
value, detached or not, and when the host created it with a builder whose provenance records a sandbox (a closure
that governed code created) or whose code is the code of a sandboxed Program (also one created in `callDetached()`),
as such a builder runs governed whoever creates the value (qore#7838); a value that the host created with its own
builder is checked as before (the value, its lists and hashes and their objects and call references), so that the
host's values that hold a logger or a client keep publishing.

The no-value forms `SandboxManager::checkProcessWideRegistration()`, `isProcessWideRegistrationAllowed()` and
`qore_check_process_wide_registration()` decide with `qore_caller_is_sandboxed()` (any manager, also a trusted one,
also through a policy barrier or a system-policy capability; fails closed): a registry that cannot name the values that
it stores stays refused to code that any sandbox governs.  The initialization of library code is not refused, so registrations made in
a module's `init` closure or static initializers work whatever code loads the module first.  A registry that is an
object the caller can also create for itself (`YamlTagHandlerRegistry`) refuses only on the process-wide instance,
which it creates in its module's initialization, so that it carries no caller's sandbox.

A registry that tenants are meant to use may instead keep the entries of each isolation domain apart and use only the
caller's own, once isolation domains exist (qore#6536); until then it refuses.  A module that raises its own
exception for this rule (`DataProvider`: `DATA-PROVIDER-CALLBACK-ERROR`, `DATA-PROVIDER-LISTENER-ERROR`) keeps it,
as do the registries, lookups, resolvers, serializers, codecs, schemas and type caches of the standard modules,
which raise `DATA-PROVIDER-REGISTRATION-DENIED` (qore#6747; see `examples/test/runner/test_shared_registry_checks.py`).
Those that name their values use the value-aware `DataProvider::checkSharedRegistrationOf()` (qore#7838): the
datasource serializer, deserializer and credential resolver and the table resolver of `SqlUtil`, the lookups of
`DbDataProviderBase`, `RestSchemaActionCodecs::registerCodec()`, `Hl7v2SchemaRegistry::registerSchema()`, and the
schemes and pending schemes of `ConnectionSchemeCache`, which run a registration of trusted governed code again in
`SandboxManager::callDetached()` (a module-private thread flag ends the re-run), as the rollback closure and the
module-init wrapper that the registry creates for it would otherwise record the sandbox; removals pass no value.
The initialization of a pending scheme that the lookup of such a caller runs (`ConnectionSchemeCache::runPendingInit()`)
runs detached in the same way, and what it registers is checked as that caller's registration; for restricted code
and under an isolation domain, which cannot detach, it runs as the deferred initialization of trusted code.
For any sandboxed caller, for code restricted from process control, and for any caller outside a module load (no
savepoint open on the thread: `ImplicitModuleTransaction::hasOpenSavepoint()`; this covers a lookup that restricted code
makes through a function of the host on a thread that it started, for which the nearest non-module Program is the
host's), it runs in a scope of `ImplicitModuleTransaction::keepRegistrations()`, so that its registrations leave no
rollback closure on the caller's thread, which would run when the caller ends the thread with an exception
(qore#9062).  Only the code of the `ConnectionProvider` module may open a scope, and the scope is a capability of a
token, not of the immediate caller: its initialization calls `ConnectionSchemeCache::initScopeOwner()`, which takes the
token that `ImplicitModuleTransaction::registerScopeOwner()` gives its Program and keeps it in a `private:internal`
member, and `keepRegistrations(token)` accepts only that token, from an immediate caller that is the code of a module
named `ConnectionProvider` in the Program that the token was given to.  The immediate caller alone does not suffice: a
public function of the module that calls code that its caller gives
(`ConnectionSchemeCache::publishStableRegistrySnapshot()` calls a publisher) makes the module's code the immediate
caller of a call reference to `keepRegistrations()`, so sandboxed and restricted code opened and kept a scope through
it in an earlier version; the relay cannot give the token.
`registerScopeOwner()` gives each Program a token at most once and refuses a restricted immediate caller; it keeps no
refusal, so restricted code, which can create Programs without bound, adds no entry to its process-wide table.  The
module asks only once, in `initScopeOwner()`, which its initialization calls before any other code can call the module's
code, and keeps the answer even when it is a refusal (`scope_token_asked`): as `registerScopeOwner()` keeps no refusal,
this flag is what makes a refused initialization final, which is defence in depth, as the initialization of the module
in the module path is not restricted whoever loads it (sandboxed and restricted loads, threads and closures included); a
relay of either through the module's code gets nothing (a relay is a call reference that restricted code created, which
makes the call restricted, and `initScopeOwner()` does not ask again); the token that other trusted code is given for
its own Program opens no scope, as that Program has no code of a module named `ConnectionProvider`; and a module named
`ConnectionProvider` that restricted code loads (a sandbox that may read a directory can load one by its path when no
module of that name is in the module path) is given none, as its initialization is restricted.  The other checks of the
chain that read the immediate caller cannot be relayed into a capability: `savepoint()`, `commit()` and `rollback()`
refuse code that a sandbox governs outside a scope whoever the immediate caller is, and in a scope they reach only the
closures that the end of the scope discards; and `add()` checks the call chain (`SandboxManager::isCallerRestricted()`)
and the code of the closure, which a relay does not hide.  This
holds wherever the module was loaded from: `SandboxManager::isImmediateCallerModule()`, which an earlier version used,
is True only for a library module, so with the module loaded from a path that the host prepended every sandboxed or
restricted lookup of a pending scheme was refused; and the restriction of the immediate caller is not checked when the
scope is opened, as the code of a module that is not library code is restricted on a thread that sandboxed code
started.  The scope is an object that the call holds in a local variable: it ends when the object is released, on every
path, in a destructor of a `DataProvider` class, which runs with cancellation and interrupts deferred, and ending it has
no check point (no loop, lock or wait) and raises no exception (no assertion): sandbox limits are not deferred in a
trusted destructor, so for them the absence of a check point is what counts.  So no scope outlives that call, also when
a cancellation, an interrupt or a sandbox limit is pending when the run ends (an `on_exit` call of the end was raised at
the loop of the end, and the thread's death then rolled the host's registration back); the transaction object keeps the
bases of the open scopes, and its destructor keeps the closures of a scope still open when the thread ends.  Sandboxed
code is refused the savepoints also in a scope, where only the trusted code that the scope runs (`getImmediateCaller()`
not restricted) reaches the closures added in it.  `ConnectionSchemeCache` calls the initialization directly: when the
run was called through a closure that module code created for the restricted caller, the host initialization's
registrations failed with `INVALID-FUNCTION-ACCESS` for a sandbox restricted by `PO_NO_PROCESS_CONTROL` (an engine
issue: such a closure records the caller's restrictions, and the trusted closure called inside it inherits them). The
caches that a module fills on the caller's thread keep `checkSharedRegistration()` / `mayRegisterShared()` (any
manager), with a comment at each, and so cache nothing for code that any sandbox governs (its value is returned to it
uncached): the `SqlUtil` table cache, the schema files that `Hl7v2SchemaRegistry::loadFile()` caches and the schemes
that a caller's loader gives `ConnectionSchemeCache::getSchemeImpl()`.

A registry that publishes a model of objects to every Program (types, fields, schemas) calls
`SandboxManager::freezePublishedObjects(value, class_paths)` (C++ `qore_freeze_published_objects()`) after it has
validated the value, outside of its lock and before it stores it, instead of `checkProcessWideRegistrationOf()`: it
registers the value with the same admission, without waiting for any lock (`SANDBOX-REGISTRATION-BUSY` is
retryable; a registry that publishes the value before it is reachable fails the registration instead, as DataProvider
does), and sets the shared mark on every object of the selected classes that the value reaches; a child that it
attaches later to a published object is published first (see `design/sandbox-published-objects.md`).

`examples/test/runner/process-wide-registries.txt` classifies the definitions of the library, its binary modules and the
standard modules that change or hand out a process-wide registry, with their kind (`entry`, `unchecked`, `getter`,
`reader`, `helper`, `gate`, `share`) and the class of the registry: `data-only`, `never-handed-out`,
`frozen-on-publish`, `copied-on-hand-out`, `shared-trusted-mutable`, or `handed-out-live:<g>` for a registry of the
group `<g>` (`a` to `f`, defined in the docstring of the test) that is not yet in one of the others, with `+code` when
it stores code.  A `shared-trusted-mutable` registry holds objects that trusted code creates and marks as shared objects
(`SandboxManager::shareObject()`) when it creates them, so that only trusted code changes, deletes, copies or
serializes them, while a getter hands them out live; whatever trusted code stores in them is published or marked at the
store (the process-wide data provider type cache and its entries).  The test enforces it: such a registry has a `share`
line (class `-`, naming the registry) whose definition calls `shareObject()`, where its objects are created, and each of
its `entry` and `unchecked` lines is a store that calls `shareObject()`, `freezePublishedObjects()`, a `share` line's
definition, a helper of the list that publishes, or another such store, or says `# stores no object` (a removal or a
lock) at the end of its line.  An `unchecked` line is
an entry that calls no check, with a comment at the end of the line that gives the reason or the issue (`# <reason>`);
a definition that calls a check or a listed helper itself is an `entry`, and the test fails for an `unchecked` line
whose definition does (one that the scan finds only through a followed gate may stay `unchecked`); a `reader` is a
public method of a registry's class that hands out nothing that the registry stores (plain data, a copy or a new
object); a line may name its registry when a class or file has more than one.  The lines of one registry agree: its
`entry`, `unchecked` and `getter` lines have one class, it has an `entry` or `unchecked` line, and a registry that is
handed out (not `data-only` or `never-handed-out`) has a `getter`.  An `entry` that the scan does not find may stay
listed only if it is the initializer of a static member (`Class::member`, which runs once, in the module's
initialization).

A getter that the list has by hand (one that makes no check, so that the scan cannot find it) carries the marker comment
`# process-wide registry getter (qore#8245)` (`//` instead of `#` in C++ and `.qpp` files) on the line directly above
the header of its definition or, for a documented definition, directly above its doc comment (`#!` or `//!` lines and
`/** ... */` blocks): a comment between a doc comment and its definition would detach the doc comment from the
definition (qpp reads a definition with its doc comment, and astparser ends a doc comment at another comment); the test
fails for a marked definition that the list does not have as a getter, for a listed getter without the marker, and for a
marker that is neither directly above a definition nor directly above its doc comment.  **A new getter of a registry
gets both the marker and a `getter` line**: dropping either one fails the test.
`test_process_wide_registry_inventory.py` scans `include`, `lib` and `modules/*/src` (`.cpp`, `.h`, `.hpp`, `.c`, `.mm`,
`.qpp`) and `qlib` (`.qm`, `.qc`) for every definition that calls a registration check (the publication counts as one:
`SandboxManager::freezePublishedObjects()` and `checkPublication()`, matched by name so that `DataProvider`'s wrappers of
the same names count too, and C++ `qore_freeze_published_objects()`, check the caller and the value as
`checkProcessWideRegistrationOf()` does before they mark anything), another check that refuses
sandboxed, restricted or untrusted callers or callers restricted from process control (the C++ caller checks such as
`qore_caller_is_restricted()`, `qore_caller_is_restricted_or_untrusted()` and `qore_check_process_control()`;
`SandboxManager::isSandboxed()`, `isRestricted()`, `isGoverned()` and `isUncontrolledApiAllowed()`; and the checks of
the functional domains in their first argument (`SandboxManager::isCallerRestricted()`, `isLentToRestricted()`, `Util`'s
`check_caller_domain_access()` and `check_creator_domain_access()`, `AbstractConnection::checkCallerClientDomains()`,
C++ `qore_caller_restricts_domain()` and `qore_caller_lent_to_restricts_domain()`) when that argument names
`DOM_PROCESS_CONTROL` (`QDOM_PROCESS`, `QDOM_ALL`) or no domain constant at all, such as a variable), a helper that the
list declares, or a gate of a standard module that
calls a registration check (whose callers are scanned like a helper's: such a gate hides none of its callers; a gate
that calls only another check, and a C++ gate, are not followed and hide theirs), or that calls
`qore_registered_object_hand_out()`; it fails for one that the list does not have and for such a call that it cannot
attribute to a definition (the scanner must then learn the construct).  It also lists the public methods of the Qore
class of a registry that is handed out which read a static that an entry changes and return a value that can hold an
object or code, which must be listed as getters or readers.

The scan has limits, which a reviewer of a change to a registry keeps in mind:
- it finds a registry only through its checks: a setter that makes no check is listed by hand as `unchecked`, and the
  getters of a registry that is not `data-only` are listed by hand (the test checks that they are still defined in
  their files); a C++ getter, or a getter in another class than its registry, is found by no scan;
- it recognizes only the checks that it names: not the checks of a functional domain other than process control
  (they guard what code may do with its own resources; a domain check whose domain is not a constant counts, and its
  definition is listed as a `gate`), the ownership and sharing checks of one object, the provenance checks of a value
  (`SandboxManager::isFromSandboxedProgram()`, ...) or the functions that return information about the caller; a domain
  check whose first argument names another domain does not count even if it also has a variable, as in
  `DOM_NETWORK | dom`, which may name process control;
- native code is trusted: a definition that only the C++ API reaches (the host or a binary module, such as
  `QoreModuleManager::addStandardModulePaths()`) makes no check and is not listed;
- it follows the callers of helpers and of the standard modules' gates that call a registration check, directly or
  through listed helpers, not those of other gates; a gate that a registry's code calls instead of a check must
  therefore be a helper;
- the list has definitions only: a registry that any code reads through a public static member of an exported class
  (no getter; the removed `AbstractDataProvider::ExtraExpressionImplementations` (qore#9497) and
  `AbstractConnection::post_processing` (qore#9491) were such members) cannot be listed, and is found only by a
  review;
- it matches calls by name (a C++ helper only in C++ code, a Qore one only in Qore code) and does not read the parser
  and scanner sources (`lib/parser.ypp`, `lib/scanner.lpp`, whose module path directives ask
  `QoreModuleManager::mayChangeModulePath()`), the files of the main directory or headers without a suffix;
- it reads code with a light parser, not a compiler: a call in a brace initializer of a C++ constructor's initializer
  list, in a C++20 `requires` clause or in an Objective-C method of a `.mm` file is reported as unattributable or
  given to the definition around it, and the reader scan sees only the static members whose type has no parentheses.

#### Objects that a registration accepted

A value-aware registration check (`qore_check_process_wide_registration_of()`, and so
`SandboxManager::checkProcessWideRegistrationOf()` and the `DataProvider` catalog's `checkRegistrationOf()`) marks
every object that its walk visited as **registered**, for code that a trusted (governed) sandbox governs once its
check has passed, and for code that no sandbox governs with no check
(`WG_REGISTERED`, a bit of `qore_object_private::write_gate` next to the shared mark `WG_SHARED` and the watched
bit `WG_WATCHED` of a data breakpoint; set with release ordering before the registry publishes the value, never
cleared; the member-write paths, also the scalar member store of compiled code, test `WG_MEMBER_WRITE` once, so a
shared, registered or watched object goes to the checked paths).
It is not the shared mark: library code takes the shared mark as the state of an object that trusted code shared or
published for every Program (both `AbstractDataProviderType::freeze()` and `AbstractDataField::freeze()` track their
own `frozen` flag separately from `WG_SHARED`, freezing a shared-but-not-yet-frozen object in its update scope and
recursively freezing its held types and fields), and a graph that the host registers can hold an object that governed
code created.  The mark is collected by the
same walker as the check (`QoreDetachedValueCheck` in its collecting mode), so the check and the mark cannot diverge;
the contents of a `Queue` are channel data, not part of the graph: they are checked, never marked.  A node that the
walk reaches first in a `Queue`'s contents is visited again, and its objects marked, when the walk reaches it outside
them (an object member, a hash, a list, a closure or call reference), so the order of the edges does not decide
what is marked; each node is walked at most twice, and every value that the walk reaches, a node reached again
included, counts toward the value bound of the walk (`QoreDetachedValueCheck::MaxSteps`), and every node toward
its node bound (`MaxNodes`, 1M).  `MaxSteps` (16M values, scalars included) is an absolute bound of the work of a
walk, independent of the limits of the calling code's sandbox; the walk's checkpoint, every 4096 values, applies it
together with those limits and the cancellation and interrupts of the thread (qore#6947), so that it costs nothing per
value.  The bound therefore has the granularity of the checkpoint: a walk that ends fewer than 4096 values past it,
before its next checkpoint, passes (up to 16,004,095 values), and so does the lower bound that a debug build's test
hook sets; an error that says that a walk visited more than 16000000 values is true of every walk that it stops.
16M is 16 times the largest walk of a real graph, the eager action set of a large REST schema (1,000,667
values, of which 118,340 graph nodes).  A walk that follows a reference to the storage that it designates (a host
publication's check and the marking walk, qore#9043) counts each hop of a chain of references as a value too, so the
chains, at most 256 hops each, are bounded with the values.  The walks and their bounds:

- the walks of `QoreDetachedValueCheck` (the check of a governed registration, its walk after the marks included; a
  publication, of host or governed code; the check of the value of a lazy build; the check of the contents of the
  queues that a checked marking walk reads, which shares the counts of that walk): the depth bound (256 levels), the
  node bound `MaxNodes`, the value bound `MaxSteps` and the checkpoint;
- the walks of `QoreRegisteredGraphMarker` (below), checked (the read on demand of a pending object for governed
  code) or not (a registration, a store in a registered object and the hand-out of a value of a registered object):
  the value bound `MaxSteps` and the checkpoint, and for a checked walk the node bound `MaxNodes` too; it keeps a work
  list rather than recursing, so it has no depth bound;
- the checks of a change of a registered object by governed code (`QoreRegisteredValueCheck`,
  `QoreRegisteredHeldCollector`): their own bound of 1M values and the depth bound (256 levels), with the checkpoint
  (every caller passes a sink);
- the shallow checks of one object or call reference (`hostSkipsBoundObject()`, `passesRegistrationTest()`,
  `qore_registered_object_is_detached()`) visit a few values and reach no checkpoint.

So no walk is left with only the checkpoint, and code that no sandbox limits cannot drive a walk past 16M values.
Each bound refuses a value with an error that names the limit that it exceeds and the limits of the walk
(`qore_value_limit_desc()` with `QoreValueLimit::Depth`, `Nodes` or `Values`, the one form of every limit of these
walks: rc 13 of the registration decision, the marker's `QRMR_TOO_DEEP`, `QRMR_TOO_MANY_NODES` and
`QRMR_TOO_MANY_VALUES`, the change checks; ex: "a value that holds too many graph nodes to be checked (the check follows
at most 256 levels of nesting below the value itself, visits at most 1000000 graph nodes (lists, hashes, objects,
closures and call references) and at most 16000000 values in all; ...)"). A stop at a checkpoint refuses the value: it
is not a C++ exception in the walk, the decision returns the stopped code, and every caller raises it; nothing is
registered. A stop of the first walk of a governed registration comes before any mark; a stop of its walk after the
marks leaves the objects that the first walk marked pending (fails closed), and the next walk that reaches them reads
them.

A registration of code that no sandbox governs marks its graph with `QoreRegisteredGraphMarker`, which does not walk
a `Queue`'s contents at all (it checks them with the non-collecting walk), so the order does not arise there.  Every
walk of the marker, also one of code that no sandbox governs (a registration, a store in a registered object, the
hand-out of a value of a registered object such as `LazySharedValue::get()`), has the value bound `MaxSteps` at its
checkpoint, every 4096 values: such an operation on a value that holds more than 16M values (scalars included) is
refused with `SANDBOX-REGISTRATION-ERROR` (qore#6947).  The largest walk of the marker for a real graph in the tests
of the tree is the mark of the eager action set of a large REST schema by its publication (1,029,730 values), about a
sixteenth of the bound; the largest of a value made to be large is a store of 450,000 objects (1,350,007 values), and
the registrations, stores and hand-outs of the modules' graphs are far smaller.  An object that a walk
marked and read completely is done, and a later walk does not read it again; lists and hashes carry no mark, so a
walk reads every list and hash that it reaches each time: the hand-out of a value of a registered object walks the
lists and hashes of that value at each call (each `get()` of a registered `LazySharedValue` or `LazySharedMap`), at a
cost linear in their size, within the value bound.  A mark set by a check whose registration then fails for another
reason stays set (fails closed).

The rule (qore#7882), decided with the registration classification (`qore_registered_caller_decision()`), not the
restricted one of shared objects (qore#7879):

- code that no sandbox governs: unchanged; what it adds to a registered object (a member value, an appender, filter,
  layout, parent or queue) is marked, with the graph that the walk reaches from it
  (`qore_sandbox_collect_registered_graph()`), once the change has stored it
- code that a sandbox without an isolation domain governs, trusted (governed) or restricted: a **data** change passes only plain data
  (scalars, lists and hashes of them) and objects that are registered too, or constants of the whole process; an
  **attach** change (adding or replacing an object, code or a callback that the object uses) passes only an object
  that is registered too; a **removal** passes only if it drops no object, code or reference that the member held
  (plain data: scalars, NOTHING, NULL, and lists and hashes of only these): a removal inside a member's value (a key,
  an element, `pop`, `shift`, `extract`, `-=`, a slice) is a registered write of a copy of the member like a change,
  which `qore_registered_changes_check()` checks against the old value before it is committed; a removal of whole
  members has no copy to commit: it checks the values that it removes with the same function, with the object's
  lock held, before it removes them.  A slice of the members of an object of a class without a member write gate or
  accessors (`takeMembers()`) checks all the values first, and removes nothing if one is refused; a slice of an object
  of a class with a member write gate or accessors (`takeExternalMembers()`) is removed member by member, each one
  checked as it is taken (`takeMember()`), so the plain-data members removed before a refused one stay removed
  after the refusal; an object or code is never dropped.  A removal of a member held by accessors, a removal through a
  weak list or hash
  reference (`refuseRegisteredWeakWrite()`) or a reference, and the deletion of the object stay refused.  A weak
  reference is not a reference held to its target: dropping one prunes nothing that the drop rule sees, and its
  target stays as it is.  Such code registers a new value instead, which the registration checks in full
- code under an isolation domain: every change is refused; restricted code is refused every change of an object that
  is also shared, by the shared-object rule (`SHARED-OBJECT-ERROR`); consuming the values of a registered queue
  (`get()`, `pop()`) is its use and stays allowed
- a refusal raises `SANDBOX-REGISTRATION-ERROR` and changes nothing (fails closed); its message names the isolation
  domain only for code under one (decision -1); for trusted (governed) code it says that such code cannot remove or
  drop an object or code that a registered object holds (`raiseRegisteredChangeError()`); a change that the object's own
  class code makes in an update scope for it (`SandboxManager::updateSharedObject()`) is allowed, as for a shared
  object; the update computes the new state from the object itself, never from data that a caller gives, and a new
  scope needs a line in `examples/test/runner/shared-update-scopes.txt` with the class of what it writes (see
  `design/shared-update-scopes.md`)

The object that a registered callback is bound to (qore#7882): the marking walk of code that no sandbox governs (a
host registration, `qore_registered_mark_before_store()`, and the propagation of a host store into a registered
object, `LValueHelper::markRegisteredWrite()`) does not follow the edge from a call reference to the object that it is
bound to (the object of a method reference, the object of a closure created in a method) when
`QoreRegisteredGraphMarker::skipsBoundObject()` holds: the reference records no provenance, no origin restrictions,
and its code is not a sandboxed Program's (the test of `QoreDetachedValueCheck::checkCallReference()`); the object
passes the registration check's tests of the object itself (`qore_registered_object_is_detached()`), has no sandbox
owner, and was not created in a detached call (`qore_object_private::created_detached`, set from the `undetached`
context of its creation, and kept by a copy).  The other captured values and the callback of a bound callback are
still followed, each reference judged on its own.  A governed walk or a checked walk always follows the edge: a
registration of governed code accepts only references with no provenance, created in a detached call, and marks their
objects.  Of the callbacks, a registration of governed code accepts only those bound to no object (a function or a
static method) and closures built by code that no sandbox governs (qore#8245): `checkCallReference()` classifies each
call reference by its exact class (`qore_call_reference_registration_kind()`, a table of the library's classes in
`lib/CallReferenceNode.cpp`) before its provenance test, whoever created it, and fails closed: it refuses every kind
of method reference bound to an object (also a pseudo-method reference of an object, which is made as one) and every
class that the table does not have (a call reference class of a binary module, or one added without being
classified), as it cannot see what such a class calls (decision code 11, `SANDBOX-REGISTRATION-ERROR` naming the
remedy); this refuses the callables of the language modules of other repositories (the call reference classes of the
python, jni and javascript modules) for a governed registration.  It accepts a function or static method reference, a
closure, a pseudo-method reference whose value passes, and a bound callback or capability whose callback passes (a
holder whose callback `qore_get_call_reference_held_callback()` does not return is refused, and the guard test requires
a branch there for each holder class): the callback of a bound callback or of a system-policy or
trusted build capability (`SandboxManager::bindCall()`, `createSystemPolicyCall()`, `createTrustedBuildCall()`), of a
system thread capability (`createSystemThreadCall()`) and the code of the guard of a thread capability
(`get_thread_capability()`) are returned by `qore_get_call_reference_held_callback()` and judged by the same rule, so
no wrapper launders a bound object; the marking walk follows them too.  The classification lists every class that
derives from `AbstractCallReferenceNode` in `include/`, `lib/` and `modules/*/src`, in the table or in a
`// call-reference-kind refused|not-a-value:` line next to it, which `examples/test/runner/test_call_reference_kinds.py`
enforces.  The rule covers the value anywhere: a host object whose member holds a bound method reference, a closure
built in `callDetached()` that captured one, a detached-created bound method reference planted inside a host closure's
graph, and any unknown call-reference class (even inside a host closure) are refused as well; inside a closure built by
trusted code outside `callDetached()`, a bound method reference that trusted code also created outside `callDetached()`
is admitted as trusted code's choice (`trusted_capture_depth`).  A closure built by code that no sandbox governs is
accepted also when it is bound to the object of the method that built it (`QoreObjectClosureNode`), while `\o.m()` of
the same object is refused: the closure runs only code that trusted code wrote, and its bound object is checked as its
captured values are (the decided rule of step 4).  The value that the builder of a process-shared lazy value that
governed code created returns (`created_by_sandboxed`) is checked by the same rule before it is published
(`lazy_shared_check_value()`; the commit's own publication is the trusted build's, which makes no decision of its
caller), as every caller of `get()` reaches it; a lazy value that the host created is not governed.  The Program that
a capability enters for its callback (the creator of a system-policy capability, or the Program of the thread of a
system thread capability) is not judged by the check.  The object of a host callback, and what it holds, are the host's (a server's application object bound to its
signal handler); a host that hands it to governed code is responsible for it, as for references (qore#8185).  A call
reference created in a detached call is marked in the provenance side table (`qore_call_reference_created_detached()`,
a set next to the provenance contexts, erased with them), so the object that it is bound to is followed whatever its
own marks (the object of the host that the host gave the tenant).  A copy takes the provenance and owner of its source
(`setCopyProvenance()`); a copy that code that a sandbox governs makes, whose own creation recorded a context or an
owner, is marked `created_detached` too, so that a copy of an object of the host is not the host's own.  Condition (b)
decides on its own for an object that host or trusted code creates while it serves the tenant (it records the tenant's
provenance, has no owner and was not created in a detached call); a test shows it with a debug hook
(`dbg_registration_ignore_object_test()`).  It also refuses the skip for an object that records the restrictions of
its creator for its builtin methods (`builtin_origin`), which no test isolates.  Condition (c) does not decide on its
own: an owner is set only for a creation that recorded provenance or was detached (`setCreatorOwnership()`), and
`SandboxManager::transferObjectToCaller()` transfers only an object created while the sandboxed caller was served,
which records its provenance; the test stays, as it is cheap and fails safe.  A governed walk still follows bound
objects, also the hand-out walk (`qore_registered_object_hand_out()`, governed for code that a sandbox governs):
governed code that reads a registered value that holds a host callback marks that callback's object then (it fails
safe; a server whose host callback is reachable from a registered value it hands out to tenants gets its object
marked).  `QORE_REGISTERED_MARK_TRACE` (`1` or `stderr`, or a file name) logs each object that a marking walk marks,
with its class, the registration or change and the member path, for the audit of the roots of a process; it is read
once at startup, the walk tests one static pointer when it is off, and it records strings only.  A file is opened with
`O_CREAT | O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK` and mode 0600, then `fdopen()`; a symbolic link
(also `/dev/stderr` and `/dev/fd/N`: only `1` and `stderr` log to the standard error output) and anything but a
regular file (a FIFO, a device) are refused, and `O_NONBLOCK` is cleared for the appends to a regular file, so that a
FIFO cannot block the initialization of the library.  An existing file keeps its owner and mode and must be protected
by the host, as the log names the classes and members of the host: a warning is printed for a file that another user
owns, one for read access and one for write access of its group or others.  No Qore API reads the log.  Child
processes inherit the environment variable, and log to the same file.  The release of a call reference makes two
relaxed loads to find whether it has an entry in the provenance registry (the counts of the provenance contexts and of
the detached set).

Where it is enforced:

- **Qore classes** (qlib registry entries, `DataProvider` types and fields, the objects of an `AbstractTable` or a
  REST client once they are marked): the generic member-write paths of `qore_object_private`.  An lvalue that writes a
  member of a registered object for trusted (governed) code works on a copy of the member value
  (`LValueHelper::RegisteredMemberWrite`), which `~LValueHelper()` commits with the object's lock still held only if
  the new value passes; merges are checked with the merged hash; member removal, deletion (also with
  Reflection's `DestructorMethod::call()`) are refused; the C++ member-write API (`QoreObject::setValue()`,
  `setInternalMemberValue()`, `setMemberValue()`) applies the same rule.  A `checkChange()` of a class
  (`AbstractDataProviderType`, `AbstractDataField`) stays for clarity, but the core rule is the enforcement: a
  subclass cannot bypass it
- **builtin classes**: each mutator calls `qore_check_registered_object_change(self, QRCK_DATA | QRCK_ATTACH, values,
  count, what, xsink)` (`QORE_HAVE_REGISTERED_OBJECT_CHECK`) first, before it changes any C++ state; a mutator that
  also writes a member writes it before it changes its C++ state, so that a refused write leaves nothing behind (no
  C++ pointer to an object that no member keeps).  A getter of a registered object that hands out a child that the
  walk did not reach marks it (`qore_registered_object_hand_out()`); prefer extending the class's private-data
  visitor so that the walk reaches it.  A module-lifetime singleton object that code uses as data (the predefined
  logger levels) is marked with `qore_mark_process_constant_object()`

The builtin classes whose objects can be registered and their mutators:

| Class | Data changes | Attach changes and removals |
|---|---|---|
| `Logger` | `setLevel()`, `incLevel()`, `decLevel()`, `setAdditivity()` | `setParent()`, `addAppender()`, `removeAppender()`, `removeAllAppenders()` |
| `LoggerAppender` | `open()`, `close()` | `setQueue()`, `addFilter()`, `removeFilter()`, `removeAllFilters()` |
| `LoggerAppenderWithLayout` | - | `setLayout()` |
| `LoggerAppenderFile` | `setFileName()`, `openFile()`, `closeFile()`, `closeFileStatic()`, `reopen()`, `setLifecycleMarkers()`, `writeLifecycleMarker()` | - |
| `LoggerAppenderQueue` | the event data of `push()` | the appender of `push()` |
| `LoggerPattern`, `LoggerLayoutPattern` | `setPattern()` | - |
| `Queue` | `push()`, `insert()`, `clear()`, `setError()`, `clearError()` | - |
| `File`, `ReadOnlyFile` | `close()`, `setEncoding()`, `setEncodingErrors()`, `setPos()`, `setCharset()`, `setTerminalAttributes()` (`check_system_object_change()`), the argument of `setEventQueue()` | `open()`, `open2()` (`check_system_object_attach()`), `setEventQueue()`, `redirect()` |
| `LazySharedValue`, `LazySharedMap` | - | - (no mutators; a value built later is marked when `get()` hands it out) |

Use is not a change: the methods that write to or read from a registered object, or consume what it holds, check
nothing, as for any object: `File::write*()`, `printf()`, `vprintf()`, `sync()` and the read methods,
`StringOutputStream`/`BinaryOutputStream` `write()`/`close()`, `Digest` `update()`/`reset()`, `Queue` `get()`/`pop()`,
logging through a `Logger`.  `File::chown()`, `lock()` and `lockBlocking()` are left to the filesystem sandbox,
which decides them for every file (`check_system_object_only()`).

The order of a change: the check first (`qore_check_registered_object_change()`), then the member write that holds
the reference to what is attached, then the C++ state that uses it, so that a refused write leaves nothing behind;
what host code attaches is marked by that member write, and the appender of a `LoggerAppenderQueue` event, which is
not graph state, is never marked.  The setters of the logger classes make that member write with their own
lock held, which no walk may run with (a destructor that a walk runs can log to the same logger): they mark what
they store with `qore_registered_object_mark_store()` before they take the lock (the new value, and for the appender
and filter lists the objects that the list holds already), test `qore_object_is_registered()` again with the lock
held and start again if the object was registered meanwhile, so that the walk of the member write finds only objects
that are marked and read already.  A residual window remains: a registration of the logger or appender by host
code that lands after that test, while the setter holds its lock, fails (its visitor finds the lock held) and leaves
the object pending; for host code, the member write then walks with the setter's lock held (its marking walk), while
governed code is refused with the error of a pending object (the C++ member-write API reads no pending object); a
destructor that such a walk runs, if it releases a last reference that another
thread replaced meanwhile, runs with that lock held.  It needs host code that registers a logger while it changes the
logger's appenders, filters or layout concurrently.  They decide the refusals that they can (`Appender already exists`, `Appender is
opened`) before the mark, so that a refused change marks nothing; only a change that another thread makes between
the mark and the lock (adding the same appender, opening the appender) leaves the value marked (over-marking, which
fails closed).  A method that keeps an attached object only in its private data
(`ReadOnlyFile::setEventQueue()`, for the event queue and its argument) marks it with
`qore_registered_object_mark_store()` before it stores it, and again if the object was registered meanwhile.  The
builtin classes whose methods store values given by their caller in private data with no member write: `File` and
`ReadOnlyFile` (the event queue and argument, as above), `Queue` (its contents, which are channel data, not part of
the graph) and `LazySharedValue`/`LazySharedMap` (the values built, which a getter marks when it hands them out); the
`setEventQueue()` methods of `Socket`, `FtpClient`, `Datasource` and `DatasourcePool` store their arguments in private
data with no visitor, which the governed registration check refuses (see the gap of the visitors above).

Further rules of the generic path:

- a change that drops an object or code that the member held (overwriting it with plain data or NOTHING, `-=`,
  `extract`, `splice`, a container element) is an attach-class change: refused to governed code unless the new value
  is itself a registered object; plain data to plain data is a data change.  The values of one change (all the
  members of a merge, all the values of a builtin mutator) are checked as data in one check that visits each list
  and hash once, is bounded as the value of a registration is (one bound for all the new values), and stops at the
  caller's limits
  and at a cancellation of the thread, which then raise their own error; a merge is checked once, with the object's
  write lock under which it is made, reading each member's old value from the storage that the merge writes it to
  (the internal data of a class for its private:internal member).  The drop rule compares each member's old value
  with its own new value (a merge writes its members one at a time and keeps those that it wrote when a later one
  fails, so moving an object from one member to another is refused as a drop); a member whose new value is its old
  value is unchanged; the old values and the new values are each bounded as the value of a registration is (a list
  that the old values of several changed members share is counted for each of them, which fails closed beyond the
  bound); only strong references count as holding an object: a change that replaces a strong reference with a weak
  one drops it.  A governed write whose path goes from a member of a registered object through a weak list or hash
  reference (which would change the target container in place, before the check) is refused before anything is
  written, as a write through a reference is
- a registered object is accepted as a value only if it also passes the registration check's tests of the object
  itself (no sandbox provenance, no code of a sandboxed Program): the graph of a host registration can hold an object
  that governed code created
- every registration marks its graph, also a registration of code that no sandbox governs (with no check); for
  governed code the walked objects are marked first and the value is checked again, so that a change made between
  the walk and the mark is seen (a registration refused then leaves its objects marked); a registration of code that
  no sandbox governs marks its graph with the marking walk (`QoreRegisteredGraphMarker`, below), each object as it is
  found, and is refused if the graph cannot be marked in full (fails closed: what an object holds cannot be read
  now); an object whose builtin private data has no rule is marked, and what the private data holds is not reached
- the shared and registered state is decided again once the object's lock is held, as the registration's second
  walk takes it too.  What host code adds to a registered object (a member write, the C++ member-write API, a merge)
  is marked in full **before it is stored**, by the marking walk (`QoreRegisteredGraphMarker`, through
  `QoreRegisteredMarkWalk`), which a hand-out (`qore_registered_object_hand_out()`), a store into private data
  (`qore_registered_object_mark_store()`) and a registration of host code use too.  The walk has an explicit work list
  and no limit of depth or size: each object that it finds is marked (`WG_REGISTERED` with
  `WG_REGISTERED_PENDING`) before what it holds is read (mark-first), so that a change that governed code makes to
  it from then on is checked, and the pending bits of the objects that it read are cleared only once it has marked
  the whole graph: an object counts as registered and done only when everything below it is done too, and another
  walk that reaches a pending object reads it again rather than taking it as done.  A governed registration marks
  the objects of its first walk pending and checks the value again; an object that the second walk finds that the
  first did not (attached meanwhile) is marked pending too and the value checked again, until a walk finds only
  objects that were marked before it read them (refused after 8 more walks); only then are the objects done, and a
  refused registration leaves them pending.  The change is made only if the
  walk finishes; otherwise it is refused with `SANDBOX-REGISTRATION-ERROR` ("was not made"), which names the class
  and the reason:
  - the thread holds the lock of an object of the value itself, or of a variable that a closure of it captured
  - the private data of an object cannot be read now: its visitor does not wait for a lock that another thread holds
    and calls `qore_private_data_values_busy()` ("busy": the store was not made and can be made again).  No visitor of
    this repository does so now; a new visitor that try-locks must be listed here.  A host should not store an object
    that a tenant can keep locked into a registered graph.  Refused for good, not busy: the private data of an
    `AbstractPollableIoObjectBase` that is not a `File`, and a `Logger` with an appender or parent that was deleted.
    The visitors that wait for their lock: `Queue`, `LazySharedValue`, `LazySharedMap` and the event argument of `File`
    (all held only briefly, with no Qore code run), and those of logger_bin (qore#8061): `Logger`, `LoggerAppender` and
    its subclasses, `LoggerEvent` and `LoggerPattern`/`LoggerLayoutPattern` each read their fields with a small lock of
    their own (`values_m`; the pattern's `m`), not with the lock that their setters hold while Qore code runs: a setter
    writes the internal member that holds a new value first (which marks the value if the object is registered), then
    changes the field with that lock held, calling no Qore code and releasing nothing with it held (displaced values
    are released after it; the fields are `QoreLoggerVisitedField`s, which have no assignment and change only through
    `exchange()` and `update()`, which take the lock, so that a write without it does not compile; the fields that no
    setter changes are `const`); a pattern has no internal member, as it holds plain data only (strings, numbers and
    hashes of them), which needs no mark; in debug builds `Qore::Logger::dbg_logger_values_busy()` makes one refuse as
    busy, for the tests of the walks.
    `File` does not refuse: its visitor reads the event argument with a small lock of its
    own (`qore_qf_private::event_m`), taken only briefly and never across I/O, not with the lock that a read holds
    while it blocks; it also gives the values that its event queue holds, which only the file reaches (qore#7848),
    with the queue's lock, which a queue holds only briefly (it releases values with it released)
  - an allocation failure
  - a cancellation or an interrupt of the thread
  - the two refusals of the lvalue write below: "changed meanwhile" and "busy".
  The objects that a failed walk marked stay marked, with the pending bit (over-marking), and the next walk that
  reaches them reads them; an object that holds nothing that the walk reads (no members, and private data whose
  contents the walk does not read, such as a `Queue`'s) is marked done at once, with its read lock held
  (`qore_object_private::markRegisteredIfNothingToRead()`), so that it never stays pending.  Code that a sandbox
  governs cannot use such an object as a registered object (attach it
  to a registered object, store it in one: the registered-value check refuses an object whose contents are still to
  be read as one that is not registered).  Such an object used as a value of a governed change (stored in another
  registered object by a builtin method, `qore_check_registered_object_change()` with the object values of the change
  and `qore_registered_object_mark_store()`) is read first, with a walk that the governed caller's sandbox limits stop
  (`qore_object_private::completePendingForGoverned()`) and that
  applies the tests of a governed registration to every object that it marks or reads (no sandbox provenance, no code
  of a sandboxed Program, no reference, private data that can be walked, and the contents of a queue in full;
  `QRMR_NOT_DETACHED` or `QRMR_NO_RULE` otherwise), bounded as a registration is (one bound of values for the whole
  read, queue contents included) and stopped by the caller's limits (like every walk that keeps the addresses of
  what it visited, it keeps a reference to each value that it read until it ends, so that no address is reused for a
  value that another thread stores meanwhile), so that governed code never registers an object or code that governed code created,
  whichever walk left the object pending (a failed host store, or a governed registration that was refused); the
  change is refused, with the reason, if that walk cannot finish, and the object
  stays pending until a store of host code that reaches it marks it.  That is the host's remedy: any store of
  host code whose walk reaches the object completes it, such as assigning the same value to the member that holds it
  again (`r.v = r.v`), or registering it again.  An object whose graph holds an object that is refused for good (the
  private data of an `AbstractPollableIoObjectBase` that is not a `File`, a `Logger` with a deleted appender or
  parent) cannot be completed by any walk, so it is never stored in another registered object by governed code.  A
  governed change of a pending object itself (a member write of an lvalue, a write gate, a merge, a builtin mutator
  of it, the C++ member-write API) does not read it (qore#8153): it is judged by the rules of a registered object
  with the object's lock held, as for an object that is done.  That cannot expose what the object holds that is not
  marked: every new value is checked (an object that is not marked, or that is pending, is refused as one that is
  not registered, so such an object is not stored elsewhere in the object, nor in another registered object), and
  the drop rule refuses the removal of any object or code that a member held unless a registered object replaces
  it (which only makes what the member held less reachable), which compares identities only and needs no mark.  What
  governed code could reach before the change (by reading the object's members) it still reaches; it reaches nothing
  more.  This applies to over-marked objects of the tenant too.  A host walk that reaches over-marked objects reads them
  again in full, so a tenant that makes walks fail can make later walks that reach the same graph re-read it; that cost
  is bounded by the graph that the tenant allocated, and paid per walk.  Everything that can refuse the change
  is decided before the walk (the shared and registered rules, the type of the member, the routing to a setter);
  what can still over-mark is a change that fails after the walk (an exception of the store itself, as tested with
  the debug hook `dbg_registration_store_fails()`, or a deletion of the object meanwhile) and a merge of host code
  that the merge refuses after the walk, which marks the values merged first, before the object's lock is taken:
  a member's type that rejects a merged value, an access check of a member, or a cancellation of the thread while
  the merge runs (each refuses the merge with the members merged before it changed, as for any merge; the objects of
  the values that it did not store stay marked).  The walk runs under a
  barrier of the sandbox limits for code that no sandbox governs: it is library work, not the caller's, so the
  sandbox call budget and memory limit of the governed code that called the host code do not stop it
  (`qore_check_cancel_no_limits()`); a cancellation or an interrupt of the thread still stops it, and its memory is
  bounded by what it marks: about 100 bytes for each object and 70 for each list or hash, plus 16 bytes for each
  value read while the thread holds a lock.  For code that a sandbox governs (a hand-out to it, a store into private
  data that it makes), the walk stops at the limits of its sandbox, so that governed code never gets an unbounded
  walk at the expense of the host.  Where the walk runs:
  - the C++ member-write API (`setValue()` and its relatives) and the merges: before the object's lock is taken,
    with the ordinary blocking locks; a change of an object that a registration accepted after the test before the
    lock releases the lock, walks, and decides again.  A merge whose lvalue holds a lock walks without waiting for a
    lock that another thread holds, and fails ("busy") for one; no AST, IR or JIT path that holds the lvalue's lock
    for a merge into a registered object was found (the IR releases it), so this is a fail-closed guard
  - a member write of an lvalue: the lvalue works on a copy of the member (`LValueHelper::RegisteredMemberWrite`),
    and the walk runs before the copy is committed, with the object's lock held: it takes no lock of an object or of
    a variable that a closure captured that another thread holds; for one that it would wait for, the object's lock
    is released while the thread waits for it, and taken again.  A plain assignment of the member (`o.m = v`), whose
    new value does not depend on the member's value, is then made whatever the member holds by then (a member that
    another thread removed meanwhile is created again).  Any other write is computed from the member's value (`+=`,
    `-=`, `push`, `splice`, `extract`, a write of an element or a key of the member's value, ...): if the member does
    not hold the value that the copy was made from any more, the write is refused ("changed meanwhile"), as it is not
    computed again (the operands are evaluated, but the path and the operation are not kept to be made again).  If the
    lvalue holds another lock than the object's, the walk cannot release it, and the write is refused ("busy"); no
    path that does so was found (the lvalue paths hand the lock of the object that they leave over, see
    `qore_object_lock_handoff_helper`).  Both refusals are races between writers of the same member, which the caller
    must serialize anyway; they leave the member as it was (the objects that the walk marked stay marked).  The
    values that this walk read are released once the lvalue's locks are, as their release can run a destructor.  The
    locks that it does wait for with the object's lock held: those of the private-data visitors that block, which are
    held only briefly with no Qore code run and no lock of an object waited for while they are held (the lock of a
    `LazySharedValue` or `LazySharedMap`, whose builder runs with it released, and which releases a value that it does
    not publish with it released; the lock of the storage of `MemberWriteProbe`)
  - a registration of host code and a hand-out: with no lock of an object held.
  A binary module that calls the C++ member-write API of a registered object must not hold a lock that a thread
  holding an object's lock, a private-data visitor or a destructor can wait for, nor the lock of an object of the
  value.  A reference that host code stores in a registered graph (a registration, an attach, a member of an object
  of the value), anywhere in it (an element of a list or a hash, a member of an object, a value that a closure
  captured, also nested), is followed by the walk of host code to the storage that it designates, which is
  registered and walked or, if it cannot be registered, refuses the change (qore#9043; see the captured variables
  below).  A weak reference to a list or a hash is not followed by any walk: the storage that it designates is not
  part of the graph, and whoever else holds that storage can change it.  Governed code cannot store either (the
  registration check and the change check refuse "a reference"); host code must not give a registered graph a weak
  list or hash reference to storage that governed code can reach.  The walk of host code (`checkWeakTargets()`) refuses
  a weak reference to a list or a hash that the value registered or written does not also hold through a strong
  reference, except one to what another member of the object written holds (`acceptWeakTargetsOfLockedObject()`) and
  one that the value replaced held already (`acceptWeakTargetsOfOriginal()`), which an assignment to the member must
  not drop; a write of an element counts as one that replaces the whole member.  A merge of members and a store of
  builtin code, which mark the values before they take the lock of the object, have the same rules
  (`qore_registered_mark_before_store()` with the object, `acceptWeakTargetsOfStore()`); the values are walked as they
  are stored, with the containers that weak references designate copied (`prepareMergeOperand()`).  A merge
  accepts the weak references that any of the members it replaces held, not only those of the member that gets the
  value.  The mark of a
  registered graph on the target is never an argument to accept it, as it stays when the target leaves the graph; the
  walk does not look for other registered values that hold the target.  Each weak reference to a list or a
  hash records whether it was made for code that a sandbox governs (`qore_weak_reference_by_sandbox()`), its copies keep
  the record, and one that is made from it takes it over (`LValueHelper::lockWeakAssignmentSource()`,
  `qore_rt_make_designated_weak_value()`): the walk of host code refuses it, whatever holds the target.  C++ code that
  makes such a weak reference from another one must pass the record on (qore#9599).  This includes a hash or a
  list that governed code supplied and host code keeps in a context of its own (a member of a host object, a global
  variable): if the governed code still holds a reference to it, or to an lvalue that holds it, storing a weak reference to
  that context in a registered graph exposes what the reference designates to changes that no registration check
  sees.  The same holds for weak list or hash references: a weak reference that host code stores anywhere in
  registered data, or that it hands out (stores outside the registered object, where governed code can reach it),
  gives governed code that reads it a path to write the target container in place, which no change check of the
  registered object sees, as a copy of the list or hash that holds it, and an iteration over that list or hash, keep
  the weak reference (only a write whose path goes from the registered object's own member through the weak
  reference is refused); storing or handing one out is the host's responsibility (qore#8185
  tracks closing these paths).  The refusal fails closed asymmetrically: a governed write through a member's weak
  reference into a registered object that the target holds (`o.w[0].data = ...`) is refused when the weak reference
  is locked, while the same write through the strong path (`o.v[0].data = ...`) follows that object's own rule.  A
  merge marks only what it stores: the values merged, before the lock is taken (the values for members held
  in external storage are marked by their setters); a merge in an update scope marks nothing, as the other changes
  made there.  The contents of a `Queue` are not read by these walks
- a member write gate or member accessor of a builtin class keeps its value outside the object's members: the core
  checks the value that it gets for trusted (governed) code, as a member write, and marks nothing for code that no
  sandbox governs; a gate or an accessor that stores the value in its private data calls
  `qore_registered_object_mark_store()` once it has decided to store it, before it takes the lock of its storage, and
  stores it only if that returns 0; as a registration can accept the object between the call and the store (and its
  visitor read the storage before the value is in it), the class reads `qore_object_is_registered()` before the call
  and again with the lock of its storage held, and if the object was registered meanwhile, releases the lock and
  calls it again (see the contract in `qore/QoreSharedObject.h`: for trusted (governed) code, the call checks the
  value with the rule for the data of a registered object instead of marking it, so a value stored in an object
  registered meanwhile is checked as any governed change of a registered object; with no lock shared with a foreign
  runtime, a second mark that
  fails makes the class remove the value again, or every getter hand values out through
  `qore_registered_object_hand_out()`); one that hands a stored value out marks it with
  `qore_registered_object_hand_out()`, with no lock of its storage held, and does not hand it out if that returns
  non-zero.  The contract covers only what the module stores or hands out itself: a change that a foreign runtime
  makes on its own (Java code that sets a field) is out of its scope; a class with no visitor needs no check under a
  lock if every getter that hands a stored value out marks it first, and with no lock shared with the foreign side,
  the class tests `qore_object_is_registered()` again after its store and calls `mark_store()` again on the stored
  value if the object was registered meanwhile; a static store (a static accessor gets a class and no object) has no
  registered owner and marks nothing, so its value is outside the registered graphs, as the public static members of
  classes are (qore#7938), until a registered object hands it out.  `ReadOnlyFile::setEventQueue()` follows the same
  contract for the event queue and its argument.  So a
  value that the gate rejects or does not store is not marked, and no walk runs with the storage locked.  No gate or
  accessor of this repository's builtin classes stores values (the gates and accessors are those of binary modules
  such as `jni`; the test module `cppapiuser`'s `MemberWriteProbe` shows the pattern).  A merge of governed code into
  a member held in external storage or stored by a gate is refused, as the core does not know the value that it
  replaces
- the known gap of module `jni` (qore#8022): its field setters store a Qore object or closure in a Java field as a
  Java wrapper, which no walk reaches; until the module follows the contract of
  `qore_registered_object_mark_store()` at its store (and calls `qore_registered_object_hand_out()` when a getter
  hands a stored value out), a Qore object or closure stored into a Java field of a registered graph is not marked
- the barrier of the walk for host code (`qore_check_cancel_no_limits()`) applies only when code that no sandbox
  governs runs under the sandbox budget of governed code; host code that governed code calls is judged as governed
  code (also inside `SandboxManager::callWithSystemPolicy()`), so that case is not reached by any test.  The test
  `qore/security/sandbox-registered-before-store.qtest` (`hostFromTenantTest`) checks that classification, so that a
  change that makes the barrier reachable fails a test and gets one of its own
- an update scope exempts a change only if no code that any sandbox governs, also trusted (governed) code, was
  entered since the scope opened (`qore_thread_sandboxed_entered_since(marker, QoreEnteredCode::GOVERNED)`).  Only a
  shared object opens a scope (qore#8934): the class code that writes a cache in a scope tests the shared mark only
  (a caller's data goes to
  the per-Program cache only for a shared object), so a scope for a registered object that is not shared let
  restricted readers store their own objects in it and change what every reader gets.  A registered object is not
  shared when restricted code created it and host code registered it, and also when host code created it without
  sharing it (a DataProvider type that is not frozen yet, which a registration reached through the graph of another
  value).  Library code that fills a cache of its own object, or freezes it, for its caller uses a scope when the
  object is shared and writes directly otherwise: `AbstractDataProviderType::freeze()`, `AbstractDataField::freeze()`,
  the caches of `DataProviderSandboxCheck`, `HashDataType`, `OpenApi3`, `Swagger` and `RestSchemaValidator`.  For a
  registered object that is not shared, code that a sandbox governs makes the write with the checks of a registered
  object (plain data passes, an object that no registration accepted is refused), and code under an isolation domain
  cannot make it at all.  DataProvider skips a cache write that these checks refuse (`Priv::write_unshared_cache()`):
  its caches only save work, so the caller uses what it computed, and a read does not fail.  `freeze()` is not a cache:
  its flag guards the object against changes, so a type or field that does not have it yet and whose flag these
  checks refuse is refused with `SANDBOX-REGISTRATION-ERROR` (one that has it is left as it is).  The schema modules
  refuse such a write (`update_shared_cache()`): a typed read of a schema document that restricted code built and
  host code registered fails closed with `SANDBOX-REGISTRATION-ERROR`
- a path that follows a reference that a member of a registered object holds is refused to governed code, and leaves
  the registered write for host code
- the variables that a registered closure captured (`ClosureVarValue`, qore#7937): a registration marks each captured
  variable (`ClosureVarValue::setRegistered()`, before the walk reads its value, so that no write slips between), and
  every later write to it, by a sibling closure, by the frame that created it or through a reference taken before the
  registration, is checked by the rule of a registered object's member (`LValueHelper::setRegisteredCellWrite()`,
  which `ClosureVarValue::getLValue()` calls, so that the interpreters and the JIT/AOT code, which all write through
  it, are covered): governed code can store plain data and registered objects but not an object or code that is not
  registered, nor drop one that the variable held; host code's new value is marked first and the write fails closed.
  A registered variable is never frame-exclusive (`frameExclusive()`), so the frame takes the lock as the closures do.
  A removal (`remove v`, `delete v`) is a write of NOTHING and is checked in `ClosureVarValue::remove()`: governed code
  removes plain data only, code under an isolation domain is refused, host code is not.  The two integer-add fast
  paths of `QoreIRInterpreter` decline a registered variable (the general path applies the caller's rule, which an
  isolation domain refuses even for an int), and
  `examples/test/runner/test_closure_var_value_writes.py` fails on any other write of a cell's value outside the primitives
  (`LocalVar.cpp`, `Variable.cpp`).  The lifecycle (`clearValue()`, `finalize()`, destruction) is not a write of
  attacker data and is not checked.  A write of host code over a weak reference is written like any other value: the
  new value is marked, and the containers that the write changed in place through weak list or hash references
  (`LValueHelper::recordCellWeakTarget()`) are walked with it (such a change cannot be undone if the walk then
  fails: the write fails closed with an exception, and the container keeps the change, unmarked); governed code is
  refused a write over a weak reference, and a write through a weak list or hash reference in the value of the
  variable, before anything is written (`LValueHelper::refuseRegisteredWeakWrite()`, as for the members of a
  registered object).  The walk of the new value does not read the variable
  that is being written (its thread holds the lock; `ClosureVarValue::writeWalkCell()`), so host code can store a
  closure that captured the variable in it.  The refusal of a write is raised when the lvalue helper ends, so an
  operation that holds several helpers (a list assignment) tests the exception sink after each helper has ended
  (`QoreListAssignmentOperatorNode`).  A captured variable that holds a reference, or a reference anywhere in the
  value (an element of a list or a hash, a member of an object, also inside a captured value; qore#9043): a governed
  registration refuses it (its check cannot judge the target), as the change check refuses a governed write of one;
  the walk of host code (`QoreRegisteredGraphMarker::followReference()`, for every reference that it meets) follows
  it to the storage that it designates
  (`qore_reference_root()`, through the element, key and member steps of its path and through any chain of
  references, a cycle ending the chain): a closure-bound variable (a local variable that a reference made one) is
  registered before its value is read and its whole value is walked, so that a later write to it, directly or
  through any reference, is checked as a write of a captured variable; the object of a reference to a member is
  marked, also when the closure is bound to it (the reference makes the member what the closure returns); any other
  storage (a global, thread-local or static class variable, the temporary variable of a builtin's
  `ReferenceArgumentHelper`, an lvalue whose storage cannot be determined) cannot be registered, so the registration
  fails (`QRMR_REFERENCE`, fails closed); a host publication's check follows the same references
  (`QoreDetachedValueCheck::checkReference()`).  A host write of a value that holds a reference to a registered
  variable or object is walked the same way, so a reference that host code stores later is followed too.  A write
  whose path reaches a registered variable through a reference is that variable's write, by its rule: the holder of
  the reference (a captured variable, a member of an object) is not an object that the path went on to
  (`RegisteredCellWrite::bound_robj`), and the write of a registered variable whose value held the reference is
  dropped (`RegisteredCellWrite::dropped`), as that value is not changed.  Marking the object of a member reference makes the whole
  object registered, also a host object that the bound-object rule leaves out otherwise.  Known limits: a governed
  write to a captured list or hash that
  already holds code is refused whatever it changes (the check compares what the value held with what it holds);
  a governed registration that fails after the registration marked the closure's variables leaves them registered

The global `AsyncIoController` setters (`setLogger()`, `setTimerCallback()`) are registrations themselves, which mark
what they register.  A builtin class whose private data holds objects or code and has no visitor (`ThreadPool`,
`StreamWriter`, the connection state of `HTTPClient` and so of a `RestClient`) is refused by the registration check
(fails closed), so it is never in a registered graph; a class that gets a visitor must add its mutators to this table.

What the mark cannot reach, and why:

- the public static members of qlib classes that act as process-wide registries (qore#7938), such as the removed
  `AbstractDataProvider::ExtraExpressionImplementations` (qore#9497) and `AbstractConnection::post_processing`
  (qore#9491) were: a static member is no object, and what is stored there is not registered, so it is checked by no
  registration
- a registry with a weaker caller check than the value-aware one (qore#7939) registers values without the walk, so they
  are not marked

#### Tables keyed by an object

A table of a module that is keyed by an object (a register of issued proofs or lent datasources, a map of observers,
connections or types, a recursion guard of a type graph, a cache of the descriptions of types) is keyed by the
engine's identity of the object, `get_object_unique_hash()`, never by `obj.uniqueHash()`: the class of the object can
be code of the caller, and a method of a class wins over the pseudo-method of the same name, so such a class can
declare `uniqueHash()` to return the key of another object and replace, remove, or pass for that object's entry
(qore#9517, qore#9539).  The same holds for every pseudo-method that the class of an object can override (see
`get_class_name()` and `has_callable_method()`).  `examples/test/runner/test_object_identity_key_sites.py` fails on a
call of `uniqueHash()` in the sources of the modules that it checks, also on the result of an expression
(`cast<T>(x).uniqueHash()`); a call whose value only names an object in a message is listed in its `ALLOWED` table.

A public method that only the objects that a module creates are meant to call (the methods of `HttpServer` that its
listeners call: `listenerStopped()`, `stopListenerAccepting()` and others) acts only for an object that the module
created, by its identity: anyone can make an object of a public class (an `HttpListener` with the ID of a listener of
a server), and a comparison of its ID or of a value that its class returns acts for another object.  `HttpServer`
keeps the identities of its own listeners and checks them with `isOwnListener()`, and the same test fails on a method
of `HttpServer` that is not private, takes an `HttpListener` and does not check it, except the methods listed in its
`UNCHECKED_LISTENER_METHODS` table, which change no state of the server for the listener (qore#9539).

#### Lent objects and host-wide objects

Lending an object authorizes the borrower to everything that the object holds.  A class that a host creates and lends
to restricted code (a client, a connection manager, a connection, a data provider, a SqlUtil table, database, mapper,
bulk operation or schema object) gives the borrower what it gives the host: the tokens, passwords, headers with
credentials, URLs with passwords and proxy credentials that the host gave it, its connection options and information,
and its datasource.  A module does not compare the caller with the object's creator to
refuse a borrower what the object holds; a host that must keep a credential from restricted code does not lend an
object that holds it.  Secrets are still never written unmasked into logs, user interfaces, events or exception text
(the masking rules apply to every caller), and a class that seals a secret (`RestClient::SealedOAuth2Credentials`,
whose state is `private:internal`) returns it to no caller, as a property of the class rather than an owner check.

What a module still checks for a borrower is not ownership: the borrower's functional domains (a lent object lends
only `FILESYSTEM`, `NETWORK` and `EXTERNAL_INFO` to its own methods; `PO_NO_DATABASE` code gets no datasource from a
lent table), the policy of its sandbox (file system, network and SQL text: `qore_check_caller_raw_sql`,
`sqlutil_check_caller_sql_text()`), the binding of a lent connection's clients to its creator's target, the host's
ambient credentials (`SandboxManager::callerMayReceiveHostSecrets()`), the mutation and lifetime of objects
(`SandboxManager::checkObjectOwnedByCaller()`, `qore_check_caller_owns_object()`; the options that the creator of a
REST connection stores, and the `update_options` callback of a connection or REST client that persists them, are
changed only by its creator or code that may receive the host's secrets and was not lent the object while restricted
from `NETWORK`: `AbstractConnection::callerMayUpdateStoredOptions()`,
`UpdateOptionsInterface::checkUpdateOptionsCaller()`; for the same reason the option readers give other code neither
that callback nor the host's `Logger`: `AbstractRestConnection::getConnectionOptions()` and the clients'
`getConstructorOptions()` omit `update_options` and `logger`, and the connection creates its clients with
`getClientCreationOptions()`),
certificate pinning, and the integrity of shared pool/authenticator state (an `HttpClientIo` pool's connections,
leases and streams, its cookie jar, proxy authentication and origin authenticators, the authenticator of an
`HttpServer` handler).  A reader that returns such a shared mutable object of a lent object returns a borrower a copy
of it (`HttpClientConnectionManager::getCookieJar()`, `getProxyAuthenticator()`, `getAuthenticator()` and
`getRequestAuthenticator()`, `RestClientIo::getCookieJar()`), so that a write through it does not bypass the writer's
check.  By contrast, under Option C a borrower CAN mutate a lent connection's target (unless restricted from `NETWORK`)
and ping state, and a lent `SqlUtil` table's name, description and SQL callback, and every other holder of that same
object sees the change: hosts must lend each tenant an object of its own (a copy, or a wrapper that exposes only what
that tenant needs), never one object shared between tenants or with the host's own later use.  An `HttpServer` is
not lent to restricted code.

The design of the application must make it impossible that restricted code gets a host's `HttpServer`, or its handlers,
authenticators and callbacks, so the public setters of the server side need no owner check, and a scan for setters
without one need not report them: `HttpServer::setHandler()`, `setDefaultHandler()`, `setDynamicHandler()`,
`addHandlerToListener()` and `addHandlerToListenerID()`, the `register*()` and codec methods of `ConnectHandler`,
`McpServerHandler::registerTool()`, `registerToolWithTypeInfo()` and `registerUiTool()`, `JsonRpcHandler::addMethod()`
and `addMethods()` (also as inherited by `A2aServerHandler`), and `setAuthCallback()` of `DpqlWebSocketHandler` and
`QoreReplWebSocketHandler` (qore#9701).  The checks that such classes do have
(`AbstractHttpRequestHandler::setAuthenticator()`, and the callbacks and connection managers of `A2aServerHandler` and
`OneRecordServerHandler`) are defence in depth.

The SQL text check of the core reads the frame of the call: the runtime marks the frame of a call that library code
makes through a call reference that the code of a library module did not create (a callback that its caller gave it,
also one that builtin code such as `getCallReference()` made for its caller), and the method in it has no library
caller (qore#9172).  The frame of a builtin method or builtin function that such a reference names is marked as well,
and the SQL text check does not count the builtin as called by library code (a reference to `Datasource::exec()` that
a tenant gives a library callback, also run by library code with `foldl`, `map` or in a thread that `background`
starts; qore#9135).  A builtin that takes SQL text later is covered by the same mark, and its check must use
`qore_builtin_caller_is_library_code()`, which reads it.

The rule of qore#7601 applies to the rules that remain: a module must not call a method that its caller named, with
arguments that its caller supplied, in a way that runs SQL text or reaches a domain for a caller that may not, and it
must not return a closure or call reference of its own that does so (it is library code when the borrower calls it).
Do-not example:

```
# a public method of a library class: the borrower names the method, and the module calls it as library code
auto call(object table, string method, softlist<auto> args) {
    return call_object_method_args(table, method, args);   # runs the borrower's SQL text as library code
}
```

Give the borrower the operation and not the means to make library code call anything that it names.

Objects that can make changes that reach the whole host (a `Logger` or `LoggerAppender`, an event queue, a model or
pipeline of the `ml` module) are not lent to restricted code as they are: the host, or the module that hands such an
object to restricted code, gives it a wrapper that holds the object in a `private:internal` member and offers only the
accessor methods that the restricted code may use, so the restricted code never holds the raw object and cannot call
its other methods, reach it by reflection or pass it on.  An owner check on a method of the raw object (as
`Logger::LoggerWrapper` applies `checkObjectOwnedByCaller()` to `setLogger()` and the level setters) is defence in
depth; it is not the boundary, as every method that it does not cover stays open to the holder.  The wrappers for the
module objects of this kind are tracked in qore#9040 (`Logger`, `LoggerAppender`), qore#9059 (event queues, appender
accessors) and qore#9139 (`ml` classes).

#### Process-wide state built on first use

A module that builds process-wide state lazily, the first time a caller needs it (`static *T v; ... v ?? (v =
build())`, a registry or cache filled on demand, a schema loaded on first use), builds it on whichever caller's thread
needs it first: for a sandboxed caller, `SandboxManager::createsSharedObjects()` is `False` there and the objects
are not marked as shared, and for a restricted caller what the build creates records its restrictions, for every
later caller (issues #7684, #7002).  Use `Qore::Thread::LazySharedValue` (one value) or `Qore::Thread::LazySharedMap`
(values by key) instead, created in a `private:internal static` member during module initialization: the builder runs
once, as trusted code (a trusted build when the caller is sandboxed, acts for sandboxed code or is restricted), and
its value is published to every caller.  Rules:

- an object that the module creates later than its initialization, for whichever caller needs it first, is private
  (`isProcessShared()` is `False`) if that caller is sandboxed or acts for sandboxed code, and builds its value as that
  caller's code; to have a process-shared object, create it in the module's initialization (a static member
  initializer), or check `isProcessShared()`, or give the constructor `require_shared: True`, which refuses to create
  a private object;
- the builder builds only from the module's own, trusted data; a map's builder raises an exception for a key that it
  does not know (a failed key leaves no entry), and never uses the key as code, a module name or an unchecked path;
- the value is returned as it is: mark (`SandboxManager::shareObject()`) or freeze what it shares; the check before
  publishing refuses only objects and callables that sandboxed or restricted code created, in lists and hashes, not
  in object members;
- lock order: a caller that waits for a value built by another thread keeps its locks, so the builder must not take a
  lock that a caller of `get()` can hold while it calls `get()`; the two threads would wait for each other (a wait
  that would close a cycle of builders' waits raises `SHARED-INIT-ERROR` instead, but locks of the module's own are
  not seen).

A static cache of data types that the module builds on demand and freezes (`AbstractDataProviderType::freeze()`) is
filled with `DataProvider::runLibraryBuild()` when every input of the build is library code (a name that the build
looks up in the module's own data, a document that trusted code published), and never when the caller supplies the
input (a schema, a type, options, a connection or its data). A first call by code that the sandbox of an isolation
domain governs would otherwise build the types for that tenant (qore#8966), which `freeze()` refuses to share, so a
domain tenant could not use the module until code that no sandbox governs filled the cache. The helper runs the
build through a `SandboxManager::createTrustedBuildCall()` capability that the module creates in a `private:internal`
static member (`SandboxManager::callDetached()` refuses code that a sandbox with an isolation domain governs, and
restricted code), whose callback validates its arguments, builds into local variables and stores the result once
under the module's lock, keeping the value that another thread stored first. The module records why it could not
create the capability (the code that loads it first may be unable to) and passes the reason to the helper, so that a
tenant's fill fails with `DATA-PROVIDER-LIBRARY-BUILD-ERROR` naming it, not with the error of `freeze()` and no trace.
What such builds keep is charged to no caller: a module whose library-only key space a caller can walk (the Discovery
APIs of `GoogleDataProviderBase`) bounds it by its own data, here Google's catalog. `GoogleDataProviderBase` and
`GmailMessageWatchDataProvider::getMessageEventType()` are the examples (qore#8971).

### Destructors of Builtin Classes in the Uncontrolled-API Domain

A sandbox that refuses uncontrolled APIs refuses, at run time, every builtin variant in the `QDOM_UNCONTROLLED_API`
domain that the code it governs calls (`check_sandbox_uncontrolled_api()` in `lib/Function.cpp`), with two
exceptions: the sandbox introspection and barrier methods `SandboxManager::isGoverned()`,
`SandboxManager::getGoverningPolicies()` and `SandboxManager::callWithSystemPolicy()`, which are judged by the code
that calls them (`is_caller_judged_uncontrolled_api()`), and the destructor of a builtin class: the object is
destroyed whenever its last reference goes (end of scope, `delete`,
deletion of its Program), and refusing the destructor would only leak what it holds. The exemption covers that
destructor only; what a Qore destructor calls is judged as any other call. Consequently:

- a builtin destructor runs for sandboxed code: it must only release what the object holds (memory, handles,
  references to foreign objects) and must not do I/O, open connections or run code on behalf of the caller
- work that a destructor would otherwise do (flushing to a server, committing, notifying) belongs in a method, which
  the sandbox judges
- releasing a foreign object can run the foreign runtime's cleanup (a Python `__del__()`, a Java cleaner); that
  happens at release in any case, and the code that created the foreign object chose it

Audit item: a builtin class in the domain whose destructor does more than release its resources.

#### Asking whether a sandbox restricts anything

A manager that is attached to a Program is not necessarily restricting: one that allows everything and sets no limit
restricts nothing, and the configuration of a combination of managers (`QoreSandboxComposition`,
`network().getConfiguration()`) is the empty default, not the members'. A module that tests "a manager is attached" or
reads `network().getConfiguration()` to decide whether to take a slow, checked path or to refuse an operation is
therefore wrong in both directions. Use the predicates of `QoreSandboxManager` on the resolved manager (the
`QoreSandboxManagerHelper::Policy` manager for filesystem and network policy, as above), tested with
`#ifdef _QORE_HAS_SANDBOX_RESTRICTS_API` where the module also builds against older Qore headers:

- `networkRestricts()`: the default network policy is not allow, or there are allowed or denied IP ranges
  (`blockPrivateNetworks()` adds denied ranges) or allowed ports; allowed host patterns alone do not count;
- `filesystemRestricts()`: the default filesystem policy is not allow, or there are allowed or denied path rules or a
  sandbox root;
- `limitsRestrict()`: the thread, wall-time, CPU-time, stack or memory limit is greater than 0;
- `restricts()`: any of the three. Only manager state counts, not the Program's parse options or functional domains.

For a combination of managers, each predicate is the OR over the members, so one restricting member makes it
restrict. `QoreNetworkSecurityManager::isRestricting()` and `QoreFilesystemSecurityManager::isRestricting()` answer
for one security manager. When a module cannot read the state (for example it takes the configuration hash and a key is
missing or has another type), it must count the sandbox as restricting.

`trustsUncontrolledApis()` is the fifth predicate: true if the sandbox's uncontrolled-API policy allows them, that is,
the host that attached the sandbox trusts the code it governs (for a combination of managers, true only if every member
trusts: the AND over the members, the opposite direction to the others, which are ORs). The rule for a module that
refuses an operation that only an unrestricted caller may use (one that runs code or does I/O that Qore does not see)
is trust-only: refuse unless `trustsUncontrolledApis()` is true on the governing manager (the
`QoreSandboxManagerHelper::Policy` manager), whatever the sandbox restricts. A sandbox that allows all I/O and sets no
limit but does not trust its code still keeps that code from such operations, as `setUncontrolledApiPolicy()`
documents; the `restricts()` predicates are for a module that applies the sandbox's I/O policy or limits itself. There
is no unreadable state; a module that gets the policy another way and cannot read it counts the sandbox as not trusting.

### Key Principle: Sandbox Manager May Be Absent

When `QoreSandboxManagerHelper` evaluates to false, no sandboxing is active (a `Policy` lookup for code governed by a
policy sandbox never evaluates to false: it fails closed with a deny-all manager, see above). Modules must:
- Check for this and use fast paths when no sandbox is present
- Never fail or behave incorrectly when sandboxing is disabled

### A Program of the Module: Set It Up Outside the Caller's Restrictions

Module code acts for its caller.  Code restricted from external information (also through the module code that it
calls) cannot compile code into a `Program` that is not restricted from external information and is not its own:
`Program::parse()`, `Program::parsePending()`, the module loads of `Program` and `Expression` / `Program::getExpression()`
raise `SANDBOX-ACCESS-ERROR` (qore#7693).  A module that keeps a `Program` of its own for all of its callers must set
it up where no caller's restrictions apply:
- at module initialization (the module's `init` closure or the initializers of its global variables), which is not a
  call by the code that loads the module; or
- lazily inside a build that hides its caller: a `SandboxManager::createTrustedBuildCall()` capability created at
  module initialization, or a `LazySharedValue` build, whose builder takes no input of its caller (no source, module
  name, path or code of the caller may become code in the `Program`).

Set up lazily in plain module code during a restricted caller's call, the `Program`'s module loads and parse are
refused.  Example: `examples/test/qore/security/program-temp-dir/mods/LazyPgm.qm`.

### Module Commands: Decide From the Issuer, Not the Target

A binary module can handle module commands (`%module-cmd(mod) cmd`, `Program::issueModuleCmd()`,
`QoreProgram::issueModuleCmd()`, `ModuleManager::issueRuntimeCmd()`, and the commands that a compiled program records
and replays when it is loaded; the handler is `QoreModuleInfo::parse_cmd`). A command that executes code (Python or Java
code, an import that runs initializers, a class defined from bytecode, a script engine), changes a class path or a search
path, touches the filesystem or the network, or changes state that every Program shares (a JVM system property) is as
sensitive as any API the module exposes to Qore code, and it is issued by Qore code that can be restricted.

The handler runs in the Program that the command applies to: `getProgram()` is the target of the command, and its
parse options describe the target, never the code that issued the command. A handler that checks
`getProgram()->getParseOptions()` therefore checks the wrong Program: restricted code that issues a command to its own
Program, or to a Program that is more permissive, gets what the target allows. Use `QoreModuleCommandContext` instead:

```cpp
static void my_module_parse_cmd(const QoreString& cmd, ExceptionSink* xsink) {
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    assert(ctx);
    if (cmd == "exec") {
        // not for sandboxed code, nor for code that forbids uncontrolled APIs or embedded logic
        if (ctx->check(PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC, true, "MY-COMMAND-ERROR", "exec", xsink)) {
            return;
        }
        ...
    }
}
```

Qore fills the context in from the issuing code before it switches to the target Program (in `QoreModuleManager::
issueParseCmd()` and `issueRuntimeCmd()`; the replay of a compiled program's commands goes through the latter):

| What the handler gets | Where it comes from |
|---|---|
| `getParseOptions()` | the restricting parse options of the issuing code: its effective run-time options (a `%push-parse-options` block); none for code of a library module (a module found in a module directory, not chosen by a path of the loading code; `qore_program_private::library_module`, `qore_module_load_is_library()`) whether it issues the command at run time or in a `%module-cmd` directive of its source: library code is judged by the sandbox only, as module code is everywhere (the parse options of the module's Program, such as `PO_NO_FILESYSTEM`, are only what it inherited from the code that loads it); a module that code chose by a path of its own is judged by that code's restrictions; for other `%module-cmd` directives the options in force at the directive and those of the code that runs the parse; for a replayed command also the options that were in force at the directive when the program was compiled (recorded since AOT format v37; the options the program is declared with before that), and for a library module loaded compiled only those |
| `isSandboxed()` | a restricting sandbox governs the issuing code, or it runs in a restricted Program (`qore_caller_is_restricted()`; a trusted, governed, sandbox does not count, qore#7737) |
| `getOrigin()` | `MC_PARSE`, `MC_RUNTIME`, `MC_REPLAY` |

Restrictions only grow inside a command: a command that a handler issues itself has at least those of the command it is
handling. The context is valid only while the handler runs, on its thread; hand `ctx->copy()` to another thread, and
ask it with `hasAny()` and `isSandboxed()` there (`check()` raises an exception, so it needs a thread that Qore knows).
A module function (not a command) that judges its caller asks `QoreModuleCommandRestrictions::getCallerRestrictions()`:
the same restrictions as a command issued by the calling code would have (library module code: none but the sandbox).
Reading `getProgram()->getParseOptions()` or using `QoreReflectionCaller` in such a function sees the parse options that
the Program of a library module inherited from its loader, and refuses library module code that the sandbox allows.

A DBI driver applies datasource options when a connection is opened, which can be on another thread and for other code
than the code that set them (a `DatasourcePool` grows on the thread that first needs a connection; trusted code can open
a datasource that sandboxed code configured). It judges an option by its setter, not by the code that opens the
connection: `Datasource::getOptionRestrictions()` gives the restrictions recorded when the option was set (by
`Datasource::setOption()`, the options of a constructor or a connection string, or for a pool's connections the code
that created the pool; copies keep them), and `Datasource::getOptionPolicyManagerRef()` the setter's filesystem policy.
Only an option with no recorded setter falls back to `getCallerRestrictions()` (qore#5741). The restrictions are checked
first and refuse regardless of the policy: `getOptionPolicyManagerRef()` is `nullptr` whenever no sandbox policy governed
the setter, also for sandboxed code inside a trusted `SandboxManager::callWithSystemPolicy()` barrier, so a missing
policy is never treated as trust; only an option that the restrictions allow is checked against the policy.

A DBI driver that must not connect to a destination that sandboxed code chose judges a connect by
`Datasource::getConnectChoosers()`, not by the thread (qore#6142): the record has the creators of the datasource (for a
copy, the copier and the original's creators; for a pool connection, the pool's creators, whatever thread grows it)
and the setters of the connection values in use (user, password, database, host, port; not the encoding), and the
driver adds the setter of each option that chooses its destination with `Datasource::addOptionChooser()`. A connect
is restricted if any entry's `QoreDatasourceConnectChoosers::allowsUncontrolledApis(i)` is false (read live from the
entry's policy manager), and is then checked against the policy managers of the restricting entries; a restricted
entry without a manager is refused. Do not decide with the restrictions' `isSandboxed()`, which does not follow the
barrier rule of a policy check. Neither these functions nor the `getPending*()` and `getConfig*()` accessors may be
called from a driver's statement close or free function, which runs with the datasource's internal lock held.
A driver whose connections reach domains that the database domain does not cover judges each entry's
`QoreDatasourceConnectChoosers::getCallerDomainRestrictions(i)` too (qore#7910): the domains of the code that the entry
acted for, as `qore_caller_restricts_domain()` sees them, because `getRestrictions(i)` gives library module code no parse
options and so misses a datasource that a library module created from a restricted caller's value.

Through library module code the usual rule holds: a sandbox that governs the caller governs the module code that issues
the command (`isSandboxed()`), a parse option that restricts the caller or that the module's Program inherited from its
loader does not: a jni classpath command issued at run time by a library module (the Jdbc and Jms data providers) is not
refused for a caller that has only `PO_NO_FILESYSTEM`, and is refused for a sandboxed one (see "Reading the calling
Program's parse options").

A module whose handler checks the context for every command that executes code, changes a path, touches the filesystem
or the network, or has process-wide effect sets `mod_info.cmd_caller_aware = true`. A module that does not set it is
refused every command from restricted code (sandboxed, or with a parse option that
restricts a functional domain) before the handler runs, so a module that does not judge the issuer is safe by default.

Audit checklist for a module with a command handler:
- [ ] `cmd_caller_aware` is set only if every command is classified (executes code / changes a path / touches the
  filesystem or the network / process-wide / none of these)
- [ ] a command that executes code refuses a sandboxed issuer, and an issuer with `PO_NO_UNCONTROLLED_APIS` or, for
  embedded logic, `PO_NO_EMBEDDED_LOGIC`
- [ ] a command that changes a class path or search path, or reads a path, refuses `PO_NO_FILESYSTEM` and a sandboxed
  issuer, and checks the path with the sandbox manager when one governs the issuer
- [ ] a command with process-wide effect is refused for every restricted issuer
- [ ] nothing in the handler reads `getProgram()->getParseOptions()` to decide whether the issuer may do something
- [ ] the restrictions are copied (not the context pointer) when another thread continues the command
- [ ] the descriptor sets `cmd_caller_aware` only if `is_module_api_supported(QORE_MODULE_API_MAJOR, QORE_MODULE_API_MINOR)` when a library that implements
  module API 2.2 or earlier may load the module (the API version is validated only after the descriptor has filled in
  the struct, which such a library creates without the field)

Audit checklist for library module code (a Qore-language module in a module directory, or a binary module) that issues
module commands, for every module with commands it issues to:
- [ ] it never forwards a module-command argument that its caller controls (a path, a classpath, a class or module
  name, code, a command string) to a command that it issues. Library module code is judged by the sandbox only, not by
  the parse options of its caller or those that its Program inherited from its loader (see the table above): a command
  issued by library code with an argument chosen by code that only parse options restrict (`PO_NO_FILESYSTEM`,
  `PO_NO_UNCONTROLLED_APIS`, `PO_NO_EMBEDDED_LOGIC`, without a sandbox) is not refused, so it would let that code
  bypass them. The arguments come from the module itself or from its trusted configuration, or the module function
  that takes them refuses a restricted caller itself (`QoreModuleCommandRestrictions::getCallerRestrictions()`, with
  the parse options that the command would need)

---

## Part 1: Filesystem Security

### 1.1 How It Works

`QoreFilesystemSecurityManager` controls access to files and directories:

- **Allow/Deny Lists**: Paths can be explicitly allowed or denied
- **Access Modes**: `QSEC_READ`, `QSEC_WRITE`, `QSEC_EXECUTE`, `QSEC_DELETE`, `QSEC_CREATE`
- **Sandbox Root**: Optional chroot-like restriction to a directory tree
- **Default Policy**: Deny-by-default (configurable)
- **Path Canonicalization**: All paths are resolved to an absolute, symlink-free canonical path
  before any rule is applied (see 1.2)

### 1.2 Path Canonicalization

`qore_fs_security_private::canonicalize()` (`lib/QoreSandboxManager.cpp`) produces the canonical
path that every containment check operates on. `realpath(3)` alone is not enough: it requires
every component of the path to exist, while creating a file, making a directory, or asking
whether a path exists are all legitimate operations on a path that is not there.

The resolution rules are:

- the **deepest existing ancestor** is resolved with `realpath()`, and the components below it are
  appended; the number of missing components does not change the outcome;
- those components do not exist, so they cannot be symbolic links, and `.` / `..` in them are
  folded lexically - which is exactly what the OS would do. A `..` that pops past the resolved
  ancestor is applied to the ancestor with `realpath()` instead, so symbolic links in the existing
  prefix are always resolved by the OS. Without this folding, `<root>/missing/../../outside` would
  pass the `pathStartsWith()` containment check;
- a **dangling symbolic link** - one whose target does not exist - is resolved manually with
  `readlink()` (relative targets against the link's own directory, capped at 40 links), because
  `realpath()` fails with `ENOENT` on it. Without this, the *link path* rather than the *link
  target* would be containment-checked, and a link inside the sandbox root pointing outside it
  could be used to create files outside the root;
- only `ENOENT` and `ENOTDIR` are resolved this way. Any other `realpath()` error raises
  `SANDBOX-PATH-ERROR` rather than guessing at a canonical form that the containment checks would
  then trust.

`SANDBOX-PATH-ERROR` is deliberately distinct from `FILESYSTEM-ACCESS-DENIED`: the first means the
path could not be resolved, the second means the sandbox rules denied the access. In a place that the
policy allows, `checkAccess()` must never report one as the other - a caller that treats a denial as
"this path is off limits" would otherwise be told that by a path it simply could not resolve.

The error of a path tells what is there, so the policy is asked first for the place where the error is
met (`QoreCanonFailure::place`): if it denies that place, the answer is the denial that any other path
there gets. If the place cannot be found out (ex: no descriptor is left), the access is denied, too. With
several policies, a denial by any of them comes before the error
(`QoreSandboxComposition::checkAccess()`).

Note that a path-based check-then-use interface is inherently racy: an attacker who can replace a
component between the check and the syscall defeats any canonicalization. Closing that requires
`openat()`/`O_NOFOLLOW`-style handle-based enforcement and is out of scope for the path checks.  The same holds for a
directory inside the destination of a merge in FsUtil: the check that it is no symbolic link and its use are two calls.

### 1.3 Audit Checklist - Filesystem Operations

Search for these patterns that require filesystem security checks:

#### C++ Modules

| Pattern to Find | Required Check |
|-----------------|----------------|
| `fopen`, `open`, `creat` | `checkAccess()` with appropriate mode |
| `stat`, `lstat`, `fstat`, `access` | `checkAccess()` with `QSEC_READ` |
| `unlink`, `remove` | `checkAccess()` with `QSEC_DELETE` |
| `rename` | `checkAccess()` on both paths |
| `mkdir`, `mkdtemp` | `checkAccess()` with `QSEC_CREATE` on parent |
| `rmdir` | `checkAccess()` with `QSEC_DELETE` |
| `opendir`, `readdir` | `checkAccess()` with `QSEC_READ` |
| `chmod`, `chown`, `utime` | `checkAccess()` with `QSEC_WRITE` |
| `link`, `symlink` | `checkAccess()` with `QSEC_CREATE` on target |
| `readlink` | `checkAccess()` with `QSEC_READ` |
| `truncate`, `ftruncate` | `checkAccess()` with `QSEC_WRITE` |
| `mmap` with file | `checkAccess()` based on mmap flags |
| `execve`, `execl`, `system` | `checkAccess()` with `QSEC_EXECUTE` |
| `dlopen` | `checkAccess()` with `QSEC_EXECUTE` |
| `QoreFile::open` | Should already check (verify) |
| `QoreDir` operations | Should already check (verify) |

#### Qore-Language Modules

| Pattern to Find | Required Check |
|-----------------|----------------|
| `File::open()`, `open_file()` | Uses QoreFile (verify checks) |
| `ReadOnlyFile` constructor | Uses QoreFile (verify checks) |
| `Dir` operations | Uses QoreDir (verify checks) |
| `stat()`, `lstat()`, `hstat()` | Verify sandbox check |
| `unlink()`, `remove_file()` | Verify sandbox check |
| `rename()`, `move_file()` | Verify sandbox check |
| `mkdir()`, `rmdir()` | Verify sandbox check |
| `glob()` | Verify sandbox check |
| `system()`, `backquote` | Verify sandbox check on executable |

### 1.4 Implementation Pattern - Filesystem Check

```cpp
#include <qore/QoreSandboxManager.h>

int myFileOperation(const char* path, ExceptionSink* xsink) {
    // Acquire sandbox manager for a policy check (RAII, ref-counted, safe during program cleanup)
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);

    if (smh) {
        QoreFilesystemSecurityManager* fs = smh->getFilesystemSecurityManager();
        if (fs) {
            // Check access before operation
            // Mode should match what operation actually does
            if (!fs->checkAccess(path, QSEC_READ, xsink)) {
                return -1;  // Exception raised: FILESYSTEM-ACCESS-DENIED
            }
        }
    }

    // Proceed with operation
    return do_actual_file_operation(path);
}
```

### 1.5 Common Filesystem Audit Findings

1. **Missing checks on helper functions**: Internal helpers that open files may bypass checks
2. **Temporary files**: `/tmp` operations may not be checked
3. **Configuration files**: Module config loading may not respect sandbox
4. **Logging**: File-based logging may bypass sandbox
5. **Caching**: File-based caches may not be checked
6. **Path construction**: Concatenating paths without re-checking final path
7. **Paths read by a third-party library**: a library may open files named by a user-supplied option rather than by
   an explicit path argument - the TLS CA and certificate key files of a connection string (`tlsCAFile`), a data
   directory and the file names derived from other arguments (Tesseract's `<datapath>/<lang>.traineddata`), or
   profiling and cache output paths in session options. Check every such path before the library is given it, and
   check it again wherever the library reads it again on behalf of a different caller (libmongoc reads the TLS files
   both when a client is created and for each connection); an argument that becomes part of a file name must not be
   able to contain a path character
8. **Data files that carry configuration**: a data file the sandboxed code can write may configure the library that
   loads it - Tesseract trained data carries a language configuration whose parameters can name further files to
   read (`user_words_file`, sub-languages) or write (`tessedit_write_params_to_file`). Load such files through a
   reader callback that checks each path and reads the bytes once, check the embedded configuration against an
   allow-list derived from the official data (never a deny-list), parse it exactly as the library does, and hand
   the library the checked bytes so the file cannot change between the check and the load

---

## Part 2: Network Security

### 2.1 How It Works

`QoreNetworkSecurityManager` controls network access:

- **IP Allow/Deny Lists**: CIDR notation for IPv4 and IPv6
- **Hostname Patterns**: Wildcards supported (e.g., `*.example.com`)
- **Port Restrictions**: Per-protocol port ranges
- **Protocol Control**: TCP, UDP, Unix sockets independently controlled
- **SSRF Prevention**: `blockPrivateNetworks()` blocks RFC 1918, link-local, metadata endpoints
- **Default Policy**: Deny-by-default (configurable)

### 2.2 Audit Checklist - Network Operations

Search for these patterns that require network security checks:

#### C++ Modules

| Pattern to Find | Required Check |
|-----------------|----------------|
| `connect()` | `checkConnect()` |
| `bind()` | `checkBind()` / `checkNetworkBind()` |
| `socket()` + connection | Check before connect |
| `getaddrinfo()` + connect | `checkHostname()` before DNS, `checkConnect()` after |
| `gethostbyname()` + connect | `checkHostname()` before DNS, `checkConnect()` after |
| `QoreSocket::connect` | Should already check (verify) |
| `QoreHttpClientObject` | Should already check (verify) |
| HTTP client libraries (curl, etc.) | Must wrap with checks |
| Database client libraries | Must check connection endpoints |
| Message queue clients | Must check broker endpoints |
| `sendto()` with address | `checkConnect()` on destination |

#### Qore-Language Modules

| Pattern to Find | Required Check |
|-----------------|----------------|
| `Socket::connect()` | Uses QoreSocket (verify checks) |
| `HTTPClient` constructor/connect | Verify sandbox check |
| `FtpClient` | Verify sandbox check |
| Database connections (`Datasource`) | Verify sandbox check |
| Any URL-based operations | Verify sandbox check |

### 2.3 Implementation Pattern - Network Check

```cpp
#include <qore/QoreSandboxManager.h>

int myConnectOperation(const char* hostname, int port, ExceptionSink* xsink) {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);

    if (smh) {
        QoreNetworkSecurityManager* net = smh->getNetworkSecurityManager();
        if (net) {
            // Pre-DNS check (catches obvious violations early)
            if (!net->checkHostname(hostname, port, QSEC_NET_TCP, xsink)) {
                return -1;  // Exception raised: NETWORK-ACCESS-DENIED
            }
        }
    }

    // Perform DNS resolution
    struct addrinfo* result = resolve_hostname(hostname, port);

    // Post-DNS check (prevents DNS rebinding attacks)
    if (smh) {
        QoreNetworkSecurityManager* net = smh->getNetworkSecurityManager();
        if (net) {
            if (!net->checkConnect(result->ai_addr, result->ai_addrlen,
                                   QSEC_NET_TCP, xsink)) {
                freeaddrinfo(result);
                return -1;  // Exception raised: NETWORK-ACCESS-DENIED
            }
        }
    }

    // Proceed with connection
    return do_actual_connect(result);
}
```

### 2.4 DNS Rebinding Prevention

**Critical**: Network checks must happen AFTER DNS resolution, not just before.

Attack scenario without post-resolution check:
1. Attacker controls DNS for `evil.com`
2. First DNS query returns allowed IP (passes `checkHostname`)
3. Attacker changes DNS to return `169.254.169.254` (cloud metadata)
4. Connection goes to metadata endpoint

**Solution**: Always call `checkConnect()` on the resolved `sockaddr` before connecting.

### 2.4a Operations Continued on Another Thread

Socket operations run on async I/O threads (and callback workers) that have no Program, so a
`QoreSandboxManagerHelper` created there finds no sandbox and every check silently passes.  An
operation that accesses the network must resolve the manager on the thread that creates it and keep
it for its checks:

```cpp
// on the requesting thread, when the operation is created
SimpleRefHolder<QoreSandboxManager> sandbox_manager(qore_socket_ref_policy_sandbox_manager());

// later, on the I/O thread, for every resolved address
if (sandbox_manager && !sandbox_manager->checkNetworkAccess(host, addr, len, QSEC_NET_TCP, xsink)) {
    return -1;
}
```

- Use the `Policy` purpose for network checks (`qore_socket_ref_policy_sandbox_manager()` or
  `QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)`), so a policy barrier set with
  `SandboxManager::callWithSystemPolicy()` is honored.
- An operation created lazily on the I/O thread (for example a step of a `PollPipeline`) must be given
  the manager captured when its owner was created (`SocketConnectPollOperation` has a constructor that
  takes it).
- A callback worker that continues a request for another thread applies the captured context with
  `QoreSandboxContextHelper` (see the HTTP client redirect handling).
- A thread pool task (`ThreadPool::submit()` and `AsyncIoController::submitTask()`) captures the
  `QoreSandboxContext` of the submitting thread when it is created and applies it while it runs
  (`ThreadTask` in `include/qore/intern/ThreadPool.h`): module code such as the `HttpServer` listener
  setup runs in the module's Program, which has no sandbox when the module was loaded by trusted code.
  Without a captured sandbox, the task's own Program's sandbox applies.
- Pass the host name to `checkNetworkAccess()` / `checkConnect()` so allowed host patterns apply; check
  binds with `checkNetworkBind()` / `checkBind()`, not with the connect check.
- A UNIX domain socket also needs filesystem access to its path (`checkFilesystemAccess()`).
- The destination of a proxied request is checked as well as the proxy (see
  `qore_socket_private::setSandboxProxyTarget()`).

### 2.5 Common Network Audit Findings

1. **Missing post-DNS checks**: Only checking hostname, not resolved IP
2. **Redirect following**: HTTP redirects may go to blocked destinations
3. **Proxy connections**: SOCKS/HTTP proxy may bypass checks
4. **Unix sockets**: Often forgotten in network security checks
5. **UDP operations**: May be checked differently than TCP
6. **Connection pooling**: Reused connections may bypass checks on subsequent use
7. **Library callbacks**: HTTP libraries with callbacks may connect without checks

### 2.6 Java Code and Other I/O That Qore Does Not See

The policies above are enforced only for I/O that goes through Qore (sockets, QUIC, `File`/`Dir`). Code that
does its own I/O bypasses them. Java code called through the jni module (`java.net`, `java.nio`, `java.io`, JDBC
drivers, Java client libraries) is the main case, and any module that embeds another runtime or an I/O library has
the same gap. The JDK has no in-process Security Manager (JEP 411, JEP 486), so the code itself must apply the
policy. Imported Java classes are tagged `QDOM_UNCONTROLLED_API`, but sandboxed code can still reach Java code
indirectly, for example through a Java-backed data provider action.

Java code applies the policy of its Qore caller with `org.qore.jni.QoreSandbox` (jni module; see its
"Sandboxing Java I/O" documentation and module-jni `design/java-sandbox-io.md`):

- `checkNetworkAccess(host, port[, proto])` resolves the host once with the Qore resolver, checks every address
  with the host name against the socket policy, raises `NETWORK-ACCESS-DENIED`, and returns the checked
  `InetAddress[]`
- `checkFileAccess(path, mode)` applies the `File`/`Dir` policy (`QoreSandbox.READ`, `WRITE`, `EXECUTE`,
  `DELETE`, `CREATE`, the `QSEC_*` values)
- `capture()` returns a `QoreSandbox.Policy` for work on Java threads; a check on a Java thread with no Qore
  caller and no captured policy raises `JNI-SANDBOX-ERROR`

#### Audit rules for sandbox-aware Java code

Java code may be offered to sandboxed callers only if an audit confirms all of the following:

1. **Every network destination is checked before use** with `checkNetworkAccess()`, and the connection is made to
   one of the returned addresses, never to the host name (a second lookup reopens DNS rebinding).
2. **Self-discovered destinations are controlled.** A library that resolves the host name again, or that connects
   to destinations it discovers itself (the brokers a Kafka bootstrap server returns, cluster members, HTTP
   redirects, proxy auto-configuration), is configured not to, or each such destination is checked as well.
3. **Every path is checked before use** with `checkFileAccess()`, with the access mode of the operation (`READ`
   to read or list, `WRITE` to write an existing file, `CREATE | WRITE` to create a file, `DELETE` to delete,
   `CREATE | DELETE` for a rename target), and with the path exactly as it is then opened.
4. **Work on other threads uses a captured policy.** The policy is captured with `QoreSandbox.capture()` in the
   call from Qore, before work is handed to an executor, pool, or library thread, and the checks on that thread
   use it (`Policy.checkNetworkAccess()`, or the static methods inside `Policy.run()`, `call()`, or `wrap()`).
5. **No I/O happens before its check**, and an operation that cannot be checked is not performed.

#### Declaring external I/O in data provider apps

A data provider app whose actions do I/O that Qore does not see (Java, Python, JavaScript, native client
libraries) sets `external_io` in its `DataProviderAppInfo`. It sets `sandbox_aware` only after an audit against
the rules above confirms that all of that I/O is checked. A sandboxed caller is refused an app with `external_io`
and without `sandbox_aware` (`APP-SANDBOX-ACCESS-DENIED`); trusted callers are never refused.

The catalog enforces this itself, for code that a sandbox governs:
`DataProviderActionCatalog::getDataProviderForAction()` refuses the provider of such an app's action (and of an app
that is not registered; the class it creates must be the one registered for the action, or its own class hierarchy
decides, so an action hash cannot name an allowed app with another app's class), and every factory method that creates a provider (`AbstractDataProviderFactory::create()`,
`createWithTemplate()`, `getProviderFromExample()`, `getExampleProviderRecordOutput()`) refuses a factory whose class
belongs to a module that registers such an app, however the factory was obtained (`DataProvider::getFactoryObject()`,
`getFactory()`, `getFactoryEx()`, or creating it); reading its info is not refused. Every `AbstractConnection` method
that does I/O or gives out a client (`get()`, `getAsync()`, `getPollImpl()`, `ping()`, `getFileLocationHandler()`,
`getFileLocationRedirect()`, and the methods of its subclasses that start a poll operation or give out a client or a
token, such as `startPollConnect()`, `startPollRequest()`, `SmtpConnection::startPollSend()`,
`Pop3Connection::startPollFetch()` and `UnstructuredRestConnection::getPlatformClient()`), and `getDataProvider()`,
which makes the check with `get()`, `getAsync()` or `getLentDataProviderSource()` before a client is created
(`examples/test/runner/test_connection_data_provider_access.py` reads every connection class in `qlib`), refuses a
connection whose class belongs to such a module, also when trusted code created it, and a refused call of `ping()`
does not change the connection's status (a refused start of a `PollingConnectionMonitor`'s own ping does: it is a failed
ping). Factories and connections decide with `DataProviderSandboxCheck` by their class
hierarchy, so a subclass defined elsewhere is refused too; a module's deferred app (`registerPendingApp()`) is
initialized for a sandboxed caller before the decision, and a sandboxed caller is refused if it cannot be
initialized. The flag is per app: a factory or connection of a module without such an app is not refused, and an
action that a module contributes to another module's app is decided by that app. For a trusted caller the checks cost
one `SandboxManager::isSandboxed()` call, with no lock.

Consumers that serve a sandboxed caller on a thread its sandbox does not govern call
`DataProviderActionCatalog::checkSandboxAccess(app_name, sandboxed)` before using an app for the caller, and
`AbstractConnection::requireSandboxAccess(sandboxed)` before using a connection for it (it is final, and also checks the
connection's own app if its class gave one with `setSandboxAccessApp()`; an override of
`AbstractConnection::checkSandboxAccess()` can only refuse further callers). They pass the
app's name, so the registered info decides, never a hash the caller supplied, and decide `sandboxed` from what they
know about the caller, never from a value the caller supplied. Without an explicit `sandboxed` argument, the caller
is sandboxed if
`SandboxManager::isSandboxed()` is true, which also sees the sandbox through a policy barrier or a system-policy
capability, so the default fails closed; trusted code that uses the app on purpose in a capability passes `False`,
and a consumer that serves a tenant from a trusted thread passes `True`. (`isSandboxed()` is used, rather than
`isGoverned()`, because it is not restricted, so the DataProvider module can be loaded first by a Program with
`PO_NO_UNCONTROLLED_APIS`.) A Program that is only restricted with parse options (`PO_NO_UNCONTROLLED_APIS`,
`PO_NO_NETWORK`, `PO_NO_FILESYSTEM`) and has no `SandboxManager` is not sandboxed for this rule; it cannot use the
jni module's Java classes itself.

Audit findings for apps:

1. **Undeclared external I/O**: an app that does its own I/O without `external_io` is offered to sandboxed callers
   unchecked
2. **Unaudited `sandbox_aware`**: setting `sandbox_aware` without the audit removes the only protection
3. **Consumers that skip the check**: every path that runs an action, or creates a provider or a connection for an
   app, on behalf of a sandboxed caller on a thread its sandbox does not govern applies `checkSandboxAccess()`
4. **Forwarded decisions**: a consumer that passes `checkSandboxAccess()` a `sandboxed` value, or app info, that its
   caller supplied lets the caller decide for itself
5. **Direct use of a provider module's classes**: sandboxed code that loads a provider module and creates its
   connection or provider classes itself does not go through the catalog; a module with an `external_io` app must
   refuse sandboxed callers in its own entry points as well: its connection and provider constructors, with
   `DataProviderActionCatalog::checkSandboxAccess(<app name>)`, and every public method that does I/O and is not one
   of the `AbstractConnection` methods that check already: an object that trusted code created can be used by
   sandboxed code later (a connection that a server pings on a tenant's behalf, for example). An object of such a
   module that does I/O for its callers and is neither a factory nor a connection uses `DataProviderSandboxCheck`,
   created with the object (in a member initializer, not lazily while serving a caller, as its methods run with the
   provenance of the code that created it). A module whose I/O Qore does not control checks the caller where a client
   is created (`getImpl()` and `getAsyncImpl()` of its connection classes), not only where a connection is asked for one
   The connection classes of the `amqp` and `nats` modules and `SftpServerConnection` of the `ssh` module override
   `getDataProvider()` without `getLentDataProviderSource()`, and the test above reads `qlib` only: such a method must
   call it first if its module ever declares `external_io`. Sandboxed code cannot restore a connection from serialized
   data (`AbstractConnection` does not inherit `SandboxSerializable`), so `deserializeMembers()` needs no such check; it
   would also refuse a host that restores a connection in a sandboxed Program with `Program::deserialize()`. Trusted
   class code that calls `Program::deserialize()` or `Serializable::deserializeTrusted()` for a sandboxed caller decides
   that itself; the check of the connection still applies to its use
6. **Uncontrolled actions in a controlled app**: an action's provider is decided by the declarations of the app it
   belongs to, so a module must not contribute an action whose class does uncontrolled external I/O to the app of
   another module that does not declare `external_io` (or that is `sandbox_aware`); register such an action in an
   app of its own that declares it
7. **Registrations by sandboxed code**: the catalog refuses every process-wide registration and removal to sandboxed
   code (`DATA-PROVIDER-REGISTRATION-DENIED`: `registerApp()`, `registerPendingApp()`, `registerAction()`,
   `registerPendingAppAction()`, `registerLazyAppActions()`, `registerAppFileApi()`,
   `registerDiscoveryInventoryProvider()` and their removals,
   `deregisterDynamicApp()`, `DataProvider::registerFactory()`, `DataProvider::registerType()`), so that a tenant
   cannot take a name from the module that owns it, add an action to an app it does not own, or remove one; register
   them in module initialization, which no sandbox governs (a deferred initialization that trusted code registered may
   still register on a sandboxed reader's thread)
8. **Uncontrolled module commands**: a module command runs in the Program that it is issued in, whoever issues it,
   so it follows that Program's sandbox and restrictions like the module's functions do: a command that changes
   process-wide state or runs code is refused to a sandbox and in a Program with `PO_NO_UNCONTROLLED_APIS`, and a
   command that reads files checks them against the filesystem policy (see the jni module's `add-classpath`,
   `set-property`, `kotlin-eval` and `define-class` commands)

#### Common Java audit findings

1. **Connecting by host name after the check**: `new Socket(host, port)` or a client URL built from the host name
   resolves again; connect to the returned `InetAddress` instead (it keeps the host name for TLS verification)
2. **Library-managed connections**: connection pools, cluster discovery, and reconnect logic connect without the
   caller's check
3. **Checks on the wrong thread**: a check on a pool thread without a captured policy raises `JNI-SANDBOX-ERROR`;
   capturing on the pool thread is not possible, because it has no Qore caller
4. **Paths derived after the check**: temporary files, extracted archive entries, and paths resolved by the
   library need their own checks

---

## Part 3: Resource Limits

### 3.1 How It Works

The Qore runtime enforces these limits (see [sandbox-resource-limits.md](sandbox-resource-limits.md)); a module
can bypass them unless it follows the rules in the last column:

| Limit | Enforcement Point | Module Responsibility |
|-------|-------------------|----------------------|
| Threads (`max_threads`) | Thread creation | Use Qore's threading APIs (`q_start_thread()`) |
| Wall time / CPU time per call (`wall_time_limit`, `cpu_time_limit`) | Cancellation points (`qore_check_cancel()`, cancellable waits) | Check for cancellation in long loops; wait interruptibly |
| Stack per call (`max_stack_size`) | Stack checks at calls (`check_stack()`, `q_check_stack()`) | Call `q_check_stack()` in native recursion |
| Memory (`memory_limit`) | Growth of Qore values; `q_sb_*` allocations | Allocate large buffers for the caller with `q_sb_malloc()` / `q_sb_realloc()` / `q_sb_free()`; build results as Qore values |

The memory of Qore values (strings, lists, hashes, objects, binary data) that a module creates for sandboxed code
is counted automatically, so readers that produce large results as Qore values need no change. A module's own large
buffers (decompression windows, model tensors, parse buffers) are only counted if it allocates them with
`q_sb_malloc()`, which charges the sandbox call the current thread runs and, with an `ExceptionSink`, raises
`SANDBOX-MEMORY-LIMIT` instead of allocating a request that does not fit:

```cpp
void* buf = q_sb_malloc(size, xsink);   // nullptr + SANDBOX-MEMORY-LIMIT if it would exceed the limit
if (!buf) {
    return -1;
}
// ... resize with q_sb_realloc(buf, new_size, xsink), free with q_sb_free(buf) on any thread
```

Code that runs too long is stopped by the time limits or by an interrupt (`requestInterrupt()`), which a module
honors by checking for cancellation and waiting interruptibly (see the interrupt sections of this guide).

#### Threads started for restricted callers

`PO_NO_THREAD_CONTROL` (and the other thread parse options) restrict the code of the Program that has them, and are
checked when that code is parsed. Module code keeps its own parse options, so a module can start threads for a caller
that may not start threads itself, including threads that run the caller's own closures or the methods that the
caller's subclass overrides (pollers, server handlers, WebSocket event callbacks, logger appenders). A restricted
Program can therefore cause concurrent execution through module code. What bounds and governs those threads:

- A thread started on behalf of a sandboxed caller (`background`, `q_start_thread()`, `call_async()`,
  `parallel_map()`, `parallel_foreach()`) inherits the caller's `QoreSandboxManager`: filesystem and network policy,
  interrupts, cancellation scope and the thread limit (see
  [thread-sandbox-inheritance.md](thread-sandbox-inheritance.md)).
- `SandboxManager::setMaxThreads()` bounds how many threads are started on behalf of sandboxed code. A sandbox has no
  thread limit unless the host sets one, so hosts that run sandboxed code must set it. The own thread
  of a `ThreadPool` and its idle workers count against the sandbox of the Program that created the pool, the workers
  that it starts for a task against the sandbox of the code that submitted the task (never the sandbox of a creator
  that happened to touch a shared pool first); a module's Program has the sandbox of the Program
  that loaded the module first, so the pools of a module first loaded by sandboxed code are counted, while a pool
  created by a Program without a sandbox manager (for example a module first loaded by trusted code) serves every
  caller and is not limited.
- A user module first loaded by a restricted Program inherits its restrictions and cannot use `background`; module
  threads for restricted callers come from modules the host loaded already or loads with a parse option mask.
- Builtins with the `MODULE_OWNED` flag (`call_async()`, `parallel_map()`, `parallel_foreach()`,
  `AsyncIoController::addTimer()` / `submitTask()`, `defer_thread_cancel()`) refuse to run the code of a caller that
  may not control threads. The `background` operator in module code is not checked at run time: a run-time refusal
  would break every module that runs its callers' code on its own threads, while the sandbox already governs those
  threads.

Guidance for module authors:

- Run caller-supplied code asynchronously through the documented mechanisms: `call_async()` or `AsyncIoController`
  (which apply the caller's restrictions and sandbox), a `ThreadPool` (which applies the submitter's sandbox per
  task; its threads count against the sandbox of the Program that created it), or `q_start_thread()` in C++
  (which inherits the starter's sandbox). Never start a native thread
  (`pthread_create`, `std::thread`) that runs Qore code without the sandbox handling described in
  [thread-sandbox-inheritance.md](thread-sandbox-inheritance.md).
- A thread that serves many callers must not inherit the sandbox of the caller that happened to start it: start it
  with `QTF_NO_SANDBOX_INHERIT` and apply each submitter's capture around its work (`QoreSandboxCapture` /
  `QoreSandboxCaptureHelper`).
- An object that checks later operations against the policy captured when a sandboxed caller created it must check
  against `QoreSandboxCapture::getPolicyManagerRef()` and against the thread's own policy
  (`QoreSandboxManagerHelper(Policy)`), not apply the capture and resolve the thread's policy: an applied capture
  governs a thread only as its outermost caller, so a sandboxed Program on the thread decides instead, and inside a
  system-policy call (`SandboxManager::createSystemPolicyCall()`) the check runs with no sandbox (qore#5644).
- Expect `THREAD-CREATION-FAILURE` when starting a thread for a sandboxed caller and let it reach the caller, which
  can handle it; do not retry in a loop.

### 3.2 Audit Checklist - Resource Consumption

#### C++ Modules

| Pattern to Find | Concern |
|-----------------|---------|
| Tight loops that never check for an interrupt | Cannot be interrupted |
| `sleep()`, blocking syscalls | Cannot be interrupted unless the wait is interruptible |
| `pthread_create`, `std::thread` | Bypasses the thread limit and sandbox inheritance; use `q_start_thread()` |
| Large `malloc()` / `realloc()` buffers for a caller | Not counted against the memory limit; use `q_sb_malloc()` |
| Native recursion over untrusted data | May exhaust the stack; call `q_check_stack()` |
| A count or limit of its own for each sandbox, by the address of the manager | If more than one sandbox governs the code, the manager is a combination made for each lookup, so the count never adds up; count for each number of `qore_sandbox_member_ids()` (`QORE_HAVE_SANDBOX_MEMBER_IDS`) |

#### Qore-Language Modules

| Pattern to Find | Concern |
|-----------------|---------|
| `background` operator | Thread creation; counted against the caller's sandbox thread limit and governed by its sandbox, also for callers with `PO_NO_THREAD_CONTROL` |
| `background` running caller-supplied code | Runs a restricted caller's code concurrently; prefer `call_async()` / `AsyncIoController` (`MODULE_OWNED` checks) where the caller's restrictions must apply |

### 3.3 Implementation Pattern - Resource Awareness

```cpp
// For tight loops that may run long, periodically check for an interrupt
void processLargeDataset(ExceptionSink* xsink) {
    // the governing sandbox: its interrupts apply inside a system-policy capability too
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);

    int iteration = 0;
    for (auto& item : large_dataset) {
        // Check every N iterations to avoid overhead
        if (smh && (++iteration % 1000) == 0) {
            if (smh->isInterruptRequested()) {
                xsink->raiseException("PROGRAM-INTERRUPTED",
                    "operation interrupted");
                return;
            }
        }

        process_item(item);
    }
}
```

---

## Part 4: Interrupt Mechanism

### 4.1 How It Works

The interrupt mechanism allows graceful termination of operations:

1. External code calls `sm->requestInterrupt()`
2. `interrupt_requested` flag is set (atomic)
3. Running code checks flag and raises `PROGRAM-INTERRUPTED`
4. Operations clean up and return

### 4.2 Where Interrupts Must Be Checked

Interrupts should be checked:

1. **Before** potentially blocking operations
2. **During** long-running operations (via polling)
3. At **loop boundaries** in iterative algorithms

### 4.3 Audit Checklist - Blocking Operations

#### C++ Modules

| Pattern to Find | Required Interrupt Support |
|-----------------|---------------------------|
| `read()`, `recv()`, `recvfrom()` | Poll with timeout, check interrupt |
| `write()`, `send()`, `sendto()` | Poll with timeout, check interrupt |
| `select()`, `poll()`, `epoll_wait()` | Use short timeout, check interrupt |
| `accept()` | Poll with timeout, check interrupt |
| `flock()`, `lockf()` | Poll with timeout, check interrupt |
| `waitpid()` | Use `WNOHANG` + poll, check interrupt |
| `sem_wait()`, `pthread_mutex_lock()` | Use timed variants, check interrupt |
| `sleep()`, `usleep()`, `nanosleep()` | Break into chunks, check interrupt |
| Database queries | Use async API or cancel callback |
| HTTP requests | Use timeouts, check interrupt |
| Any blocking library call | Wrap with polling/timeout |

#### Qore-Language Modules

| Pattern to Find | Required Interrupt Support |
|-----------------|---------------------------|
| `sleep()`, `usleep()` | Runtime handles (verify) |
| `Mutex::lock()` | Runtime handles (verify) |
| `Queue::get()` | Runtime handles (verify) |
| `Counter::waitForZero()` | Runtime handles (verify) |
| Blocking I/O | Uses Qore I/O classes (verify) |

### 4.4 Implementation Patterns - Interrupt Support

#### Pattern A: Pre-Operation Check

```cpp
int quickOperation(ExceptionSink* xsink) {
    // Check before starting
    if (qore_check_cancel(xsink)) {
        return -1;  // Exception already raised
    }

    // Operation completes quickly, no further checks needed
    return do_quick_thing();
}
```

#### Pattern B: Waiting During a Blocking Operation

Wait with `qore_cancellable_poll()`, which ends as soon as the thread is cancelled or its program is
interrupted (see the `interruptible_io_module_guide` page, `doxygen/lang/228_interruptible_io_module_guide.dox.tmpl`); never poll in
`QORE_IO_POLL_INTERVAL_MS` slices, which delays every cancellation by up to 500 ms:

```cpp
ssize_t blockingRead(int fd, void* buf, size_t len, int timeout_ms,
                     ExceptionSink* xsink) {
    struct pollfd pfd = {fd, POLLIN, 0};
    int rc = qore_cancellable_poll(&pfd, 1, timeout_ms, xsink, "reading");
    if (rc == QORE_POLL_CANCELLED) {
        return -1;  // THREAD-CANCELLED, SANDBOX-TIMEOUT or PROGRAM-INTERRUPTED raised
    }
    if (rc < 0) {
        return -1;  // poll() failed; errno is set
    }
    if (!rc) {
        errno = ETIMEDOUT;
        return -1;
    }
    return read(fd, buf, len);
}
```

#### Pattern C: Cancel Callback for Library Operations

```cpp
// For libraries that support async cancellation
class DatabaseQuery {
    db_handle_t* handle;

public:
    int execute(const char* sql, ExceptionSink* xsink) {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);

        if (!smh) {
            return db_query_sync(handle, sql);  // Fast path
        }

        if (smh->isInterruptRequested()) {
            xsink->raiseException("PROGRAM-INTERRUPTED", "query interrupted");
            return -1;
        }

        // Register cancel callback
        smh->registerCancelCallback(this, [](void* ctx) {
            auto* self = static_cast<DatabaseQuery*>(ctx);
            db_cancel_query(self->handle);
        });

        // Execute query
        int result = db_query_sync(handle, sql);

        // Unregister callback
        smh->unregisterCancelCallback(this);

        // Check if we were interrupted
        if (smh->isInterruptRequested()) {
            xsink->raiseException("PROGRAM-INTERRUPTED", "query interrupted");
            return -1;
        }

        return result;
    }
};
```

### 4.5 Common Interrupt Audit Findings

1. **No interrupt checks**: Operations block indefinitely
2. **Check only at start**: Long operations don't check during execution
3. **Missing cleanup on interrupt**: Resources leaked when interrupted
4. **Polling interval too long**: Poor responsiveness
5. **Polling interval too short**: Excessive overhead
6. **No cancel callback**: Libraries that support cancellation not utilizing it
7. **Swallowed exceptions**: `PROGRAM-INTERRUPTED` caught and not re-raised

---

## Part 5: Audit Methodology

### 5.1 Static Analysis Approach

1. **Identify entry points**: All public functions/methods in the module
2. **Trace to system calls**: Follow code paths to I/O and blocking operations
3. **Check for sandbox awareness**: Verify `QoreSandboxManagerHelper` is used
4. **Verify correct checks**: Ensure appropriate security manager method is called
5. **Check error handling**: Verify exceptions are propagated correctly

### 5.2 Search Patterns for C++ Modules

```bash
# Find potential filesystem operations
grep -rn "fopen\|open(\|creat\|unlink\|remove\|rename\|mkdir\|rmdir\|stat\|chmod\|chown" src/

# Find potential network operations
grep -rn "connect(\|bind(\|socket(\|accept(\|getaddrinfo\|gethostbyname" src/

# Find potential blocking operations
grep -rn "read(\|write(\|recv\|send\|select\|poll\|epoll\|sleep\|usleep\|wait\|lock" src/

# Find existing sandbox checks (should appear near above patterns)
grep -rn "QoreSandboxManagerHelper\|QoreSandboxManager\|checkAccess\|checkConnect\|qore_check_cancel" src/

# Find exception sinks (entry points)
grep -rn "ExceptionSink" src/*.h
```

### 5.3 Search Patterns for Qore Modules

```bash
# Find potential filesystem operations
grep -rn "File\|Dir\|open\|stat\|unlink\|rename\|mkdir\|rmdir\|glob" src/*.qm src/*.q

# Find potential network operations
grep -rn "Socket\|HTTPClient\|FtpClient\|Datasource\|connect" src/*.qm src/*.q

# Find potential blocking operations
grep -rn "sleep\|Mutex\|lock\|Queue\|Counter\|wait" src/*.qm src/*.q
```

### 5.4 Dynamic Testing Approach

1. **Create restrictive sandbox**:
   ```qore
   QoreSandboxManager sm = QoreSandboxManager::createLockdown();
   ```

2. **Exercise all module functions**: Each should either:
   - Succeed (if no restricted operations)
   - Raise appropriate sandbox exception
   - Never block indefinitely

3. **Test interrupt responsiveness**:
   ```qore
   background sub() {
       sleep(100ms);
       sm.requestInterrupt();
   }();

   # This should fail within ~600ms (500ms poll + overhead)
   module_blocking_operation();
   ```

### 5.5 Audit Report Template

**Note**: Gaps identified in this audit represent security vulnerabilities. Modules with unmitigated gaps should not be loaded in sandbox environments until remediated.

```markdown
# Module Sandboxing Audit Report

## Module Information
- **Name**:
- **Version**:
- **Type**: C++ / Qore
- **Audit Date**:
- **Safe for Sandbox Use**: Yes / No / Conditional

## Filesystem Security
- [ ] All file operations checked
- [ ] Path canonicalization used
- [ ] Temporary file operations checked
- **Gaps Found**:
- **Severity**: Critical / High / Medium / Low / None

## Network Security
- [ ] All connections checked
- [ ] Post-DNS resolution checks present
- [ ] Redirect following checked
- **Gaps Found**:
- **Severity**: Critical / High / Medium / Low / None

## Resource Limits
- [ ] Large allocations tracked
- [ ] Tight loops yield periodically
- [ ] No unbounded native threads
- **Gaps Found**:
- **Severity**: Critical / High / Medium / Low / None

## Interrupt Support
- [ ] Pre-operation checks present
- [ ] Polling during blocking operations
- [ ] Cancel callbacks registered where applicable
- [ ] Cleanup on interrupt
- **Gaps Found**:
- **Severity**: Critical / High / Medium / Low / None

## Summary
- **Compliance Level**: Full / Partial / None
- **Highest Severity Finding**:
- **Recommendation**: Safe to use / Do not use in sandbox / Use with restrictions

## Specific Findings

| # | Location | Description | Severity | Remediation |
|---|----------|-------------|----------|-------------|
| 1 | | | | |
| 2 | | | | |
| 3 | | | | |
```

---

## Part 6: Implementation Priorities

**Every gap in sandboxing support is a potential security vulnerability.** When untrusted code can bypass sandbox restrictions, the entire security model is compromised.

When implementing sandboxing support, prioritize in this order:

### Priority 1: Security-Critical (Must Fix Immediately)

These gaps allow untrusted code to directly compromise the system or access unauthorized data:

- **Network SSRF vectors**: Any unprotected outbound connection enables attackers to access internal services, cloud metadata endpoints (169.254.169.254), or exfiltrate data
- **Filesystem escape**: Access outside sandbox root exposes credentials, other users' data, system files
- **Arbitrary file write**: Can lead to code execution, configuration tampering, or data destruction
- **Credential exposure**: Access to API keys, database passwords, certificates

### Priority 2: Denial of Service (Should Fix)

These gaps allow untrusted code to degrade or disable the system:

- **Indefinite blocking**: Operations that never timeout can hang worker threads/processes
- **Resource exhaustion**: Unbounded memory/thread usage can crash the host
- **Non-interruptible operations**: Malicious code that can't be stopped
- **Fork/exec without limits**: Process creation outside sandbox control

### Priority 3: Completeness (Fix When Possible)

These are lower risk but should still be addressed for defense in depth:

- **Minor filesystem operations**: stat, readdir on non-sensitive paths (information disclosure)
- **Localhost-only network**: Operations limited to loopback (still risky in containerized environments)
- **Timing/existence leaks**: Can reveal information about system configuration

---

## Appendix A: Exception Reference

| Exception | Subsystem | Meaning |
|-----------|-----------|---------|
| `FILESYSTEM-ACCESS-DENIED` | Filesystem | Path access blocked by policy |
| `NETWORK-ACCESS-DENIED` | Network | Connection blocked by policy |
| `PROGRAM-INTERRUPTED` | Interrupt | Operation interrupted by request |
| `SANDBOX-TIMEOUT` | Resources | The wall time or CPU time limit of the sandbox call that the thread runs was exceeded; raised by `qore_check_cancel()` like the interrupt, so a module that checks for cancellation needs no change (see [sandbox-resource-limits.md](sandbox-resource-limits.md)) |
| `SANDBOX-MEMORY-LIMIT` | Resources | The memory limit of the sandbox was exceeded; raised by `qore_check_cancel()` after a value grew beyond it, or by `q_sb_malloc()` / `q_sb_realloc()` before allocating |
| `SANDBOX-ERROR` | Resources | The limits of a call named in the exception (and in its `arg` hash) could not be enforced (no resources to track them) |
| `STACK-LIMIT-EXCEEDED` | Resources | The thread's stack guard was reached; with a sandbox stack limit, the guard of the sandbox call (see [sandbox-resource-limits.md](sandbox-resource-limits.md)) |
| `THREAD-CREATION-FAILURE` | Resources | Thread creation would exceed the thread limit |
| `SANDBOX-PATH-ERROR` | Filesystem | Path canonicalization failed |

## Appendix B: Header Reference

```cpp
// Main sandbox header
#include <qore/QoreSandboxManager.h>

// RAII helper for safe, ref-counted access to the sandbox manager
QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);   // policy checks of the current thread
QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);      // the governing sandbox (interrupts, limits)
QoreSandboxManagerHelper smh(pgm);                                 // specific program

// Convenience function for interrupt checking
bool qore_check_cancel(ExceptionSink* xsink = nullptr);

// Waits that end as soon as cancellation is requested (qore_thread.h)
int qore_cancellable_poll(struct pollfd* fds, unsigned nfds, int timeout_ms, ExceptionSink* xsink,
    const char* operation = "poll");
int qore_cancellable_openat(int dirfd, const char* path, int flags, int mode, ExceptionSink* xsink,
    const char* operation = "open");
int qore_cancel_wakeup_register(ExceptionSink* xsink, const char* operation = "wait");
int qore_cancel_wakeup_check(ExceptionSink* xsink, const char* operation = "wait");
void qore_cancel_wakeup_unregister();

// Deprecated: the polling interval for waits that cannot be woken directly
#define QORE_IO_POLL_INTERVAL_MS 500

// Access mode flags
#define QSEC_READ    (1 << 0)
#define QSEC_WRITE   (1 << 1)
#define QSEC_EXECUTE (1 << 2)
#define QSEC_DELETE  (1 << 3)
#define QSEC_CREATE  (1 << 4)
#define QSEC_ALL     (QSEC_READ | QSEC_WRITE | QSEC_EXECUTE | QSEC_DELETE | QSEC_CREATE)

// Network protocol flags
#define QSEC_NET_TCP  (1 << 0)
#define QSEC_NET_UDP  (1 << 1)
#define QSEC_NET_UNIX (1 << 2)
#define QSEC_NET_ALL  (QSEC_NET_TCP | QSEC_NET_UDP | QSEC_NET_UNIX)
```

## Appendix C: Related Documentation

- `design/cooperative-cancellation.md` - Unified cancellation API, implementation patterns for binary modules, and thread cancellation design
- `doxygen/lang/222_sandboxing.dox.tmpl` - User-facing sandboxing documentation
- `examples/test/qore/security/sandbox-manager.qtest` - Test cases demonstrating expected behavior
