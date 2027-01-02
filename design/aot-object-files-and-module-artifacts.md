# AOT Object Files and Module Artifacts

## Status

The `.qo` object-file pipeline is implemented in `qcc` and the AOT runtime.
This document records the current design contract rather than the historical
phase plan.

Relevant code:

- `qcc-main.cpp`
- `include/qore/intern/QoreAOT.h`
- `include/qore/intern/QoreAOTBinary.h`
- `lib/QoreAOT.cpp`
- `lib/QoreAOTRuntime.cpp`
- `lib/QoreAOTBinary.cpp`

## Artifact Types

| Artifact | Produced by | Purpose |
|---|---|---|
| Executable | `qcc -o app script.qr` or `qcc -o app *.qo` | Native launcher for a Qore script/app |
| `.qmod` | `qcc -m Module.qm` or `qcc -m qlib/Module` | Loadable binary user module |
| `.qo` | `qcc -c file.qr` / `file.qc` / `file.qm` | Relocatable object containing native code and AOT metadata |
| `.qoa` | `qcc -a --context=DIR *.qo` | Static archive exposing `qore_qoa_register_all()` |

`qcc -a` writes a `.qoa` with LLVM's archive writer, in the host linker's
format (Darwin on Apple platforms, the big archive format on AIX, GNU
elsewhere) and with a symbol table; the members are the glue object and the
given objects, named after their files, in that order. The archive is
deterministic: member headers record no modification time, owner or group and
mode 644, so the same objects give the same archive however long after they
were built and by whom. The system `ar` is not used, because what it records
differs between implementations: GNU `ar` records each member's time, owner,
group and mode unless given `D`, and Apple's `ar` zeroes only the times, and
only when `ZERO_AR_DATE` is set.

`.qo` is both object code and declaration carrier. It contains compiled native
functions plus enough AOT metadata for later compile/link stages to preload
cross-file declarations.

## Object Registration

Script-context `.qo` files expose registration entries that a host or
qcc-generated glue object calls to add metadata and native function tables to a
`QoreProgram`.

Per-file module `.qo` files produced with `--context=DIR` are intermediate
fragment carriers. They do not emit the module self-registration ABI; `qcc -m
--from-objects` reads their fragment symbols and synthesizes a single `.qmod`
registration path.

Batch registration uses the multi-deserializer:

1. Open all metadata blobs and create namespace/class/hashdecl/typedef shells.
2. Resolve types and base classes across all sessions.
3. Register constants across all sessions.
4. Resolve own members, then inherited members.
5. Deserialize functions, methods, globals, static members, and init functions.
6. Commit class structures and run final fixups.

The cross-session barriers are required because one `.qo` can reference classes,
constants, or members declared in another `.qo`.

### Every Slot Of The Code Is Assigned By The Slot Map Walk

`qcc -m --from-objects` is a metadata-only compile: it writes the slot tables of the module (the local, global,
expression, lvalue path and regex case slots of each function) from the slot map walk alone
(`buildAOTSlotMap()`, `lib/QoreAOT.cpp`), without lowering the code of its objects again.  The code of a `.qo`
uses the slot indices of the map that its own compile built, so the walk must assign every slot that the code
generation uses, in the same order: a slot assigned only while the code is generated is missing from the linked
module's tables, and the code reads past them (the expression slots of `find`, qore#8332).

`AOTSlotMap` enforces it.  `QoreIRToLLVM::lowerFunction()` brackets the code generation of an AOT function with
`AOTSlotMap::beginCodegen()`/`endCodegen()`; each get-or-assign accessor records a slot that it assigns in
between (with the file and line of its call), and the compile fails with an internal AOT error that describes the
slots.  The call targets of the overrides that the code imports (`getAdditionalMethodSlot()`, #5578 step 5a-1) are
exempt except in a per-file object: the batch analysis of the code generation selects them, and the tables of an
image compiled whole are written from the map.  The outermost lowering checks the slots before it commits the
function, so a function that fails the check is removed from the LLVM module like any other failed lowering, and
its caller can lower it again.  The error stays in the map (`AOTSlotMap::codegen_error`): a function whose
outlined lowering fails is lowered again without outlining from the same map, which then has the slots that the
failed lowering assigned, so the second lowering would not assign them and would hide the violation.  A debug
build's test hook (`QORE_AOT_TEST_CODEGEN_ASSIGN_SLOT=<function>`) makes the code generation of a function assign
a slot, for `examples/test/ir/AOTSlotMapGuard.qtest`.

The walk's slots match the code's only if the walk and the code are the same qcc's, so the links that combine
module objects (`qcc -m --from-objects` and an archive, `qcc -a`) refuse an object whose build information records
another AOT runtime identity than the linking qcc's (`check_link_inputs_runtime_identity()` in `qcc-main.cpp`): the
linked module records the linking qcc's identity, so the loader could not refuse it later.  Each input must have at
least one module fragment (a `qore_aot_<module>_<file>_fragment_blob` symbol), and each fragment must be metadata
that the linking qcc reads, with its identity, as an input's identity cannot be known otherwise: an input that is
not an object or has no fragment is refused, and one whose fragment has a format that this qcc does not read (or fails
its checksum) is refused with the reader's error.  A link of script
objects does not check it: each script object registers with its own identity, which the runtime checks
(`AOT-RUNTIME-MISMATCH`).
IR whose code only a compile that generates code walks (the separately lowered IR of a generic fast entry) is
walked with `buildAOTCodegenOnlySlotMap()`, which fails the same way if the IR needs a slot that the walks of
every compile mode did not assign, or gives one of the function's locals a slot other than the one that it has.

### Class-Static LValue Roots Resolve By Name, With A Load-Time Fallback

An AOT image cannot carry the parse-time `StaticClassVarRefNode` that a `ClassName::var` lvalue root normally
holds in `LVPathStep::ref_ptr`, so the step keeps only its symbolic `"ClassPath::varName"` name and
`LValueHelper::navigatePath()` resolves that name **in the program running the code** when the assignment
executes. That is deliberate: it keeps a module's writes aligned with `LoadStaticVar`-by-path reads after the
module's namespace is merged into an importing program, and it lets a standalone fragment reference a static
provided by a sibling `.qo` that is not registered yet when its context is built.

By-name resolution cannot see a class that is **private to its module**, because such a class never appears in
the namespace of the program that loaded the module. The static is therefore *also* resolved when the image is
loaded — in the program that owns the code (`local_owner_pgm`, else `pgm`) — and kept in
`LVPathStep::aot_static_var_info`, which `navigatePath()` uses only when the by-name lookup fails. Resolution at
load time is best-effort: a class that is not registered yet simply leaves the field null and the symbolic path
remains the only mechanism.

The three restore sites that must populate the field are `buildContextFromSlotMap()` and
`deserializeIRInstruction()` in `lib/QoreAOTRuntime.cpp` and the `LValuePath` case in
`lib/QoreAOTInstRegistry.cpp`. Only a *dynamic* lvalue path reaches this code — a constant hash key such as
`Holder::smap{"k"}` is lowered differently — so a regression test must use a variable key; see
`examples/test/ir/AOTModulePrivateClassStatic.qtest`.

### Constructor calls retain lexical access context

Constructor slots record the expression's declaring class in
`QoreAOTCallTarget::class_ctx`. A global function records a null class; closure
slots use the enclosing lexical class supplied with their runtime binding. Both
constructor argument-ownership paths install this context with
`ClassOnlySubstitutionHelper` while resolving and executing the call, restoring
the caller's context even when argument conversion or a constructor fails.

A fast static entry can execute while an unrelated instance caller's implicit
class remains active. Dynamic constructor overload selection must not inherit
that caller's private access, or lose the callee's legitimate private access.
The slot therefore records the lexical owner, not the class being constructed.
This uses existing runtime slot storage and requires no artifact-format change.
`examples/test/ir/AOTConstructorClassContext.qtest` covers typed private overloads,
instance-member operands, static closures, access denial from another class and
global code, and successful reuse after constructor failure in source and
source-stripped compiled modules.

### Restored Expression Trees Are Already Parse-Initialized

Expression trees restored from an AOT image (class member initializers, static
var and global initializers, default argument values) are rebuilt by the AOT
expression readers in their **post-parse-init** form: target classes and methods
are resolved, pseudo-method calls are tagged, and argument lists are already
resolved via `resolveParseArgs()`. Nothing may parse-initialize them again.

Two independent paths would otherwise do exactly that, and both are blocked by
marking the deserialized declaration as already parse-initialized:

- static class vars: `resolveStaticMembers()` calls `QoreVarInfo::parseInit()`
  before installing the serialized value, so the later `parseInit()` from
  `qore_class_private::copy()` during a class merge is a no-op
- instance class members: `resolveInstanceMembers()` calls
  `QoreMemberInfo::setParseInitDone()`. The trigger is any class subclassed
  either inside the same module or by the code loading it:
  `importInheritedMembers()` → `qore_class_private::initializeMembers()` →
  `BCNode::initializeMembers()` → `parseImportMembers()` calls
  `QoreMemberMap::parseInit()` on the **base** class to guarantee parent members
  are initialized before merging (issue #2657), which walks straight into the
  restored trees. Re-initializing a restored tree aborts on
  `!pseudo && !pseudoTypeInfo` in `MethodCallNode::setPseudo()` in debug builds
  and silently re-resolves call targets in release builds.

The asserts in `MethodCallNode::setPseudo()` and
`AbstractMethodCallNode::parseSetClassAndMethod()` are the only thing reporting
a violation of this invariant; they must be kept.

### Restored Expression Trees Resolve Symbols in a Late Phase

A restored tree can reference any symbol in the module, so it can only be
rebuilt once every symbol it might name is registered. Registration is
incremental — `deserializeFunctions()` adds each function to its namespace only
after reading that function's own variants, and the FUNCTIONS section is written
in `func_list` hash order — so "is the referenced symbol registered yet?" has no
stable answer mid-phase.

Trees are therefore captured as raw blobs and resolved in a dedicated late
phase rather than in place:

- BCA (base-class constructor argument) blobs → `resolveBCAExpressions()`
- general expression-tree param defaults (`VT_EXPR_NATIVE`) →
  `resolveNativeExprDefaults()`, via `PendingNativeExprDefault`; the signature
  slot holds a non-`NOTHING` placeholder in the interim so `hasDefaultArg()`
  stays true and overload resolution still treats the parameter as optional
- static-method param defaults → `PendingStaticMethodDefault`, resolved in
  `finalizePreIndex()`

Both `resolveBCAExpressions()` and `resolveNativeExprDefaults()` run in
`finalizePostIndex()`, after `commitDeserializedClasses()` and
`rebuildAOTRootIndexes()`, and before any module init function executes. Adding
a new deferred-tree kind means adding it to that phase, not resolving it earlier.

## Compile-Time Preload

`qcc -c -L<dir> file.qr` scans `.qo` files in preload directories and preloads
their declaration metadata before parsing `file.qr`. This gives Qore the C-style `.o + .h`
workflow without separate header files.

The preload step must not execute user code. It only creates declaration shells
needed for parse-time name and type resolution.

### Cross-File Body Contracts Are Body Dependencies

Batch script compiles and `-L` preload let a caller consume a callee's lowered
body contract from another object. The contract can provide a `_fast` entry (a
hidden, direct, unboxed-argument entry point), or an importable scalar, string,
collection, aggregate, or object-operation summary that replaces the call
entirely. This is not a declaration dependency, it is a dependency on the
callee's **lowered body**:

- the fast entry exists only while that body stays eligible for one, and
- the emitted call sequence bakes in the body's ABI and effect summary
  (parameter/return kinds, cache-invalidation and runtime-local effects,
  importable scalar/string/aggregate body summaries).

A body-only edit therefore changes or removes the fast entry while the callee's
declaration hash and standard entry symbol are untouched. Two rules keep that
sound in incremental builds:

- an object that consumes a cross-file body contract records the callee's
  source file as a build dependency, so the caller is recompiled whenever the
  callee's body changes. Without it the caller can keep an undefined reference
  to a removed `_fast` symbol or machine code folded from an obsolete summary;
- imported body-summary provenance is transitive. If `top.qc` folds a summary
  from `middle.qc`, and that summary incorporated `leaf.qc`, `top.qo` records
  both sources even when no native symbol from either callee survives;
- fast-entry metadata is never imported from a preloaded `.qo` whose recorded
  source hash no longer matches its on-disk source. A stale sibling describes a
  body that is about to be replaced, so importing from it would make the result
  depend on the order in which the build recompiles the two objects. Staleness
  must be *proven* — a missing source or a missing hash leaves the sibling
  usable.

Each symbol-index body-contract record carries its sorted, duplicate-free
`body_dependency_files` provenance. Ordinary cross-unit references stay
dependency-free: they resolve by name at load/register time, so a stale
dependent picks up the new provider automatically.

Starting with symbol-index version 37, each exportable lowered body contract
also has a deterministic `body_contract_hash`. An object that imports a fast
entry or body summary records the provider path, source file, and exact hash as
a `native_body` import. Both the explicit link planner and ordinary script
object linking reject an unresolved, ambiguous, or hash-mismatched body
contract. This preserves incremental build correctness even when a build tool
does not rebuild a caller after a provider body changes. Source-only edits that
leave the lowered contract unchanged retain the same hash and remain link
compatible.

## Embedded Source Modules in an Executable

A user module required by source path — `%requires ../qlib/Mod.qm`, or any
absolute path — is *embedded*: because its file lies outside every effective
module dir, `qcc -o app script.qr` compiles the module's code into the
executable instead of leaving it to `runTimeLoadModule()`. A module required by
name from inside the module path is not embedded; it stays a runtime
dependency, and the executable refuses to start without it.

An embedded module is visible to the compiler through two namespace trees, and
both must be walked:

| Tree | Holds | `compile_module` | Symbol namespace |
|---|---|---|---|
| The main program's root namespace | the module's **exported** items, imported into the importing program | `""` | unprefixed |
| The module program's own root namespace | **every** item, exported or not | the module name | `_qaot_<Mod>_` |

The two overlap: an exported item appears in both. It is one
`AbstractQoreFunctionVariant`, because namespace import copies functions and
variants **by reference**, and both walks derive the identical
`getVariantKey()` string from it.

The ownership rule follows from that overlap:

> An exported item is compiled **once**, by the main-program walk, under the
> unprefixed symbol namespace. Only items that walk cannot see — a module's
> private functions and methods — are compiled under `_qaot_<Mod>_`.

Body emission enforces this with a shared `compiled_keys` set. Fast-entry
*declaration* must obey the same rule, so both walks discover into one shared
batch-callee map and one shared declared-key set, before either emits a body.
Discovering per walk instead declares a second, module-prefixed `_fast` symbol
for every exported item whose body the other walk already emitted; that symbol
never receives a body, and a module-private caller compiled by the second walk
binds its call straight to it. LLVM rejects the result — `Global is external,
but doesn't have external or weak linkage!`, naming only a mangled symbol — and
an entry that survived to the linker would be an undefined reference instead.

Two consequences worth keeping:

- a batch-callee map must never be passed as `nullptr` to a body walk that a
  discovery pass has already run for. A null map makes the walk build its own
  under its own `compile_module`, which is exactly how the duplicate namespace
  appears. A non-null map is also the safe default for an unknown variant: it
  is simply not fast-entry eligible, and the call falls back to standard
  dispatch;
- both discoveries must complete before any body is emitted, because
  re-walking the shared map erases and recreates every declaration and requires
  each one to still be bodyless and unreferenced.

`local_module_names` is the one set that decides what is embedded, and every
consumer must honour it. The serialized namespace tree keeps an embedded
module's items because they cannot be loaded by name; for the same reason the
executable's **dependency list must not name the module itself**. What the
executable inherits instead is everything the embedded module depends on,
hoisted into its own list. Listing the module made a successfully compiled
executable refuse to start with `requires module '<Mod>', which could not be
loaded`, even with the `.qm` sitting next to it, because the name never
resolves outside the module path.

Before verification the executable path audits every `approach_b_eligible`
entry: a fast-entry symbol that is still a declaration is erased when nothing
references it, and reported against its Qore item when something does. This is
the executable-side equivalent of the per-file objects' unused-declaration
prune, and it keeps any future divergence between a discovery verdict and the
real lowering's verdict from surfacing as an LLVM verifier message.

## Module Aggregation

`qcc -m <module-dir>` is the preferred clean-build path for split-directory
modules. It parses the module once and emits one `.qmod`.

`qcc -m --from-objects --context=<dir> *.qo` remains the object aggregation
path for workflows that need per-file object granularity, but it is not the
default standard-library module build path.

## Metadata Compatibility

Every AOT metadata blob carries:

- QORD magic and format version.
- Qore producer version.
- Maximum IR opcode ID.
- AOT feature flags.
- Module dependencies and reexports.
- Program metadata such as execution class where applicable.
- Module path prepend/append lists.
- Optional build information for diagnostics.

Loaders must reject metadata requiring unsupported features or newer opcodes.

From format version 43 (`QORE_AOT_METADATA_CHECKSUM_VERSION`), the encoded
metadata (compressed, when it is compressed) is followed by its XXH64 checksum
(seed 0, little-endian u64), and the header flags have
`QORE_AOT_FLAG_METADATA_CHECKSUM` (qore#6451). The writer appends it
(`qore_aot_seal_metadata()`; the compression of the metadata recomputes it over
the new encoding), and `QoreAOTBinaryReader::open()` checks it before it reads
anything else, for the module loader and for qcc's reads of object data alike.
The checksum of a module's metadata is computed once per load: the metadata
that `QoreAOTDebugMetadata` keeps for lazy and debug IR (or its copy of it) is
opened again with `verify_checksum` false, as the reader of the module checked
it.
Metadata that does not match is refused as a whole ("the AOT metadata does not
match its checksum"), and its module is not loaded, as a module whose metadata
cannot be read: the source module is loaded instead when there is one. The
checksum detects metadata changed after qcc wrote it; it is not a signature.
The readers still check every read and value of the metadata (qore#6265,
qore#6451): tests that patch the metadata of a module set its checksum again
with `qore-aot-reseal` to check them.

Native `.qmod` code has an additional ABI contract independent of the metadata
format and the C/C++ binary-module API. Generated module descriptors encode the
exact `QORE_AOT_MODULE_ABI_VERSION` in a tagged form of the existing module
API-minor argument; this preserves the descriptor helper's C ABI and makes an
older runtime reject a newer AOT module as an unsupported module API. A current
loader decodes and validates the AOT revision before running generated
initialization code. A descriptor produced before this contract reports version
zero and is rejected with a rebuild diagnostic. The revision versions the
descriptor protocol only; whether the generated code itself can run against the
loading libqore is decided by the runtime identity below. Metadata-only backward
readers remain governed by their format and feature versions.

## AOT Module Runtime Identity

Generated code depends on the exact runtime it was compiled against: the
signatures and ownership rules of the `qore_rt_*`/`qore_aot_*` helpers it calls,
the layout of the slot maps and metadata the runtime reads back, and the IR
semantics the lowering assumed. A manually bumped revision does not track that
contract reliably, and a stale module that loads fails later, far from the
cause (for example in a data provider factory of a module whose qmods were
compiled by a libqore installed earlier). So the contract is identified
automatically:

- **Identity.** `cmake/QoreWriteAOTRuntimeIdentity.cmake` hashes (SHA-256) the
  source entries of the `qcc-format` fingerprint (path, size and content hash of
  every file in `_qcc_format_sources`; see Build-System Contract) into
  `include/qore/intern/qore_aot_runtime_identity.h` at build time;
  `lib/qore_aot_runtime_identity.cpp`, a separate translation unit like
  `qore_git_revision.cpp`, defines it as `qore_aot_runtime_identity`. The
  fingerprint's `@build-config` entry (build type, compiler, flags) is left out:
  it decides whether in-tree qmods are rebuilt, but code generation does not
  depend on it, so a debug libqore loads qmods compiled by a release libqore
  built from the same sources. A change to a file that is not fingerprinted
  never changes the identity, so rebuilding libqore for unrelated fixes keeps
  every installed AOT module loadable.
- **Domain and restriction values.** A module records the functional domains
  that its code uses, those its header declares, the parse options of its
  header and of its module commands and the restrictions of its dependencies as
  the bits of `include/qore/Restrictions.h` (`QDOM_*`, `PO_*`) and of
  `lib/QoreParseOptions.cpp` (the extended options above bit 63, and the masks
  of the positive and free options, with which the loader compares them), which
  are therefore in `_qcc_format_sources`: a change of a value, of a mask or of
  the restriction that a domain maps to changes the identity (qore#7526).
- **Layout of the values tested inline.** The private data of lists, hashes and
  objects (`qore_list_private.h`, `QoreHashNodeIntern.h`, `QoreObjectIntern.h`)
  is not fingerprinted, so AOT code never compiles its offsets in. The inline
  tests that read it (the live-value check of a guarded call, qore#7850, and the
  weak share test of a store, qore#7342) read them from `qore_rt_value_layout`
  (`QoreValueLayout`, `include/qore/intern/JITRuntime.h`), which `qore_init()`
  fills from the running libqore (`qore_init_value_layout()`); when that
  libqore does not know the layout (`known` is 0) the code calls the runtime
  helper of the test (`qore_rt_value_is_live()`,
  `qore_rt_value_is_weak_shared()`, `qore_rt_value_needs_view_copy()`). The symbol is referenced weakly: with a
  libqore that does not have it, the code reads a private table of an unknown
  layout (all 0) in its place, so that the libqore refuses it with its own error
  instead of failing in `dlopen()`. The code reads the table through a private
  pointer (`qore_aot_value_layout_ptr`), which a constructor of the code
  (`qore_aot_value_layout_init`, in `llvm.global_ctors`) sets to the table or to
  the unknown one when the image is loaded, before `qore_init()` fills the
  table and before any of its code runs: its loads, and those of the fields,
  are invariant, and each function makes them once, in its entry block, which
  dominates every use (`QoreIRToLLVM::valueLayoutTable()`,
  `valueLayoutField()`), so that no loop reads the layout. They are not left
  to LICM, which takes a load that a loop does not execute on each iteration
  out of it only if it can speculate it: LLVM 23 does not take the
  `!dereferenceable` metadata of the loaded pointer as proof for a load in a
  loop with a call that may free memory, and the loads through the weak
  symbol, which may be null, are never speculatable. A change of
  that private data therefore needs no new identity (qore#7946). JIT code takes
  the offsets of the running libqore as constants. A debug build of the library
  leaves the layout unknown with `QORE_DEBUG_VALUE_LAYOUT_UNKNOWN`, for the
  tests of that path (`examples/test/ir/AOTValueLayout.qtest`).
- **Builtin functional domains.** An AOT module records the functional domains
  that its code used when it was compiled (`FUNCTIONAL_DOMAIN`), and loading it
  into a restricted Program checks that record; the builtins that it calls are
  not looked at again. The fingerprint therefore has an `@builtin-domains`
  entry: `cmake/QoreWriteBuiltinDomainTable.cmake`, run by `qcc-format-version`
  before the fingerprint, writes `qore-builtin-domains.txt` from the
  qpp-generated sources of libqore that every configuration has (the
  registration lines of the builtin functions, classes and methods that name a
  domain other than `QDOM_DEFAULT`, and the parent classes of the builtin
  classes, which give them their domains, also those with type arguments, each
  with the name of its file). A
  builtin that gains, loses or changes a functional domain changes the
  identity, so a module compiled before is refused (and its source, which the
  loader tries instead, is checked against the new domains), while a change of
  the code or documentation of a builtin does not (qore#7508). A change of the
  name or signature of a builtin that has a domain, or of the parent classes of
  a builtin class, changes it too. These changes are made in `lib/*.qpp`, whose
  paths are not in `qcc-format-source-labels.txt`: a check of whether a change
  is fingerprinted counts a change of the `dom=` of a declaration, of a
  declaration that has one, or of the `vparent` of a class as well. The
  optional `lib/ql_alloc_tracking.qpp`, the builtins that libqore registers in
  hand-written code (the debug hooks of `lib/ql_debug.cpp`, all
  `QDOM_DEBUG_HOOK`, which only debug builds have) and those of binary modules
  are not covered.
- **Recording.** The generated module descriptor calls
  `qore_aot_fill_module_runtime_identity()` after `qore_aot_fill_module_desc()`
  with the identity of the compiling libqore (descriptor revision 2). Every
  AOT module goes through that descriptor: loadable `.qmod`s, `.qmod`s
  aggregated from objects (the glue object carries the descriptor), `.qoa`
  archives and executables registering embedded modules with
  `qore_aot_register_into_program_v2()`. The identity is also written to each
  metadata blob's `BUILD_INFO` (`aot-runtime-identity`) for inspection, and
  `qcc --version` prints it.
- **Checking.** `QoreModuleManager::loadBinaryModuleFromDesc()` refuses an AOT
  module whose descriptor revision or identity differs from the runtime's,
  before the module's initialization runs, with a `LOAD-MODULE-ERROR` naming the
  module, both identities and the libqore version and asking for a rebuild with
  the qcc of the installation. The check does not apply to ordinary binary
  modules (`is_aot` is false), so C/C++ modules are unaffected. As with any
  binary-module failure, the loader falls back to the source module when one is
  installed beside the artifact, with a `BINARY-MODULE-SOURCE-FALLBACK` warning.

The identity is exactly as complete as the fingerprint, whose membership is
audited at configure time, so keeping the generated-code contract in
fingerprinted files is what keeps the check correct: a change to a runtime
helper called by generated code normally changes its declaration in
`QoreIRToLLVM.cpp`/`QoreAOT.cpp` as well. Because every fingerprinted change
also rebuilds in-tree qmods, the identity changes exactly when in-tree artifacts
are regenerated; artifacts built outside the tree (module-jni, applications, packaged
modules) must be rebuilt after installing a libqore with a different identity.
Tests compile a module for a different runtime with
`QORE_AOT_TEST_RUNTIME_IDENTITY` (`examples/test/ir/AOTModuleContextPath.qtest`).

The descriptor references `qore_aot_fill_module_runtime_identity` weakly
and only calls it when it resolves. A libqore that predates the identity
therefore still maps a new module and runs its descriptor, and refuses it
with its own descriptor-revision error (`native ABI version 2 is incompatible
with runtime version 1; rebuild the module`) instead of failing in `dlopen()`
on an unresolved symbol.

Executables and script objects are checked the same way (issue #6898). The
generated `main()` of an executable passes the identity of the compiling
libqore to `qore_aot_run_v4()`, and the register functions of a script-context
`.qo` pass it to `qore_aot_script_register_v2()` and
`qore_aot_script_register_native_v2()`. Each compares it with
`qore_aot_runtime_identity` before anything else (one string comparison per
image): before the runtime is initialized for an executable, and before
anything of the object is read or registered for a script object. A mismatch
is refused with an `AOT-RUNTIME-MISMATCH` error on stderr that names the image,
both identities and the libqore version: the executable exits with status 2,
and a refused object makes the batch of its Program fail in
`qore_aot_script_end_batch()` (14) before anything of the batch runs. The older
entry points of executables (`qore_aot_run()`, `qore_aot_run_v2()`,
`qore_aot_run_v3()`) only refuse: an executable that calls one was compiled
before the check, so it records another identity than a runtime whose
fingerprinted sources define `qore_aot_run_v4()`. The public host API
`qore_aot_script_register()` reads the identity from the image's `BUILD_INFO`,
which opens the image once more before it is registered (the registration
already opens it once for each of its steps; the generated code never takes this
path).

The executable references `qore_aot_run_v4()` weakly and reports the mismatch
itself (with `write(2)`) when it does not resolve: the library could not be
loaded or predates the check. On macOS, `qcc` links executables with
`-weak-lqore`, so that dyld does not end an executable run with a libqore that
lacks a helper it imports (`Symbol not found`) before `main()` can refuse it.
On Linux the executables that `qcc` links bind every symbol at load (the
default toolchains of Ubuntu and of hardened Fedora builds link PIE executables
with `BIND_NOW`, and musl always binds at load), so a libqore that lacks a
helper the executable imports is reported by the dynamic loader before `main()`
runs; a libqore that has every helper but another identity, or lacks only
`qore_aot_run_v4()`, is refused by the check. Lazy binding (`-z lazy`) is not
used to extend this, as it would weaken RELRO. An executable linked statically
(`qcc -S`) references the entry strongly, as a weak reference would not pull it
out of `libqore_static.a`. The host that `qcc -o` writes for script objects
links libqore normally, so there a libqore that lacks a symbol the objects
import is still reported by the dynamic loader. A host that calls the register
functions of script objects without a batch only gets the error on stderr (they
return nothing); the refused object registers nothing. Tests:
`examples/test/ir/aot-runtime-identity/aot-runtime-identity.qtest`.

The definitions of the runtime helpers (`lib/JITRuntime.cpp` and the other
files that define `qore_rt_*` functions) are not identity sources: their
declarations are (`JITRuntime.h`, and the declarations that `QoreIRToLLVM.cpp`
and `QoreAOT.cpp` emit), so a change to a helper's contract changes the
identity, while a fix in a helper's body keeps every compiled artifact
loadable, as intended for runtime-only fixes. A libqore built without the
definition of a declared helper therefore keeps its identity; on macOS, where
executables link libqore weakly, such an executable fails at its first call of
the helper instead of in dyld. Such a library is a broken build, not a library
of another runtime contract, which the identity does not cover.

Outside the Qore tree, `QORE_USER_MODULE_AOT_RULES()` (cmake/QoreMacros.cmake)
makes every `.qmod` depend on a build-local `qcc-format.stamp` that
`cmake/QoreWriteQccRuntimeStamp.cmake` rewrites whenever qcc, `QORE_LIBRARY`
or the installed `qcc-format.stamp` changes. The rule records the identity
`qcc --version` reports in the AOT environment and fails before any module is
compiled when it reports none. Depending on the qcc executable alone was not
enough: installing a new libqore does not always reinstall qcc, so the qmods
kept the previous library's identity and the new library refused them. The
AOT environment's `LD_LIBRARY_PATH` (`QORE_GET_AOT_LIBRARY_PATH()`) is the
module build directory and the directory of `QORE_LIBRARY` only. The
configure-time `LD_LIBRARY_PATH` is not used: a path naming another Qore build
tree could make qcc compile for that tree's library, and a reconfigure with a
different environment (an install runs one) changed the generated commands, so
CMake removed the compiled qmods and the metadata before the install. A module
that needs other loader directories sets `QORE_QM_METADATA_ENV` (the complete
`NAME=VALUE` list used for the metadata extraction and the qcc runs) before
`qore_external_user_module()`/`qore_external_binary_module()`, which then
leaves it as set. `examples/test/ir/CMakeBuildHelpers.qc` (`CMakeBuildHelpers-*.qtest`) ("external AOT qmods
rebuild for a new Qore library ...") covers both.

Inputs of an aggregated `.qmod` (`qcc -m --from-objects`) are not checked
individually: the glue object records the identity of the aggregating qcc, and
the build-system contract below keeps the `.qo` inputs current.

### RPM Dependencies on the Identity

RPM packaging reads the referenced identity from allocated, read-only ELF
sections: `.qore.aot.runtime.v1` in libqore and `.qore.aot.module.v1` in compiled
modules. Each record is 64 lowercase hexadecimal SHA-256 characters followed
by NUL, with byte alignment. Linking objects can concatenate identical records;
conflicting identities are rejected. The compiler assigns the module section
after resolving the output target, leaving non-ELF formats unchanged. Normal
stripping preserves both sections and the strings used by the loader.

The RPM generator reads artifact data without executing it. libqore provides
`qore-aot-runtime(<digest>)(<ISA>)`; AOT modules require the exact same capability.
The digest is in the name, since RPM's numeric version normalization does not
preserve hash equality. Native-only modules keep their ABI and SDK version-floor
requirements. The SDK requires matching RPM helpers. A mandatory post-install
validation command rejects old or malformed AOT artifacts before RPM processing;
dependency-generator failures alone are nonfatal in RPM. See `rpm/README.rst`
for the build and transaction tests. The generator and the validation cover
libqore and the `.qmod` files of both module directories that the loader
searches: the system module directory (`%{_libdir}/qore-modules`) and the user
module directory (`%{_datadir}/qore-modules`), where packages built with a
`QORE_AOT_MODULE_DIR` override install them.

## AOT Module Builtin API Identity

A qmod's code can have the metadata of the builtin classes, functions and
constants that it uses built in, and that metadata is defined in libqore's qpp
files, whose code is not part of the runtime identity: the functional domains
that a class of the module inherits from a builtin base class are stored with
the class, the functional domains that the module's code uses are stored in
the image and checked against the restrictions of a Program loading it, and
the IR optimizer folds, hoists and merges calls of builtin variants by their
code flags and functional domains. So a module compiled before a builtin class
gained a functional domain keeps its old domains (a restricted Program that
would refuse the module's source at parse time loads the module), and one whose
call of a builtin function was folded keeps the folded value (qore#7183). Such
a module is out of date, as one whose source has changed:

- **Identity.** qpp writes the API metadata of a qpp file with
  `--api-metadata` (`<name>.api.json`): the metadata of `--metadata` without the
  documentation and the source path, so the names, parents, functional domains,
  code flags, signatures, access and modifiers of its classes and methods, and
  its functions, constants, hashdecls and enums. The libqore build writes it for
  every qpp file of the library (`qore_wrap_qpp_value(... APILIST ...)`), and
  `cmake/QoreWriteBuiltinApiIdentity.cmake` hashes (SHA-256) the names and
  contents of those files, in the order of their names, into
  `include/qore/intern/qore_builtin_api_identity.h`;
  `lib/qore_aot_runtime_identity.cpp` defines it as
  `qore_builtin_api_identity`. A change to the documentation or the code of a
  builtin method or function, or to any other source of libqore, does not
  change it. Builtin classes, functions and constants that C++ code defines
  without qpp are not covered.
- **Recording.** qcc records the identity of its libqore in the module metadata
  record (version 5, `QoreAOTModuleFileInfo::builtin_api_identity`; see
  "Module Metadata Section"), and in `BUILD_INFO` (`builtin-api-identity`) for
  inspection; `qcc --version` and `qcc --dump-info` print it. Tests compile a
  module against other builtin API metadata with
  `QORE_AOT_TEST_BUILTIN_API_IDENTITY`
  (`examples/test/ir/AOTModuleBuiltinApiIdentity.qtest`).
- **Checking.** `QoreModuleManager::loadBinaryModuleFromPath()` reads the record
  before mapping the module and raises `AOT-MODULE-STALE` for a module that
  records another identity than the runtime's, naming both: the source module
  beside it is loaded instead with a `BINARY-MODULE-SOURCE-FALLBACK` warning,
  and without one the module is not loaded. Unlike the runtime identity, the
  module is never mapped. A module registered statically in an executable
  (`qore_aot_register_into_program_v2()`) is refused the same way, as it has no
  source. The program code of an executable that qcc links (`qore_aot_run_v3()`)
  is not checked: only its `BUILD_INFO` records the identity, and it must be
  linked again after its Qore library's builtin API has changed.
- **Rebuilding.** The `qore-builtin-api-identity` target rewrites the header in
  every build, only when the identity changes, and every qmod of the Qore build
  depends on the header, so the qmods are compiled again exactly when the API
  metadata changes. `qcc --check-module-sources`, which the build of the AOT
  modules runs before compiling them (qore#6598), also finds a module of
  another identity out of date, so a build tree or a module build outside the
  Qore tree compiles it again for the libqore that checks it.

The qmod build cache (`design/qmod-build-cache.md`) keys on the content of every
file of `lib/`, the qpp files included, so it never supplies a module compiled
against other builtin API metadata.

## Module Metadata Section

qcc stores the metadata that the loader needs before it maps an AOT `.qmod` --
the module name, the descriptor's exact ordered dependency list, and the
`%try-module` requests that failed when the module was compiled -- in a section
of the module's image:

- Mach-O: the section `__TEXT,__qore_modinfo` holds the record. It is declared
  `no_dead_strip`, so a link with `-dead_strip` keeps it.
- ELF: the allocated note section `.note.qore.modinfo` holds one note with the
  owner `Qore` and the type `0x494d4151` (the record magic), whose description
  is the record. The linker places it in a `PT_NOTE` segment, and it is marked
  `SHF_GNU_RETAIN`, so `--gc-sections` keeps it.

The record is little-endian: magic `QAMI`, format version (4), payload size,
then the module name, the dependency count and dependencies, the optional
module count and requests, the count and names of the modules the module was
compiled with (every module it requires, directly or not, and every module one
of them re-exports, which the loader checks; see `aot-linked-module-sources.md`),
and the counts and directories of the module's own `%prepend-module-path` and
`%append-module-path` directives (which its initialization searches, so the
loader finds the modules it checks with them), and the count and entries of the
restricting parse options that the module's `%requires` and `%try-module`
directives gave its dependencies, in directive order.  Each string is a 32-bit
length and its bytes; each parse option entry is a module name, the options
as four 32-bit words, the low and high halves of each of the two option words,
and a 32-bit word of flags (`QMDR_*` in `include/qore/intern/SyncParseOptions.h`;
any other bit makes the record invalid).
The loader loads those dependencies first, in that order, and adds their
options to the restrictions that they inherit; the decoder keeps only the
options that qcc writes, the restrictions that a loaded module inherits.
A module that declares functional domains in its header also lists the
modules that it requested before its header, in every form of module request
(`%requires` in any form, `%try-module`, in an included file), with the flag
`QMDR_BEFORE_HEADER`: the loader loads them before the module's initialization
removes the declared domains from the restrictions, as its source loads them.
A conditional directive before its header makes every entry `QMDR_INEXACT`, as
what it requests there can depend on where it is loaded: the loader then loads
every listed module with the restrictions of the loading code, relieving none
(fail-closed; qore#6386).  Then (version 4) follow the functional domains that
the module declares in its header (a 64-bit value as two 32-bit words, low word first),
the count and names of the dependencies that it requires only after its
header, and the functional domains that its own code restricts (64-bit, as
before; qore#6351): the dependencies of a module loaded as library code that it
requires after its header inherit the restrictions without the declared
domains, as the source's do.  That relief never applies to a module listed with
`QMDR_BEFORE_HEADER`, and a record with a `QMDR_INEXACT` entry relieves nothing,
neither with its declared domains nor with a relief from a module loading it:
qcc then writes no post-header dependency and `QDOM_ALL` as the restricted
domains, and the loader enforces both rules for any record.  The relief
applies only to the load of the dependency itself (the load frame that is a
direct child of the module's own, with the dependency's name), not to a load
that the loading Program's code makes meanwhile (a callback or a constant of
the dependency that runs it).  Both domain fields hold only functional domains
(`QDOM_ALL`; the decoder refuses other bits), and the module's initialization
refuses a module whose record declares other domains than its
`MODULE_DOMAINS` section.

When the restrictions refuse a module that a `%try-module` directive before
the header requests, the qmod, compiled where the request succeeded and with no
code for its failure, is refused with the error of that module's load
(`AOT-MODULE-RESTRICTED` when the module is itself a qmod; fail-closed), while
the source continues without the module and fails or not by its own code (with
`PARSE-EXCEPTION` when it calls the module that it did not load).

Version 2 added the compiled-with and module path lists, version 3 the parse
option list, which came with AOT format version 44
(`QORE_AOT_MODULE_DEPENDENCY_RESTRICTIONS_VERSION`), and version 4 the three
fields of the declared domains, with AOT format version 45
(`QORE_AOT_MODULE_INFO_DOMAINS_VERSION`), so that the format that a module
reports tells which record it has; version 5 adds the builtin API identity of
the compiling libqore (64 lowercase hexadecimal digits; see "AOT Module Builtin
API Identity"), with AOT format version 52
(`QORE_AOT_MODULE_INFO_API_IDENTITY_VERSION`). A runtime reads only its own record version and refuses any
other, asking for the module to be rebuilt; `qcc --check-module-sources` finds
a module whose record it cannot read out of date, so the build compiles it
again. Every string is
nonempty and contains no NUL; payloads are bounded to 16 MiB and 65,536 entries
per list. `QoreAOTModuleFileInfo` in `include/qore/intern/QoreAOTBinary.h`
documents the layout.

qcc adds the section as a constant global of the LLVM module
(`addAOTModuleInfoSection()` in `lib/QoreAOT.cpp`) to the object that is linked
into the `.qmod`: the module object of `qcc -m`, or the glue object of
`qcc -m --from-objects`. A `.qo` never carries one, so an aggregated module has
exactly one record, and a cross-compiled module object (`--target`) carries its
own, ready for a manual link. Because the metadata is part of the image:

- the code signature that the linker attaches on macOS covers it, so
  `codesign --verify --strict` accepts the module, the module can be signed
  again in place, and it can be notarized (see "Code Signing and
  Notarization");
- `strip`, `objcopy --only-keep-debug`/`--add-gnu-debuglink`, `dh_strip` and
  RPM's post-install processing keep it, since they only remove sections that
  are not loaded;
- a module is renamed into place complete with its metadata: no reader can see
  a linked module whose metadata has not been written yet.

Earlier qcc versions appended the same data after the end of the image as `QAOM`
and `QAMD` EOF trailers with a 16-byte footer. The trailers lay outside of the
code signature, so `codesign --verify --strict` refused every module ("main
executable failed strict validation"), and every stripping step lost them unless
packaging saved and restored them. The trailing format is no longer written or
read: since the module code and the runtime identity change with this format
(see "AOT Module Runtime Identity"), such a module must be rebuilt anyway. The
loader recognizes a module that ends with such a footer and has no metadata
section, and refuses it with an error that names the module and asks for it to be
rebuilt, before mapping it.

`qoreAOTReadModuleInfo()` reads the metadata from the file without mapping it:

- Mach-O: it walks the load commands of a thin 64-bit image, or of the slice of
  a universal file for the running architecture, for the `LC_SEGMENT_64`
  section;
- ELF: it walks the `PT_NOTE` program headers of a linked little-endian image
  (notes in a segment aligned to 8 bytes are aligned to 8 bytes, as for
  `.note.gnu.property`). A relocatable object has no program headers and no
  metadata. Program headers rather than section headers are read because they
  are what a loadable image cannot do without.

It reports no metadata for a file that cannot be opened or is no such image, so
`dlopen()` reports the authoritative error, and for an image without the
section, such as a C++ binary module. It refuses, with an error that names the
problem, an image whose headers or metadata section extend past the end of the
file (a truncated file), a damaged record (magic, size, strings, counts), a
record of another format version, a second record, and the EOF trailers
described above. Notes of other owners are not validated: a note that does not
fit in its segment ends the scan of that segment.

`qcc --dump-info` prints the record with its location, for example:

```
  AOT module metadata: ELF note Qore 0x494d4151 (section .note.qore.modinfo), offset 0x270, 58 bytes
    module: Util
    dependencies: 3
      yaml
      json
      reflection
    unavailable optional modules: 0
    compiled with: 3
      json
      reflection
      yaml
    prepended module paths: 0
    appended module paths: 0
```

### Code Signing and Notarization (macOS)

The linker signs every `.qmod` ad hoc (`flags=0x20002(adhoc,linker-signed)`),
which is all that loading on Apple Silicon requires. A module that is
distributed is signed with a Developer ID certificate and notarized:

```
codesign --force --sign "Developer ID Application: Example (TEAMID)" --timestamp MyModule.qmod
codesign --verify --strict --verbose=2 MyModule.qmod
ditto -c -k --keepParent MyModule.qmod MyModule.zip
xcrun notarytool submit MyModule.zip --keychain-profile <profile> --wait
```

A bare `.qmod` cannot be stapled; the notarization ticket is stapled to the
installer package or disk image that contains it (`xcrun stapler staple`), or
Gatekeeper fetches it online. A process with the hardened runtime and library
validation loads only libraries signed by Apple or by its own team, so a host
application that loads modules signed by another team needs the
`com.apple.security.cs.disable-library-validation` entitlement. Re-signing,
`strip` and `lipo` keep the metadata section; `strip` and `install_name_tool`
invalidate the signature, so the module is signed after them.

`QORE_VERIFY_MODULE_SIGNATURES=1` makes the loader check the signature of a
module before mapping it (`qore_check_module_file_integrity()`), so a damaged
module is reported instead of the process being killed by the kernel when it
maps a page that fails validation.

`examples/test/ir/AOTModuleMetadataSection.qtest` covers the section on both
platforms, strict verification of the linker's signature and after an ad-hoc
re-signing with another identifier, stripping, a universal module, and the
refusal of damaged, truncated, sectionless and trailer-format modules. Ad-hoc
signing and verification need no network access; notarization needs Apple
credentials and is not tested.

## Load-Time Dependency Preflight

A loadable `.qmod` needs its dependency providers registered before the dynamic
loader eagerly resolves all generated symbols. Reading the binary-module descriptor
would normally require mapping the qmod first, which previously forced this sequence:
map with `RTLD_LAZY`, read the descriptor, load dependencies, unmap, then map again
with `RTLD_NOW`.

The loader reads the module metadata section instead (see "Module Metadata
Section"):

1. read and validate the metadata before mapping code;
2. require its module name to be the feature being loaded;
3. reserve the parent in the module load map and recursively load the declared providers;
4. map the qmod once with `RTLD_NOW|RTLD_GLOBAL`;
5. read the executable descriptor and require its AOT marker, module name, and dependency
   list to match the metadata exactly before running module initialization.

A binary module without the section, such as a C++ module, is mapped with
`RTLD_LAZY` to read its descriptor. Every AOT module that qcc links carries the
section, so an AOT module loaded from a file without it was changed after it was
built (for example by a tool that removed the section): it is refused after the
runtime identity check, before its initialization, since loading it would skip
the check of optional modules below. Statically registered AOT modules
(`.qoa` archives, module objects registered by their `qore_<name>_register()`)
are not loaded from a file and have no section: an archive or an executable can
hold several modules. qcc links the record with each module's register function
instead, as a private constant (`emitStaticModuleInfoRecord()`), and the
registration passes it to `qore_aot_register_into_program_v2()`, which decodes it.
With it the loader checks a statically registered module as a `.qmod`: the record
must name the module, an optional module that it was compiled without and that is
available now is reported (`BINARY-MODULE-STALE`; there is no source module to
load instead, so the module is used), and its dependencies are found with its own
module path directives (`QoreModulePathScope`; see `aot-linked-module-sources.md`).
The check of the files a module of a build tree was compiled against does not
apply: the module has no file and no dependency file of its own; it is part of the
program or archive that links it, whose build rebuilds it when an input changes,
as for an installed module (`AOTStaticModuleMetadata.qtest`).
The metadata keeps a qmod self-contained; there is no sidecar whose
installation, renaming, or symlink lifetime could diverge from the executable
artifact.

Preflight registers dependency providers without importing their declarations into
the host Program. Non-reexported `%requires` imports belong to the module's own
Program, just as with source loading; AOT initialization restores that surface from
metadata. Only explicit reexports extend the host.
The surface (`IMPORT_DEPENDENCIES`) and the reexports are recorded from the parse,
not from the text of the source: `QoreModuleManager::parseLoadModule()` appends each
module that a `%requires`, `%try-module` or `%try-reexport-module` directive loaded
into the Program to `qore_program_private::parse_module_imports`, in parse order,
with its reexport flag, and each builtin feature that such a directive requested
(`debug`, which a compiled program records as an explicit dependency). That includes directives in `%include`d files and in sources
with CRLF line ends, which a text scan missed (qore#8195), and leaves out a failed
`%try-module` request and a directive in a conditional block that was not parsed.
An executable takes its relative-path module requests (`%requires ./Other.qm`),
which it embeds, from the same list: each with the path that the module loader
resolved against the script dir of the parse, not the file of the module that
was loaded, which can be an AOT module in a module dir. The caller's search-path and
sandbox context still governs provider resolution. Otherwise a private dependency
can incorrectly collide with an unrelated host class (for example client
classes already linked into the executable). `AOTDependencyNamespaces.qtest` verifies both
representations, repeated loading, and rejection of genuine explicit-import and
reexport conflicts. This correction does not require recompiling existing qmods.
Failed reexports propagate their error before the consumer namespace is merged;
they must not be cleared and presented as a successful partial module import.

### A Provider Older Than the One Compiled Against

The preflight checks that each provider is present, not that it is the build the
qmod was compiled against: a provider's version string does not change with every
declaration it adds. A qmod loaded with an older provider (for example an
installed binary module that predates the module source the qmod was built from)
therefore loads, and each function that references a symbol the provider lacks
is rejected when its slot map is registered. Every slot kind that references a
symbol by name records the symbol in the rejection (`describeUnresolvedAOTSymbol()`
in `lib/QoreAOTRuntime.cpp`: the symbol, the advice that a provider is missing or
older than the one compiled against, and the modules loaded in the Program), and a
slot kind that records nothing is described by its serialized references, so a
rejection never reports a bare "unsupported AOT slot metadata". A cast whose
target class or hashdecl no longer exists resolves to an AOT deferred placeholder,
which accepts any object or hash; a cast that runs (`qore_rt_cast_by_type_path`)
raises `IR-CAST-ERROR` for a placeholder instead of passing the value through
unchecked. `AOTUnresolvedSymbolDiagnostics.qtest` covers both, and that
binary-module hashdecls and classes in signatures (parameters, return types,
`*hash<X>`, `list<hash<X>>`) load and run as in the AST.

## Optional Modules Unavailable at Compile Time

A `%try-module` directive is resolved when the module is compiled: when the module
cannot be loaded, the code of the fallback branch (typically `%define NoX` and the
`%ifdef NoX` code that follows) is compiled into the artifact. Nothing else in the
artifact records that outcome, so without further metadata a qmod compiled before an
optional module was installed or upgraded silently keeps the reduced behavior forever,
both in a build tree and in an installation (for example, `ProviderIndex` without
`process >= 2.1` builds indexes without worker processes).

qcc therefore records every failed `%try-module` request in the module metadata
section: the requests as written (a module name with an optional version
constraint). The recorded requests are collected by the scanner in
`qore_program_private::unavailable_try_modules`; requests denied by
`PO_NO_MODULES` are not recorded, since they do not depend on the installation.

Before mapping a qmod, the loader loads each recorded module as the `%try-module`
directive in the source module would. If one of them loads now (including its
version constraint), the artifact is stale:

1. if the source module is available next to the qmod, the loader raises
   `AOT-MODULE-STALE`, and the existing binary-to-source fallback loads the source
   module and reports `BINARY-MODULE-SOURCE-FALLBACK` with the reason;
2. otherwise the qmod is loaded, and the missing functionality is reported as a
   `BINARY-MODULE-STALE` warning, or on `stderr` when warnings cannot be raised, so a
   stale artifact is never silently indistinguishable from a current one.

The build side depends on the files that could provide each recorded module: qcc adds
the existing `.qmod`, `-api-X.Y.qmod`, `.qm`, and split-module files for the module
name in the module search path to the depfile, so replacing a module that was too old
rebuilds the artifact. A module installed where none existed is detected by the load-
time check, and by the configure-time probe stamp for the modules it lists.

## Namespace Ownership in Metadata

Namespace metadata contains the declarations owned by the compilation unit and the
namespace paths needed to place them. Collection visits every namespace before
applying ownership filters to individual declarations: a module can add classes,
functions, or other declarations under a namespace created by a dependency.

After visiting a subtree, collection omits an empty namespace if it is a builtin
namespace or belongs to an excluded dependency. Roots and explicitly declared empty
user namespaces remain, as do all ancestors of retained declarations. The namespace
and symbol-index writers use the same collection logic. Removing a trailing empty
branch preserves every retained namespace index and takes constant additional work
per namespace. Collection also checks cooperative cancellation every 100 items.

This matters because AOT loading registers transitive dependency providers globally
but imports only the source-level dependency surface into the module's Program.
For example, a module that privately depends on another JSON-using module must not
recreate an empty `Qore::Json` namespace: its later `load_module("json")` must import
the native module and register its feature normally. Genuine conflicts with
user-defined namespaces continue to fail. Rejected native namespaces remain owned
by the registration call until it queues a successful commit, so error paths also
release their copied declarations.

Rebuild artifacts produced by compilers that emitted empty dependency namespaces;
loading such an artifact can still report `Namespace 'Json' already exists in
'::Qore'`. There is no metadata format change or dependency-visibility expansion.

## Base Class Paths

The CLASSES record names each base class of a class, and the class that a class
is injected in place of, by its path, and the loader resolves the path in the
loading Program (`resolveClassBases()` in `lib/QoreAOTBinary.cpp`). Neither path
that a class carries can be recorded as is:

- the path of a builtin class (`qore_class_private::path`) is the one that its
  module gave to the `QoreClass` constructor (`ns_path`), which can be the path
  of the class's namespace, or of another class, and still works in every
  interpreted mode;
- the namespace that a builtin class refers to
  (`qore_class_private::getDeclaringNamespace()`, which the copies of the class
  in each Program share) is the one that its module created, and the path of that
  namespace is the location of its first copy added to a Program (qore#8665),
  which is set once: a namespace created as `AotParentProbe` and added to `Qore`
  has the path `::Qore::AotParentProbe`, as its copies do.

Either path can name another class where the module is loaded (a class of the
namespace, or a user class of the same name in a namespace at that path), and the
compiled class silently inherited it (qore#8648). A class is therefore recorded
at the path where it is in the Program that is compiled: the names of the
namespace that holds it and of its parents, from the root namespace, and its name
(`qoreAOTClassLocationPath()`, with the locations of the classes of the Program's
namespaces found once per image, by class ID and name). The path is exact, so a
class elsewhere cannot take its place. A class that is not found in the Program's
namespaces, or is found in more than one, keeps its path if the path ends in its
name, and is otherwise recorded at the path of its namespace. The class
declaration row of the symbol index keeps the class's own path (the path it was
given); only its declaration hash names the base classes by these locations.

The loader accepts a base class only if its name is the last component of the
recorded path: the last lookup of `resolveAOTClassRefInProgram()` in
`lib/QoreAOTRuntime.cpp`, which compares the paths that classes were given,
skips a class with another name, and `resolveClassBases()` refuses a class with
another name from any lookup ("cannot resolve base class '...' for class '...':
the path names the class '...'"), never taking another class of a namespace in
its place. Of these, only the lookup in the classes of the images that are
loaded together (the script objects of an executable) can return a class whose
name is not the last component of the path, for an image whose own class paths
do not name its classes; the DEBUG-build test hook `QORE_AOT_TEST_CLASS_PATH`
writes such images
(`examples/test/module-cpp-api/aot-builtin-parent/aot-builtin-parent.qtest`).

## Symbol Index

Newly generated metadata may also carry an optional `SYMBOL_INDEX` section. The
section is versioned independently from the core QORD format and is advisory for
current runtimes: old readers can ignore it, and absence of the section remains
valid for older `.qo` files.

The first index version records:

- defined Qore symbols: namespaces, classes, hashdecls, enums and enum members,
  typedefs, constants, globals, functions, methods, constructors, static
  methods, static vars;
- known native symbols associated with compiled Qore bodies and init functions;
- compilation context key/value pairs such as producer Qore version, AOT binary
  version, feature flags, opcode limit, and source/module filters.

Imports are intentionally conservative in the first version. The index format
has import fields for provider/consumer source files, required hashes, and
dependency classes, but the writer omits unsafe guesses until parse/codegen
sites can report symbol identity precisely.

Hashes are split by use:

- `signature_hash` covers callable name, return type, parameter names/types,
  and varargs flags;
- `declaration_hash` covers the API surface relevant to recompilation, such as
  symbol kind, path, visibility, type surface, callable signature, and method
  modifiers;
- `value_hash` covers folded scalar/container constant and enum values, while
  runtime-initialized constants are marked as `pending` and complex runtime-backed
  values are marked as `not-foldable:<type>:<reason>`;
- implementation/native body changes are represented by the native symbol
  association and future linker metadata, not by changing API hashes.

Version 36 adds `body_dependency_files` to native body-contract records. The
field is consumed only when code generation actually imports that contract; it
is not a general declaration dependency.

Version 37 adds `body_contract_hash` and structured
`body_contract_dependencies`. A consumed contract is emitted as a required
`native_body` import with ABI kind `qore_body_contract_import_v1`; link planning
matches it against the exact hash on the provider's defined function or method
record. Dependencies remain transitive, so a summary folded through an
intermediate object still names and hashes its original provider.

Build tools should treat these hashes as a dependency-planning contract. Runtime
loading still depends on the normal AOT metadata sections, not on the symbol
index.

## Native Calls Between Modules

A compiled module calls a plain function of another compiled module through the
callee's native fast entry, as it calls the functions of its own image
([#6035](https://github.com/qoretechnologies/qore/issues/6035)); before, every such
call took the runtime path (`qore_rt_call_direct_aot()`), which binds the arguments
to the callee's parameter locals and runs its cached function, some 3,700
instructions more per call than a native call of the same function in the module.

- **Provider.** `compileModule()` writes a `qore_fast_v1` record for each fast
  entry of the module's functions to its symbol index, and the module's ABI v2
  descriptor carries a table of its plain functions' fast entries: the function's
  standard entry, its fast entry and the fast entry's symbol.  The module's init
  registers the table with its metadata
  (`qore_aot_register_module_fast_entries_v1()`) when it succeeds; the
  registration is published only when the module manager has completed the load
  (`QoreAOTPendingFastEntriesHelper` in `loadBinaryModuleFromDesc()`), as an image
  whose load fails after its init is unloaded without its delete function, and the
  delete unregisters it.  The registry's lock is a leaf lock with a fork handler.
  Methods, generic functions and functions with implicit `self` are not in the
  table.
- **Consumer.** When a module is compiled, the plain functions of the other
  compiled modules that are loaded are added to its fast-entry map
  (`addAOTCrossModuleFastEntries()`, `BatchCalleeInfo::cross_module`) from the
  registered metadata: only the ABI of the fast entry is taken (the parameter and
  return kinds, which arguments it borrows or modifies, and whether its return value
  can be NOTHING), never a body summary or effect fact, as the provider is a
  separate image that can be rebuilt without the consumer.  Such a call is never
  fused with its consumer, and its frame is named by its call target.
- **The call** (`QoreIRToLLVM::emitAotBatchFastEntryOrFallback()`,
  `emitCrossModuleFastEntryCall()`) resolves the callee's AOT context and fast
  entry once per call slot (`qore_rt_try_get_cross_module_fast_entry()`, with the
  fast entry's symbol as the key, cached in the slot's `QoreAOTCallTarget`), and
  takes the runtime path if there is none: the provider was loaded from source,
  was rebuilt with another ABI for the function (its symbol carries the ABI's
  hash), or the call must run in a Program other than the function's.  Otherwise it
  enters the function's Program as the runtime path does, before the call's frame
  is pushed (`qore_rt_enter_cross_module_call()`: the Program's reference, its
  thread entry, the clear of a calling closure's captured locals, the override of
  the runtime parse options for module code, and then, as `execJITWithDeopt()`
  does, the function's own runtime parse options and location, all in a buffer of
  the caller's frame), calls the fast entry through the registered pointer, and
  leaves the Program after the frame is popped
  (`qore_rt_leave_cross_module_call()`).  If the Program cannot be entered, the call
  is not made and the exception stays in the caller's sink.
- `QORE_DISABLE_AOT_CROSS_MODULE_FAST_CALLS` keeps the runtime path, both when a
  module is compiled and when it runs.

`examples/test/ir/AOTCrossModuleFastCall.qtest` checks that the calls give the
same values, exceptions, locations and call stacks from source, compiled, compiled
with the native calls disabled, and as a compiled consumer of a source provider, at
`-O0`, `-O2` and `-O3` and in every execution mode of the calling script, from
functions, methods, closures, threads, a sandboxed Program and a call back into the
consumer; and that a provider rebuilt after its consumer is called natively with the
same fast-entry ABI and through the runtime path with another one.

A module compiled by another libqore never meets these entries: the AOT runtime
identity (above) refuses it before its init runs, so the table and the records need
no format version of their own.

## Source Locations

AOT-compiled code keeps the thread's runtime location as JIT code does: each
distinct source location of a module is a constant `QoreProgramLocation` in the
image (`QoreIRToLLVM::getAotLocationConstant()`, with its layout checked against
the library's at code generation), and code stores its address as the runtime
location when the line changes and at the start of every block. Exceptions and
call stacks take their locations from the runtime location and the call stack
frames as they are (see [`call-stack-publication.md`](call-stack-publication.md)),
so artifacts carry no separate PC→location map, and stripping debug info
(`--strip-debug-info`) does not change the locations reported. Debug info carries
the line of each instruction with no column.

Format version 21 dropped the per-function location table from the function
records of the metadata, and qcc
no longer writes the PC→location maps that earlier versions carried in a `QPCM`
EOF trailer and in a `qore_aot_pcloc` (Mach-O `__QORE,__pcloc`) object section.

## Inspection

`qcc --dump-info <path>` inspects executables, `.qmod`, `.qo`, `.qoa`, and
ordinary object files without executing embedded Qore code.  The list
`contained modules` names the modules that were compiled into an executable
(the `CONTAINED_MODULES` section, which every image has).

Optional flags:

- `--dump-symbols`: print an nm-like symbol table.
- `--dump-sections`: print object and AOT section tables. The serialized
  defaults summary counts untyped constant initializers. Bit 0x04 of a
  pending class or namespace constant records that its expression had no
  known type before evaluation. The result at compile time alone cannot
  distinguish that case from an optional expression that returned a value.
  Both source and compiled initializers check the bit's condition before
  publishing the value (qore#10189).
- `--dump-index-json`: print build-consumable JSON for the AOT symbol index.
- `--write-index-json=<path>`: write the same JSON sidecar after a successful
  single-output build.

With `--dump-symbols`, AOT metadata dumps also include `SYMBOL_INDEX` defined,
imported, native, and context records when the section is present.

Build tools can materialize the JSON output next to an object as
`<object>.idx.json` by passing `--write-index-json=<object>.idx.json` in the
same qcc invocation that produces the object. The sidecar mirrors the binary
index with `defines`, `provides`, `requires`, `native`, `source_text`, and
`native_body_hash` fields so planners can distinguish source/API/value rebuilds
from relink-only native body changes without parsing the human dump format or
starting a second qcc process.

The dump path is for diagnostics only; runtimes ignore `BUILD_INFO` and do not
require `SYMBOL_INDEX`.

## Object Linking

`qcc --link-qo -o <aggregate.qo> --aggregate-symbol=<SYM> input1.qo ...`
links existing script-context `.qo` inputs into one aggregate register object
without reparsing the original source files.  The linker reads each input
object's `SYMBOL_INDEX`, validates static Qore imports that can be checked from
the available index records, extracts exactly one exported `*_script_register`
symbol from each input object, and emits `init_<SYM>_qo(QoreProgram*)`.

The generated aggregate object calls the input register symbols in command-line
order.  It is linked alongside the input `.qo` files; therefore missing native
register symbols still fail in the normal native linker.  This first
object-driven link mode preserves the per-file metadata registration semantics
while removing source-list assumptions from the aggregate registration step.

Register symbols extracted from input objects are normalized to their logical
LLVM IR spelling: object symbol tables that use a global-symbol prefix (Mach-O,
and 32-bit x86 COFF) decorate `qore_<sanmod>_<sanfile>_script_register` as
`_qore_<sanmod>_<sanfile>_script_register`, and that prefix is stripped before
the name is stored.  The aggregate is generated as LLVM IR, so the target
mangler re-applies the prefix when the object is emitted; storing the decorated
spelling would make the aggregate reference `__qore..._script_register` while
its inputs define `_qore..._script_register`, and the native link would fail
with undefined symbols.  Only the qcc-generated `qore..._script_register`
family is normalized.

Only *exported* (global, defined) symbols qualify as registration entry points.
The aggregate references them across a native link, so a local symbol-table
record can never satisfy the reference, and accepting one makes a valid input
look like it exports the registration function twice.  This matters on Mach-O:
the parallel-codegen path merges its codegen partitions with `ld -r`, and the
Darwin linker writes a STABS debug map into the merged symbol table
(`N_SO`/`N_OSO`/`N_BNSYM`/`N_FUN`/`N_ENSYM`).  The `N_FUN` record for the
registration function repeats the exported definition's name and address as a
non-external entry, so filtering on "defined" alone rejected split-codegen
objects with `input has multiple exported *_script_register symbols`.
Identical logical names are additionally collapsed, so an object format that
lists one exported definition more than once still contributes one name.

The command also writes `<aggregate.qo>.qolink.json` by default, or the path
given with `--qolink-map`.  The link map records input object hashes, register
symbols in their logical (undecorated) spelling, provided Qore symbols,
resolved/unresolved/ambiguous imports, hash mismatches, external dependencies,
module path lists, module commands, and native symbols expected by the final
link.

## Build-System Contract

When `QORE_BUILD_AOT_MODULES=ON`, CMake builds standard user modules as `.qmod`
artifacts and installs them beside their `.qm` sources. Runtime module lookup
prefers `.qmod` in the same location, so installed modules use compiled code by
default.

The `qcc-format` stamp controls mass qmod rebuilds. Only changes that can alter
qmod output or qcc compile semantics should update that stamp.

The stamp and the runtime identity header derived from it are written by the
commands of the `qcc-format-version` target, which runs in every build and
rewrites each file only when its content changes
(`qore_aot_runtime_identity_targets()` in `cmake/QoreMacrosIntern.cmake`).
libqore depends on it through `qore-aot-runtime-identity`, and every qmod
depends on it, so both files are current before libqore, qcc or any qmod is
built, and a build in which no fingerprinted input changed rebuilds nothing.
They are no custom command outputs: with policy CMP0113 OLD (the build requires
CMake 3.14), the Makefile generators give a copy of such a rule to every target
of the directory that depends on the output, so a qmod target wrote the stamp
again after libqore had been compiled. A fingerprinted source edited while a
build was running then left that build's qmods newer than the stamp of the new
identity although qcc had compiled them for the previous one, and the next build
relinked libqore with the new identity and compiled no qmod
(`examples/test/cmake/test_aot_runtime_identity_rebuild.py`, qore#6221).

Each in-tree qmod also depends on the identity header itself
(`QORE_AOT_RUNTIME_IDENTITY_HEADER`, see `QORE_USER_MODULE_AOT_RULES()`), which
is rewritten exactly when the identity changes: a qmod older than the header was
compiled for a previous identity, whatever the stamp's modification time says.
This also rebuilds the qmods of a build tree that the previous rules left with
qmods newer than the stamp but compiled for the previous identity, and costs
nothing otherwise, as the header only changes together with the stamp.

The stamp is a content digest -- path, size and SHA-256 per entry -- over a
curated list of libqore's AOT/IR codegen sources (`_qcc_format_sources` in
`CMakeLists.txt`). It is precise enough for in-tree iteration but cannot be
complete: AOT output is generated by libqore, whose codegen spans far more of
the library than that list names. A consumer building against an *installed*
qore therefore tracks the installed library itself in addition to the stamp,
so reinstalling a qore whose codegen changed outside the curated list rebuilds
`.qo` objects instead of leaving them silently stale. Stale objects do not fail
at the edit that caused them; they surface later as a link or
deferred-resolution error naming a file the developer never touched. A
reinstall is rare and a full `.qo` rebuild is cheap, so the conservative
dependency is the right trade against that diagnosis cost. In-tree builds keep
the curated list alone, preserving fast iteration.

`QORE_GET_QCC_DEPS()` decides both, and they are independent questions: which
file carries the fingerprint, and whether the library is tracked as well. It
answers the second from `QORE_IN_BUILD_TREE`, which `QoreConfig.cmake` exports.
Folding the two into one `if`/`elseif` chain is what once made the library
dependency unreachable -- `QoreConfig.cmake` always sets
`QORE_QCC_FORMAT_STAMP`, for a build-tree qore as much as an installed one, so
every out-of-tree consumer took the fingerprint branch and never reached the
library branch below it. Both dependencies reach qcc as `--manifest-input`
entries as well as CMake `DEPENDS`, because `--skip-if-manifest-current` decides
staleness from the manifest alone: a build input that only reaches the CMake
graph makes the recipe run and qcc skip inside it, which leaves the object
exactly as stale as tracking nothing.

Membership of the curated list is audited at configure time. Every
`lib/QoreAOT*.cpp`, `lib/QoreIR*.cpp`, `include/qore/intern/QoreAOT*.h` and
`include/qore/intern/QoreIR*.h` must appear either in `_qcc_format_sources` or
in `_qcc_format_excluded_sources`, and adding one fails the configure until
someone classifies it. The list drifts silently otherwise: a new codegen file
compiles, links and works, and only its absence from the fingerprint is wrong.
`QoreAOTExprNodeRegistry.cpp` went un-fingerprinted for three months that way,
and the order of its 256-entry kind table *is* the on-disk expression-tree
format. A file is excused only when it cannot change what qcc emits or how an
emitted object is read back; the IR interpreter qualifies only because the
compiler's outlining pass no longer calls into it.

The sources that decide parse-time choices are audited the same way. Which
variant of an overloaded function or method a call binds to, which conversion an
argument needs and the type of an expression are decided while a program is
parsed, and qcc bakes the result into the object, so a change to the type
matching or the overload scoring changes objects without touching a codegen
file. `cmake/QoreParseDecisionSources.cmake` lists them: the families
`QoreTypeInfo*`, `QoreTypeSpec*` (which includes the match registry and its
handlers) and `QoreParseTypeInfo*` are globbed, and `Function.h`/`Function.cpp`
(overload scoring and variant resolution), `QoreArithmeticParseType.h` and the
declarations that the match handlers compare (`QoreClassIntern.h` and
`QoreClass.cpp` for classes, `typed_hash_decl_private.h` and `TypedHashDecl.cpp`
for hashdecls, `qore_enum_decl_private.h` and `QoreEnumDecl.cpp` for enums) are
named, as are the operators that store an int, float or bool form. The files
that define the parse initialization of an expression or a statement
(`parseInitImpl()`, or `parseInit()` of a literal), or that note, keep or ask for a type that is inferred or
comes from the target of a reference (`ParseNarrowedTypeScope`,
`LocalVar::parseSetNarrowedType()`, `ParseNode::valueHasInferredType()`), and the
headers of nodes that return a fixed type are found by their content, so a new
one is checked without being named. A header that only declares such a function
or returns a stored member is not found; `VarRefNode.h` and `Variable.h`, which
choose the type of a variable, are named. The files of
`_qcc_format_excluded_sources`, such as the IR interpreter, are left out of this
search, and the configure fails for a file that is in both lists. The configure fails naming any of them that is missing from
`_qcc_format_sources` (qore#9142); `examples/test/cmake/test_parse_decision_fingerprint.py`
runs the same check against `CMakeLists.txt` and against a list with one source
removed. `QoreTypeSpecMatchHandlers.cpp` is `#include`d by the registry, so it
is listed explicitly, as the fingerprint's custom command does not scan
depfiles. A file that holds only declaration lifetime or the runtime's own
state, such as `QoreTypeTombstone.cpp`, `QoreTypeOwner.h` and `QoreType.cpp`,
is not a parse decision and stays out, as does `HashDeclList.cpp`, which only
resolves the parent pointers of hashdecls that the match reads.

Both halves of the binary format belong in the fingerprint, not just the
writer. The reader checks that a `.qo` is within its supported version
range. The current format is v67 (adds the opcodes `EqReferenceInt` to `NeReferenceBool` and the
helpers of native code that report a failed allocation, qore#8958, and native code reads the size and the
elements of a list at the offsets that `qore_rt_value_layout` gives; v66 added opcode `ReleaseIndexReceiver`,
qore#9234). Each incompatible
format bump sets the minimum to the version that it writes: v67
(runtime helpers that keep their name, such as `qore_rt_make_list()`, report a failed
allocation as an exception and return no value, for which the native code of an earlier
image was not made, qore#8958, the `CONTAINED_MODULES` section in every image, and full
paths in the references to global variables and to hashdecls with type arguments, qore#10145,
and weak references made by `qore_rt_make_designated_weak_value()` in place of two helpers
that are gone, qore#9670; v65 had the parse options of a closure's own code in its
record, and the marks of closures and variants whose parse options change inside the body; v64 had native code that gives the
loops that read a list through the address of its values their
source with `qore_rt_list_loop_source()`, and the `WeakTargets` flag of `IteratorCreateSource`;
v63 had the arguments of the helpers with which native code reads a member of a hash, qore#9670; v62 had
a third operand of `ListSetScannedType`, a second one of `MapHashKeyValue` and the check of
each element of a typed foreach loop; v61 had class hashes made from the declarations of
constants, qore#10212; v60,
the version of the AOT9 batch, had the source kind and the operand with which map and
select take a buffer as one value and iterate a slice of one, the checks of the limits
of sandboxed code between the elements of operators, qore#10192, and the flag for untyped
constant initializers, qore#10189; v59, the AOT8 batch, had the type of a cast to a class, if it has type parameters in its type arguments,
and the opcode of the element type of an iterator, qore#10175; v58, the AOT7
batch, had among others the closure flag that marks a closure reading
the implicit arguments of its own call, qore#8613; v57, the AOT6
batch, had the opcodes of a loop's implicit-argument context, qore#7917; v56, the
AOT5 batch, had the civil fields of ambient date literals, qore#8045, and the exit
releases of foldr's reverse iterator, qore#8076), is the minimum, so artifacts from
v66 and earlier require recompilation; a qcc executable checks the version of the
program image that it embeds when it starts, before it reads anything else. A reader change within the supported range
still needs to invalidate cached artifacts when it changes their interpretation.

`qcc` owns the reusable build-sidecar contract for `.qo` and aggregate outputs.
Build systems should prefer qcc options over external scanners when the needed
information comes from parsed Qore metadata:

- `--depfile=<path>` emits Make/Ninja dependencies for single-source compile,
  `--script-aggregate`, and `--link-qo` single-output commands.
- `--batch-script-aggregate=<symbol>` with
  `--batch-script-aggregate-output=<path>` emits runtime aggregate metadata
  from the same committed program used for batch `.qo` compilation. Clean
  builds can therefore avoid reparsing the complete source set in a second qcc
  process; standalone `--script-aggregate` remains available for incremental
  aggregate rebuilds and callers without a shared batch parse.
- `--depfile-module-deps=source|artifact|none` selects how module-mode depfiles
  represent `%requires` dependencies. `source` is the deterministic default and
  expands a split module to its complete `.qm`/`.qc`/`.ql` source set, retaining
  the resolved artifact only when no source representation can be found;
  `artifact` preserves the resolved-file behavior; `none` leaves cross-module
  edges to the build system.
- `--write-index-json=<path>` emits the AOT symbol index JSON for the generated
  object or aggregate.
- `--compile-contract-stamp=<path>` emits a canonical, write-if-changed digest
  input containing the object's declaration, folded-value, and lowered-body
  contract hashes. Compile consumers should depend on this stamp instead of the
  complete object whenever they use the object only for preload metadata.
- `--depfile-compile-contract-stamps` rewrites source dependencies covered by
  exact imported symbol/body contracts to the corresponding provider
  `.qo.compile-contract.stamp`. A comment-only provider rebuild then leaves the
  caller current through both its explicit metadata edge and its
  compiler-generated depfile. Final links still use `.content.stamp`, because a
  provider implementation can change without changing any compile-time
  consumer contract.
- `--write-manifest=<path>` emits a deterministic manifest containing qcc
  options, selected environment, sidecar paths, output hash/size, and hashes of
  all known inputs.
- `--manifest-input=<path>` adds build-system-owned files, such as response
  files or ABI stamps, to the manifest.
- `--skip-if-manifest-current` exits successfully without rebuilding when the
  manifest content already matches current output/input state.

The manifest skip check intentionally runs before Qore initialization when the
output and sidecars are current. This makes no-op delta builds cheap and keeps
the correctness decision close to the compiler state that can affect generated
artifacts.

### Source Identities Name the Objects of a Group

The objects of a `QORE_QCC_COMPILE_OBJECTS()` group and of
`qcc -c --output-dir` with several sources are named after each source's
identity: `<id>.qo` and its sidecars (`<id>.qo.d`,
`<id>.qo.declaration-contract.stamp` ...), and the `<id>.sha256` source-content
digest. The identity is also the name in the object's register symbols
(`qore_<id>_<id>_script_register`), and a link derives that name from the
object's file name. It must not depend on the object directory: two sources
with the same file name in different directories share one output directory.

The identity is the canonical (real) path of the source with every byte outside
`[A-Za-z0-9_]` replaced by `_`, as long as that is at most 128 bytes
(`QORE_AOT_SOURCE_ID_MAX`). A longer one is `_h`, the first 32 hex digits of the
SHA-256 digest of the canonical path, `_` and the last 93 bytes of the replaced
path, 128 bytes in all: the whole replaced path made file names longer than the
255-byte limit of a file name (NAME_MAX) for a source in a long directory, and
the build failed with "File name too long" (qore#8136). The digest keeps apart
the paths that share their last 93 bytes or that are replaced alike (`a-b` and
`a_b`); the end of the path keeps the file name readable. Identities of at
most 128 bytes are unchanged, so most build trees keep their objects (a longer
one is compiled again once, and the pruner removes its old objects). 128 bytes
leave room for the longest sidecar suffix and a temporary-file suffix.

Three places derive it and must agree: `qore_aot_script_source_id()` in libqore
(the batch compile), qcc's `get_batch_object_path()`, which calls it, and
`QORE_QCC_SOURCE_ID()` in `cmake/QoreMacros.cmake`, which names the objects
that the build expects (`examples/test/cmake/test_qcc_source_id.py` checks the
two against the rule, and `test_qcc_fresh_build.py` builds a group in a long
directory). The digest is OpenSSL's, so a long path can be named only while
the library is initialized: `qore_cleanup()` unloads the OpenSSL providers, and
`qcc -o` with several sources therefore names its temporary objects before it
ends the library.

### Module Depfiles with the Makefile Generators

`QORE_USER_MODULE_AOT_RULES()` gives each `.qmod` rule its qcc depfile
(`DEPFILE <qmod>.d`). The Makefile generators before CMake 4.0 consolidate a
rewritten depfile by appending its paths to the target's
`CMakeFiles/<name>-qmod.dir/compiler_depend.internal` and `.make`
(`cmDependsCompiler::CheckDependencies()`; CMake 4.0 replaces them), so every
file a module ever depended on stayed a dependency. Once such a file was
removed (an installed `yaml-api-2.0.qmod` after yaml moved into the Qore
build), the module was out of date in every build, and each compile appended
another copy of its depfile: a Qore build tree compiled 24 qlib modules again
in every `make`.

With those generators the rule's first command removes the target's
`compiler_depend.internal` (`_QORE_DEPFILE_FRESH_READ_COMMAND()`), so the next
dependency check reads the depfile qcc has just written from scratch, and the
target depends on what that depfile names. A build tree left with stale
entries compiles each affected module once more and then settles. Test:
`examples/test/cmake/test_qmod_depfile_dependencies.py`.

### Installing AOT Modules

`QORE_INSTALL_QMOD_ATOMIC()` publishes each built `.qmod`; the standard
user-module rules use it, and so can projects that drive `qcc` themselves. It
stages the module as `<name>.qmod.inst.tmp` in the destination directory and
renames it over the installed file. A plain `install(FILES)` can rewrite the
installed inode in place (notably on overlayfs), which tears the mapping of a
process that has the old module loaded and makes it crash; after a rename the
process keeps the old inode and a concurrent load never sees a partial file.

An installed `.qmod` that is byte-identical to the built one is left alone: no
copy and no rename, so its inode and modification time are unchanged. CMake's
own `install()` skips a file whose modification time matches the source, which
the staged copy does not preserve, so without the comparison every install gave
every installed module a new modification time. Anything that decides from file
times whether a module changed, such as a provider index, then rebuilt
for nothing after every install. A symbolic link in the module's place is
replaced like a file with other content. Either way the module is listed in
`install_manifest.txt` the way `file(INSTALL)` lists files, without `DESTDIR`,
so `make uninstall` removes it, and it is reported as `Installing:` or
`Up-to-date:` following `CMAKE_INSTALL_MESSAGE`.

Two other install rules would undo that:

- Installing a module's sources removes any installed `.qmod` of the module
  beside them or in the AOT module directory, because it is loaded in
  preference to the sources and can be older than them (an earlier AOT build, an
  older layout, or a build with AOT disabled). The `.qmod` the module's own AOT
  rule publishes is not removed when the same install runs that rule; it is
  removed only by an install of a single component other than
  `QORE_QMOD_INSTALL_COMPONENT`, which installs the sources without it.
- The stale-layout paths the AOT rule removes before publishing never include
  the path it publishes to, which matters when `.qmod`s are installed beside
  their sources.

The `jar/` and resource-directory links beside a split module's `.qmod` (see
`qore-module-structure.md`) are left alone when they already point at the copy
installed beside the sources, and are listed in the install manifest. The link
target is computed at install time, so the module directories may be absolute
or relative to `CMAKE_INSTALL_PREFIX`. A resource directory copied because the
sources are not installed (a qmod-only component install) is copied again on
every install, so files removed from the source do not survive in it.

Binary modules are installed by `install(TARGETS)`, which writes a new inode
when it installs and leaves a module whose modification time matches the built
one alone, so they need no special rule. The i18n catalog manifest is likewise
left alone when its content is unchanged (see
`catalog-install-reconciliation.md`).
