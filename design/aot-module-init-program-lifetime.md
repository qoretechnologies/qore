# AOT Module Initialization and Program Lifetime

## Status

Implemented. This document records which `QoreProgram` owns the runtime state an
AOT module's initialization builds, and why that ownership is not the same for
every import of the same module.

Relevant code:

- `lib/QoreAOTRuntime.cpp` — `runAOTModuleInitForProgram()`,
  `registerAOTFunctionsFromSlotMaps()`, `buildContextFromSlotMap()`,
  `executeInitFunctions()`, `aotInitDescriptorNeedsExecution()`
- `lib/Function.cpp` — `UserSignature::setupFromAOTMetadata()`
- `include/qore/intern/qore_program_private.h` — `LocalVariableList`,
  `qore_program_private::createLocalVar()`
- `examples/test/ir/AOTModuleSharedClosureLifetime.qtest` — the regression test
- `examples/test/qore/classes/Program/program-memory.qtest` — the reclamation test
- `include/qore/intern/ModuleInfo.h` — `QoreBuiltinModule::~QoreBuiltinModule()`
- `examples/test/qore/misc/module-loader/aot-module-reinjection.qtest` — the shadow teardown test

## Two Programs, not one

Loading an AOT user module involves two Programs:

| Program | Lifetime | Holds |
|---|---|---|
| the module's own Program (the *shadow*) | the process, once the module is registered | the module's canonical namespaces, classes and constant entries; the code compiled module functions resolve against |
| each importing Program (the *target*) | whatever the caller decides | that Program's copies of the module's entries, plus whatever its own initialization produced |

`runAOTModuleInitForProgram()` runs for every target Program that imports the
module. It always registers against the **shadow** Program's root namespace —
class, global and constant lookups all resolve there — and then executes only
the initializers that target Program still needs
(`aotInitDescriptorNeedsExecution()`).

Exactly one of those runs is different: the first one claims the one-time
population of the shadow (`write_shadow`, guarded by
`AotModuleState::shadow_init_state`). That pass writes the module's own entries,
which every later importer then shares and reads for the rest of the process.
Every later pass writes only its own Program's entries.

## The rule

`LocalVar` storage is a **per-Program arena** — `LocalVariableList`, a
`std::deque<LocalVar>` in `qore_program_private`, cleared wholesale by
`waitForTerminationAndClear()`. A `LocalVar*` is therefore valid exactly as long
as the Program that created it, and nothing that outlives that Program may hold
one.

**Local ownership follows what the pass can publish.**

- A per-Program pass owns its locals in the target Program. Nothing it builds
  escapes that Program, so the storage is reclaimed at teardown — which is what
  keeps repeated short-lived imports of an AOT module bounded (#5381).
- The shadow-populating pass owns its locals in the module's own Program. What
  it builds is reachable from process-lifetime state, so the storage has to live
  that long. The pass runs at most once per module per process, so this is a
  bounded one-time cost rather than per-import growth.

The same rule governs a retained execution context: a context is bound to the
Program whose locals its slots name, so a recovery record that keeps one past a
per-Program pass hands it to that Program (see
`design/aot-constant-init-recovery.md`).

## What the rule prevents

The escaping object that matters most is a closure inside a module constant —
`SqlUtil::DefaultOpMap` is the canonical example. Its `UserClosureFunction` is
built during AOT init from the slot map, its signature `LocalVar`s come from
`UserSignature::setupFromAOTMetadata()`, and its body IR is kept lazy: the IR is
deserialized on the closure's **first call**, which re-reads those `LocalVar`s
and the Program recorded as their owner (`QoreAOTLazyClosureIR::local_owner_pgm`).

The value produced by the shadow-populating pass is stored in the module's own
`ConstantEntry` and shared with every later importer, which does not re-run the
initializer because the entry already has a value. Owning those locals in the
first importing Program therefore left the shared closure pointing into a freed
arena the moment that Program was destroyed, and the next call anywhere in the
process read freed memory.

Nothing at the call site shows it. The failing code loads an ordinary module and
calls an ordinary constant closure; the Program that poisoned it may have been
created and destroyed by unrelated code much earlier, and a throwaway `Program`
used to inspect or validate something is an ordinary pattern. The result was a
process kill, not a failed request.

## Tearing down the shadow Program

The shadow Program is released when the module manager deletes the module at exit:
`~QoreBuiltinModule()` sets the module context name and calls the module's delete function,
`qore_aot_module_delete()`, which finds the module's state in `aot_module_map` by that name. The map is
keyed by the feature name the module was initialized with. A reinjection
(`Program::loadApplyToUserModule()` with the reinject flag) keeps the original module under a unique name
such as `!!orig--Qorize-1` (`QoreModuleManager::reinjectModule()`), so the destructor sets the feature name
it saved when the module was loaded (`QoreBuiltinModule::feature`), not the module's current name; with the
current name, the lookup found nothing and the original's shadow Program was never released.

`aot-module-reinjection.qtest` compiles a module whose constant initializer registers a thread
initialization closure holding an object that reports its destruction, reinjects the module twice in a
child process, and checks that each original and copy reports one destruction at exit.

## Testing

### Runtime method lookup during initialization

Module initialization executes arbitrary Qore code while the importing thread owns
the target Program's parse lock. Runtime method lookup must not acquire that lock:
an initializer can wait for another thread whose method lookup reads the same
Program, creating a cycle. The same cycle occurs when a loader waits for an AOT
shadow initializer which calls a method in the loader's Program.

`qore_class_private::getMethodForEval()` uses `ProgramRuntimeParseAccessHelper` to
retain the owning Program during a cross-Program lookup and select its context.
`RuntimeNamespaceReadLocker` fences the declaring namespace while reading committed
methods. The guard ends before method execution, so user code cannot retain a
namespace read lock across a later import. Static lookups and callable-method
predicates use the same namespace reader guard instead of taking parse ownership
of the incidental thread-current Program. Deleted-Program rejection, private
access, and illegal explicit constructor/destructor checks remain in place.

The declaring namespace is shared by all copies of a class and is destroyed with
the Program that owns it while copies in other Programs are in use (qore#8155).
`qore_class_private::decl_ns` is private and atomic and written under `dataLock()`; the owning
Program is looked up once under that lock, which `namespaceDeleted()` also takes
before the namespace is destroyed, and cached with its ID.  Readers that need only
the Program (`QoreClass::getProgram()`, the method-call context) use the cache and
reference the Program by ID; readers that dereference the namespace (the lock
above, `getNamespace()`, `getNamespacePath()`) go through
`qore_class_private::enterNamespace()`, which enters the owning Program without
switching to it unless the thread is in it already, as a Program destroys its
namespaces only once no thread is in it.  A root namespace clears the namespace of
the classes declared in its tree before its own data is destroyed.

Only the wrapper that created a class (`qore_class_private::cls`) moves with its
namespace: when a namespace is merged into another one (`assimilate()`,
`runtimeAssimilate()`), a copy of a class whose data it shares with the class of
another Program (the copy of a binary module's namespace, for example) stays in
the namespace that declared it, which belongs to that Program (qore#8565).  A class
whose namespace was destroyed with the namespace tree of its Program
(`qore_class_private::ownerDeleted()`) has no static methods to find and no
callable methods, and its code is restricted; `QoreClass::findMethod()` still finds
its normal methods for the objects that outlive the Program, whose calls are
refused with `PROGRAM-ERROR` (qore#8592).

Hashdecls and enums outlive their namespace as classes do (qore#8591).  The
namespace of a hashdecl is held in a cell (`typed_hash_decl_private::ns_cell`) that
a generic hashdecl shares with its concrete instances, so that it is set and cleared
for all of them at once; the namespace of an enum is held by the enum.  Each is
written under a lock of its own (`nsLock()`: a stripe of `qore_class_data_lock()`,
of the cell or of the enum), which the root namespace takes when it clears them
(`clearClassNamespaces()` clears the hashdecls and enums of its tree with the
classes).  Readers that need only the path, the Program or the wrapper read it under
that lock (`withNamespaceLocked()`); readers that dereference the namespace
otherwise go through `enterNamespace()`, which calls
`QoreNamespaceEntry::enterDeclNamespace()`: nothing is taken for a namespace that no
Program owns or that the current Program owns; otherwise the runtime namespace lock
of the root is referenced under the declaration's lock and its read lock taken, as
for a class, and a thread unknown to Qore gets no namespace.  The reflection objects
look up the namespace of their class, hashdecl or enum in their own Program under
such an entry (`qore_program_find_decl_namespace()`), as it can belong to another
Program that destroys it in another thread.

Cold AOT calls also build their slot contexts at runtime. That construction uses
Program access and a namespace reader lock, not parse ownership. The existing
per-variant and per-metadata resolver mutexes serialize context publication and
resolution caches. A separate recursive `runtime_metadata_lock` protects the
Program's local-variable arena, interned strings and locations, and shared AOT
`self`/`argv` locals. It is held only for metadata operations, never across name
resolution or user execution. Recursion allows signature interning to allocate
locals through the same guarded arena API. Teardown clears these arenas after
all Program users have left.

Nothing reached from context construction may take parse ownership either. A
module loader owns the target Program's parse lock first and then takes the root
namespace write lock to merge the module (`RuntimeNamespaceMergeLocker`), so a
reader that holds the namespace read lock and then waits for the parse lock
deadlocks against it. Two such paths existed after the method-lookup fix:

- `qore_aot_resolve_variant_from_arg_type_signature()`: a call the parser left
  unbound (for example a self call to an abstract method) serializes argument
  types. When `runtimeFindVariant()` rejects them for a single-variant method,
  for example a hashdecl value for an optional hashdecl parameter, the resolver
  falls back to `parseFindVariantNoDiagnostics()`. That fallback reads only
  committed variants, signatures and the current Program's parse options, so it
  selects the Program with `QoreProgramContextHelper`.
- `read_expr_closure_create()`: closures nested in deserialized IR, such as an
  inner closure created when an outer closure's IR is materialized on its first
  call, construct the `UserClosureFunction` with the same Program selection as
  the `CLOSURE_CREATE` slot reader. Signature locations, strings and locals use
  the runtime metadata lock.

Callers keep the Program alive: lazy context materialization holds Program
access, closure calls run in the closure's Program, and module registration
runs in the owning loader. A second `ProgramRuntimeParseAccessHelper` would add
only a failure mode while the Program is being parsed.

Debug builds count the runtime namespace read locks each thread holds
(`qore_root_ns_private::runtime_namespace_read_depth`).
`qore_program_private::lockParsing()` asserts that a thread waiting for parse
ownership holds none, unless it already owns parsing, so this inversion fails
immediately instead of hanging.

`examples/test/qore/misc/module-loader/runtime-method-lookup.qtest` reproduces the
cycle with source and AOT modules. For example, one thread runs
`LookupHost::Probe::load()`, whose dependency initializer signals a queue and waits for a
second queue. The reader receives the first signal, calls
`call_object_method(probe, "value")`, and releases the initializer. The signal
proves that parse ownership is held before lookup; no timing sleeps are used.
Separate bounded child processes cover instance, self, static, inherited, and
callable lookups, plus private, missing, and explicit constructor errors. Cold
closure calls and eight simultaneous cold readers exercise context construction
and publication while the loader still owns parsing. The `abstract-hashdecl` case
makes a cold AOT call whose context resolves an abstract self call through the
parse-equivalent fallback, and `nested-closure` (run with
`QORE_DISABLE_AOT_NATIVE_CLOSURES=1`) materializes an outer closure's IR that
creates an inner closure. Both hung before the fix; after the reader returns,
the loader finishes and merges `LookupDep` under the namespace write lock.

### Shared closure lifetime

`AOTModuleSharedClosureLifetime.qtest` compiles a module whose public constant
holds closures, loads it into a Program that is then destroyed, and uses it from
another Program. The probe runs in its own process, so a crash shows up as a
missing completion sentinel instead of killing the test run, and the same module
loaded from source is asserted as a baseline.

Freed arena storage still reads back intact if nothing reuses it, which makes the
defect silent in a small script — the original report needed a large application
to crash. The probe therefore creates a run of throwaway Programs between the
destruction and the call: each loads the module and parses locals of its own,
recycling the freed arena so the stale read lands on unrelated data.
