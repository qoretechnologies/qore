# Freeing retired derived types and the declarations they name

Issue: [#6419](https://github.com/qoretechnologies/qore/issues/6419).  Steps (a) (design), (b) (type parameter types),
1a (epochs), 1b/1c (freeing declarations, quiescent waits) and stage 2 (freeing mortal derived types) are implemented;
see "Stages 1b and 1c: what was built" and "Stage 2: what was built" for what differs from the proposal below.  Related: #5790 (declaration retirement), #5765 (generic caches), #6421
(guard profile type identity).

File and line references are to develop 4706551f7c.

## Problem

A derived type is a type made on demand and cached in `lib/QoreTypeInfo.cpp`.  The kinds are:

- complex hash, list, softlist and reference types (`ch_map` ... `cslon_map`);
- complex buffer types (`cb_map`, `cbon_map`);
- unions (`union_map`, `union_on_map`);
- typed callable types (`complex_code_map`);
- parameterized class types (`parameterized_class_map`);
- type parameter types (`type_parameter_map`);
- wildcard types (`wildcard_type_map`).

When a class, hashdecl or enum is destroyed, `qore_purge_derived_types()` removes the derived types built on its
types from the caches and moves them to `retired_derived_types`, which is freed only at library cleanup.  Freeing
them earlier was never safe for two reasons:

1. **Raw pointers.** Values, code and caches hold derived types as raw pointers, without references (see the
   inventory).  A type check in any thread can be reading one at any time.
2. **Never-reused addresses are assumed.** `qore_get_type_identity_serial()` returns 0 for a derived type because
   its address is never reused, so every cache keys derived types by address alone.

A declaration that a derived type names is therefore retired, not freed: `type_owner_derived()` keeps it until
library cleanup (`qore_type_owner_release_last()`, `lib/QoreTypeInfo.cpp`).  A retired class releases its methods,
members and static variables (`QoreTypeOwner`), but it keeps its own allocation, its types and its name.

Step (b) (501a444c86) stopped a generic declaration's own type parameter types from keeping it.  What remains per
generation of a Program whose generic values were used (`examples/test/qore/classes/deleted-program-own-generic-cycle.qtest`)
is:

- 2 retired classes;
- 2 orphaned type parameter types;
- `Box<Foo>`;
- 2 complex list types and 1 complex hash type.

That is 10.39 KiB per generation (Release RSS).  I estimate that most of it is the two retired classes and that the
six derived types are 1-2 KiB; the step 2 test measures the split.

## Two different things to free

There are two separate things to free, with very different risks.

- **(A) The declarations that derived types name.**
  - They hold most of the memory.
  - Their types already have an identity serial, and the caches that can outlive them already key by it.
  - Freeing them needs no change to any cache keyed by a derived type's address.
  - It needs every pointer from a derived type to a declaration, or to a type the declaration owns, to stop being
    followed: the derived type is **orphaned**, as (b) does for type parameter types.  It also needs a grace period
    for the threads that read such a pointer just before it was orphaned.
- **(B) The derived types themselves.**
  - They are small, but a program that keeps creating and deleting Programs with generic code accumulates them
    forever.
  - Freeing one makes its address reusable, which breaks the serial-0 assumption of every holder in the inventory
    that keys or compares by address.
  - It also needs to know that no live value has it as its type, which is the per-value counting question.

**Proposal: do (A) first (stage 1) and (B) only if the measurement after stage 1 justifies it (stage 2).** Both use
the same epoch mechanism.  Stage 1 alone removes the declarations from the leak and changes no address-keyed cache.

## Inventory: where a derived type is held outside a value

In the tables, *Kind* says whether the holder can contain derived types (D), declaration types (C), or both.  *Key*
says whether it is a map or set keyed by a type address (addr), by address plus identity serial (addr+serial), or not
keyed (-).  *X-Pgm* says whether it can name types of another Program.  The quiescence point is when no thread can
still be reading the pointer once the holder has dropped it.

### Values (for reference: the free condition of stage 2)

| Holder | File | Lifetime | Notes |
|---|---|---|---|
| `qore_list_private::complexTypeInfo` | `include/qore/intern/qore_list_private.h:53` | the list | any thread |
| `qore_hash_private::complexTypeInfo` | `include/qore/intern/QoreHashNodeIntern.h:127` | the hash | copied on copy and `+` |
| `qore_object_private::instantiated_type` | `include/qore/intern/QoreObjectIntern.h:229` | the object | `Box<Foo>`, builtin `Future`/`Channel`/`Queue` type args; the object refs its class's declaration, not its type args' |
| `lvalue_ref::typeInfo` | `include/qore/intern/lvalue_ref.h:42` | the reference | holds a dependency ref on its Program only |
| `QoreClosureTypeContext` (`inst.type_args`, `receiver_type_info`) | `include/qore/intern/QoreClosureNode.h:123-162` | the closure | generic closures |
| call references `receiver_type_info`, `explicit_inst` | `include/qore/intern/CallReferenceNode.h:231,459` | the call reference | |
| iterators (`QoreListIterator`, `QoreListHashIterator`, `QoreHashIterator`, `SingleValueIterator`, `QoreChannelIterator`) | `QoreListIterator.h:85` etc. | the iterator object | |
| reflection `Type` (`QoreType::typeInfo`) | `modules/reflection/src/QC_Type.h:50` | the object | keeps the declarations (`QoreExternalTypeDeclRefs`), not the derived type |

### Derived types naming other types (what orphaning must cut)

| Holder | File | Kind | Notes |
|---|---|---|---|
| `QoreTypeSpec::u.ti` in `accept_vec` / `return_vec` | `include/qore/intern/QoreTypeSpec.h:389-395` | C, D | element type of every complex type; union members' specs; read by every type check (17 sites in `QoreTypeSpec.h`, 57 in `QoreTypeInfo.cpp`) |
| `QoreParameterizedClassTypeInfo::base_class`, `type_args` | `include/qore/intern/QoreTypeInfo.h:1640-1641` | C, D | |
| `QoreUnionTypeInfo::members` | `QoreTypeInfo.h:4545` | C, D | |
| `QoreComplexCodeTypeInfo::returnType`, `paramTypes` | `QoreTypeInfo.h:4865-4866` | C, D | |
| `QoreWildcardTypeInfo::bound` | `QoreTypeInfo.h:1754` | C, D | |
| `QoreTypeParameterTypeInfo` owners | `QoreTypeInfo.h:1716-1718` | declaration | already atomic and orphaned by (b) |
| or-nothing twins (`QoreParameterizedClassTypeInfo`, `QoreTypeParameterTypeInfo`, `QoreComplexBufferOrNothingTypeInfo`) | `lib/QoreTypeInfo.cpp:2141-2153,2296-2311,2384+` | D | point to the non-nothing twin, retired together |
| `QoreComplexReferenceTypeInfo::ref_type` | `QoreTypeInfo.h:2344` | D | owned and deleted with its parent |

### Code: IR (freed with the `QoreIRFunction` unless noted)

| Holder | File | Kind | Key | X-Pgm | Release / quiescence |
|---|---|---|---|---|---|
| `UserVariantBase::specialized_ir_cache` (`QoreGenericSpecializationKey`: receiver, `type_args`) | `include/qore/intern/Function.h:311-324,1755`; insert `lib/Function.cpp:9473-9511` | C, D | addr+serial (serial 0 for D) | yes | registered (`SpecializedIRCache::evictDeadTypes`, `Function.cpp:9515`); a running call holds a reference on the `QoreSpecializedIR`; quiescent when the last reference is released |
| specialized `QoreIRFunction::specialization_receiver_type_info`, `specialization_type_param_instantiation` | `include/qore/intern/QoreIR.h:4632,4635` | C, D | - | yes | freed with the specialization (above) |
| per-instruction types: `element_type`, guard `type_info`, `value_parse_type`, lvalue-path step `type_info`, `MakeList`/`MakeHash` `typeInfo`, `object_type_info`, `receiver_type_info`, `explicit_type_param_inst`, `NewHashDeclFromHash::hd` | `QoreIR.h:1588,2120,2138,2351,2753,2767,2794,2851,3084,3426,3584,3585,3644,3717,4039,4040` | C, D | - | via inlining and specialization | freed with the IR; quiescent when no thread runs it (Program thread count, specialization references) |
| derived types made by lowering (`qore_get_complex_hash_type`) | `lib/QoreIRLowering.cpp:21949,22295` | D | - | no | as above |
| analysis data: `value_facts[].type_info`, `exact_assigned_boxed_local_types` (values), `return_type_info` | `QoreIR.h:1321,4512,4521,4629` | C, D | - | no | as above |
| call-site caches `cached_return_type` | `QoreIR.h:3459,3516,3556,3592,3667,3726`; filled `lib/QoreIRInterpreter.cpp:4298,4541` | C, D | - | yes (inlined imported functions) | as above; written with the cached callee and validated with it (the instruction's fixed variant, the receiver class serial, or the variant serial in the JIT cache) |
| guard type profiles `TypeProfile::extended_type_counts`, `plugin_type_counts` | `QoreIR.h:1913,1936-1937` | C, D | addr (develop); addr+serial with #6421 | yes | #6421 registers and evicts only types with a nonzero serial; **derived types are counted unregistered** and stay until the IR is freed; only compared, never dereferenced (except plugin types) |
| other IR owners: `jit_owned_ir` (every generation, until the variant dies), `StatementBlock::cached_toplevel_ir`, `cached_toplevel_aot_debug_ir`, `helper_ir`, JIT work items' `owned_ir_func` | `Function.h:1709`; `StatementBlock.h:355,375`; `QoreIR.h:3198`; `QoreJIT.h:1269,1370` | C, D | - | as above | as above; `jit_owned_ir` keeps old generations for the variant's lifetime |

### Code: JIT native code and AOT

| Holder | File | Kind | Key | X-Pgm | Release / quiescence |
|---|---|---|---|---|---|
| type pointers compiled into JIT machine code as immediates (`getTypeInfoPointerArg()` plus direct casts; also `QoreTypeParamInstantiation*`) | `lib/QoreIRToLLVM.cpp:1529-1536` (about 13 callers), 9517, 19891, 19932, 20353, 20402, 23336, 23363, 23837, 24013, 24221, 27466, 33142, 33168, 33978, 34104, 36593, 37371; instantiations 22680, 22710, 26596, 26621, 27470, 27885, 28800 | C, D (including derived types created at codegen by `specializeType()`) | - | yes (specializations, importers, `deps`) | a `CodeUnit` is freed by `QoreJIT::releaseCodeOwner()` (Program teardown, `lib/QoreProgram.cpp:3752`; last specialization reference, `Function.cpp:7662`); units with no owner (AOT IR without a Program), units whose record failed for lack of memory (kept with their types in `QoreJIT::kept_units` until the JIT is released), and units another unit links to (`deps`) can live for the process; old code survives drop/recompile until the owner is released.  **Cannot be evicted: an immediate cannot be patched.** |
| `QoreAOTContext::type_path_cache` (receiver to resolved type), `hashdecl_path_cache` | `include/qore/intern/QoreAOT.h:199-208,443,455-459`; `lib/JITRuntime.cpp:5948-6050` | C, D | addr + base-class serial for a parameterized class receiver (`JITRuntime.cpp:5320-5364`) | yes | the variant's `cached_aot_ctx`; **relies on parameterized class types never being freed** (comment at 5326) |
| per-thread front caches for type and hashdecl paths | `JITRuntime.cpp:5444-5453,5978-5995` | C, D | addr, guarded by generation and `qore_get_method_dispatch_epoch()` | yes | invalid after an epoch bump; nothing bumps it when a derived type is freed |
| per-thread instanceof cache (path address, Program id) to type | `JITRuntime.cpp:7457-7488` | C, D | path + Program id | no | **relies on "the global registries of complex types, which are not freed"** (comment at 7425) |
| `QoreAOTMethodDispatchCacheEntry::receiver_type_info`, `arg_types[8]` | `QoreAOT.h:236-253`; `JITRuntime.cpp:21831,21914,21946` | C, D (argument value types) | addr + dispatch epoch | yes | kept until the call target is destroyed; safe only because class and hashdecl destruction bumps the dispatch epoch |
| `QoreAOTCallTarget::object_type_info`, `receiver_type_info`, `explicit_type_param_instantiation` | `QoreAOT.h:345-347`; resolved in `lib/QoreAOTRuntime.cpp` | C, D | - | yes | the variant's AOT context |
| `qore_builtin_type_path_table` | `JITRuntime.cpp:5946` | D (builtin-only, e.g. `hash<string, int>`) | path | no | never freed; its types name no declaration and are never retired |
| AOT images | `lib/QoreAOTBinary.cpp:6739-6747` | none | - | - | an image names types by path string and embeds no type pointers; images are never `dlclose`d |
| `aot_deferred_type_info_map` (placeholder types by path) | `lib/QoreTypeInfo.cpp:395-466` | placeholder (derived types can be built on it) | path | yes | never freed |

### Runtime holders other than code

| Holder | File | Kind | Key | Lifetime / quiescence |
|---|---|---|---|---|
| declarations: member, static variable and hashdecl member types, `BCNode::type_info`, `qore_class_private::type_param_bound_types`, `type_param_default_types`, `runtime_default_types` (filled lazily), `parameterized_vparents`; `typed_hash_decl_private::type_args`, `default_receiver_type_info` | `include/qore/intern/QoreClassIntern.h:1243-1245,2394,3010-3017`; `typed_hash_decl_private.h:92,973` | C, D | - | the declaration; a declaration that survives its Program references what it names directly (`QoreTypeOwner`) |
| signatures: `returnTypeInfo`, `typeList`, `type_param_*_types`, `nn_uniqueReturnType`, `UserClosureFunction::classTypeInfo` | `Function.h:261-262,534-535,3114,3535` | C, D | - | the function / Program |
| globals and typedefs: `Var::typeInfo` (also `is_ref` into another Program), `TypedefEntry::typeInfo` (copied into importers), `ConstantEntry::typeInfo` | `Variable.h:175-182`; `QoreNamespaceIntern.h:73`; `ConstantList.h:158` | C, D | - | the Program |
| locals: `LocalVar::typeInfo`, `refTypeInfo`, `narrowedTypeInfo` (parse tree); `ClosureVarValue::typeInfo`, `refTypeInfo` (refcounted) | `LocalVar.h:343-344,1417-1419` | C, D | - | the Program / the closure |
| `LocalVarValue::type_substitution_cache` | `LocalVar.h:189-205`; `lib/Variable.cpp:4884-4980` | C, D | addr (inputs and results; no serial; not registered) | a per-thread variable stack entry: quiescent when the frame is popped |
| parse-time AST nodes (`FunctionCallNode` type args and instantiations, `QoreParseListNode`/`QoreParseHashNode` types, operator nodes, `TryStatement`, `NewComplexTypeNode`, ...) | `FunctionCallNode.h:52-57,378,916-917` etc. | C, D | - | the Program's parse tree; some are read at run time by any thread running the Program |
| thread state: `ThreadData::current_receiver_type_info`, `returnTypeInfo`, `implicit_arg*_type_info`, `thread_local runtime_type_param_instantiation`, `RuntimeConfig::return_type_info`, saved copies in context helpers; `CodeEvaluationHelper` per frame; `LValueHelper` / `lvinfo` | `lib/thread.cpp:740,901-909,2239-2240`; `lib/Function.cpp:127`; `Function.h:1185-1213`; `Variable.h:1114,1750` | C, D | - | the current frame or call: quiescent when the thread leaves the call (or Qore code) |
| background thread start parameters `BGThreadParams::type_param_inst`, `receiver_type_info` | `lib/thread.cpp:2281-2283` | C, D | - | copied from the starting thread; read by the new thread at its start |
| generic caches: `specialized_ir_cache` (above), `typed_hash_decl_private::parameterized_hashdecl_cache` | `typed_hash_decl_private.h:889-945`; evicted `lib/TypedHashDecl.cpp:440` | C, D | addr+serial (0 for D) | registered and evicted: by the purge of a destroyed or retired declaration for the types that it destroys or retires, and for the mortal derived types built on it when it is retired (`qore_type_owner_release_last()`), not when they are freed, as a thread that stays in Qore code holds the free back; an entry made later for a retired mortal type is evicted when the type is freed with its group or handed to stage 1 (`qore_free_derived_type_groups()`); the evicted entry is released after the locks (`qore_generic_cache_release_list_t`) |
| bookkeeping: `derived_type_keys`, `type_param_owner_keys`, `QoreGenericCacheRegistry::by_type` / `by_cache` | `lib/QoreTypeInfo.cpp:611,618,813-815` | C, D | addr | cleaned by the purge; registry entries for a freed derived type must be removed before its address can be reused |
| the derived-type caches themselves | `lib/QoreTypeInfo.cpp:500-605` | D | addr of the types they are built on | the purge removes the entries; with freeing, a new type with an old address must not find a stale entry (it cannot: the entries are removed when retired) |

Checked and holding no type pointers: `cached_pre_instantiated`, `owned_locations`, the IR tier and OSR state,
`QoreCallTargetCheckCache`, `NativeClosureLeafCache` (keyed by serial), `ClosureInlineCache`, exceptions and call
stack info, `qore_program_private`, buffers (they hold an element enum), enum values, `typeinfo_map` (builtin types
only), and the plugin type descriptors (module types).

### What the inventory means for each stage

- **Stage 1 (free declarations, keep the derived types).**
  - No holder above keyed by a derived type's address is affected: no derived type's address is reused.
  - Holders of a declaration's own types are already handled, because these types are freed today when no derived
    type names them: the caches that outlive them key by serial or are evicted (#5765, #5790, #6421).
  - What is new is that a derived type that stays allocated must not lead to the freed declaration.  The second
    table lists every such pointer.
- **Stage 2 (free derived types).** Every holder keyed by a derived type's address, or embedding it, must either
  release it before the free or give it an identity.  That covers the specialization key, the parameterized hashdecl
  key, the guard profiles, the AOT type path caches, the instanceof and front caches, the dispatch cache, the
  substitution cache, and the registry and bookkeeping.
  - The simplest way is to give a mortal derived type a nonzero identity serial, taken from a never-reused counter
    when the type is created.  The existing (address, serial) keys then stop matching a reused address without
    further change.
  - The comments at `JITRuntime.cpp:5326` and 7425 describe invariants that stage 2 changes; that code must change
    with it.
  - **JIT immediates cannot be evicted.** A derived type embedded in a code unit can be freed only after the unit is
    freed.  The unit must therefore hold the derived type; see "the free condition".

## The epoch scheme

### Retire list

- When the purge retires derived types (stage 2), or the last release of a declaration finds only orphanable derived
  types naming it (stage 1), the items go onto a **pending list** under `ctl` instead of `retired_derived_types` or
  `retired_type_owners`.
- Each item records the global epoch at the time it was retired (`retire_epoch`).
- The global epoch is a 64-bit counter.  Each retirement batch increments it once, after the orphaning stores.

### Per-thread epoch publishing

- Each `ThreadData` gets one atomic 64-bit word, `type_epoch`.  0 means quiescent; otherwise it holds the global
  epoch the thread read when it entered.
- **Outermost entry and exit** (implemented in stage 1a): a thread runs Qore code exactly while it has a Program
  context (`ThreadData::current_pgm`), which only `lib/thread.cpp` sets, through `set_thread_current_pgm()`.
  - When the context is set from none, the thread publishes the current global epoch in `ThreadData::type_epoch`;
    when it is cleared, the thread stores 0.  A thread created with a Program context publishes it in its
    `ThreadData` constructor.
  - Setting the context from one Program to another (an inner entry, a call into another Program) is only a test of
    the two pointers.
  - The store is a sequentially consistent exchange: a thread entering Qore code must publish its epoch before it
    reads any type pointer (store-load ordering), so the exchange (a locked instruction on x86-64) is the price of
    an outermost entry.  It is never on the call path of code already running.
  - A consequence: the main thread runs Qore code for its whole run, and a thread that deletes a Program is in Qore
    code while it retires the Program's types, so without the quiescent waits of stage 1c nothing retired is ever
    freeable while the main thread runs.  Stage 1c is what makes the frees happen.
- **Blocked threads are quiescent at the listed waits.**
  - A quiescent wait stores 0 before it blocks, and republishes the current global epoch when it wakes.  Only the
    waits listed in "Quiescent waits (1c)" below are quiescent: the builtin waits made for the program (`Queue` reads,
    `Condition::wait()`, `Counter`/`WaitGroup` waits, sleep, `Thread` joins, file, stream and backquote I/O, and
    synchronous socket I/O through the result `Queue` of the async I/O controller), and the waits of binary modules
    made with the public `QoreQuiescentWaitHelper` (qore#8758).  The C++ `QoreCondition`, `QoreThreadLock`, the
    `SmartMutex`/`RWLock`/`VLock` waits and every other wait of library or module code are not.
  - This is safe only at waits that no type check spans.  A thread that loaded an element type through a derived
    type's spec and then blocks in an object or lvalue lock with that pointer in a local would break it.
  - Stage 1 therefore publishes quiescence only at the waits a Qore builtin performs on behalf of the program:
    `Queue::get`, `Condition::wait`, `sleep`, socket and file I/O, `Thread` joins.  At those, the caller's frame holds
    values (referenced) and code-held types (owned by IR, AST or code units), but no pointer obtained through an
    orphanable pointer.
  - Internal lock waits in the middle of an assignment (`VLock`, `QoreRWLock` inside `LValueHelper`) do **not**
    publish quiescence.  They are short, and a deadlock there blocks far more than retirement.
  - The list of quiescent waits is explicit, and each is reviewed against the inventory.
- Foreign threads (a JVM or Python thread registered with Qore) publish only while they are inside an entry.
  Registration alone does not make a thread active, so a foreign thread blocked in its own runtime does not hold back
  a grace period.

### Grace period and when frees run

- A pending item with `retire_epoch = E` can be freed once every thread's `type_epoch` is 0 or at least E,
  i.e. every thread has been quiescent at some point after the item was retired.  The scan uses
  `thread_list.anyThreadData()` (the pattern of `qore_stop_module_uncounted_entries()`, `lib/thread.cpp`).
- The scan is not on any fast path. It runs:
  - after each retirement batch, in the thread that retired it, which is typically the one deleting a Program;
  - at the outermost exit of a thread, only when the pending list is not empty: a relaxed load of a global flag;
  - at Program deletion.
- The free itself runs outside `ctl`, as the generic cache release list does today.
- No thread waits for a grace period.  Retirement never blocks: pending items wait for a later scan.

### The free condition

An item is freed only when both of these hold:

1. **Every thread has passed its retire epoch** (the grace period above).  This covers every transient pointer held
   by a running thread: locals in C++ frames, interpreter registers and type-check temporaries.
2. **Nothing persistent leads to it any more.**
   - **Stage 1: a declaration.**
     - Every derived type that names it has been orphaned.  Its pointers to the declaration and to the types the
       declaration owns are replaced, with release stores, by pointers to an immortal tombstone type per kind (an
       object type, a hashdecl type or an enum type; each `*`-variant accepts `NOTHING`).  The tombstone keeps the
       declaration's name for error messages; the name is copied when the derived type is orphaned, outside the
       lock, so the destructor path does not allocate.
     - This is (b)'s orphaning extended to every kind in the second table.
     - Semantics do not change.  A retired declaration already matches no value except values of an equal
       declaration, of which none exist (`QoreTypeOwner` comment, `include/qore/intern/QoreTypeOwner.h:48-80`), and
       the tombstone matches the same set.
     - Readers of the orphanable fields load them with acquire ordering. On x86-64 and AArch64 that is a plain load
       (AArch64: `ldar`), so type checks cost nothing measurable.  The fields become atomics, and every read site
       changes (74 `u.ti` sites, plus the other fields).
     - A value whose own type is the declaration's type (an object, a hashdecl value) still references the
       declaration, so the declaration is not released while such a value lives.  Reflection keeps its declarations
       (`QoreExternalTypeDeclRefs`).
   - **Stage 2: a derived type.**
     - No value has it as its type, and no holder in the code and cache tables keeps it.  Values are the
       per-value counting question.  The proposal is to count only **mortal** derived types, those whose
       construction reaches a user declaration (a flag set at creation).
     - `list<int>`, `hash<string, int>` and every builtin-only derived type are immortal: never retired, never
       counted.  Typed containers of them pay one predictable branch on a flag in the type; the type check reads the
       type anyway.
     - Containers of mortal types, objects with a mortal `instantiated_type`, closures with a mortal type context,
       and iterators and references naming one pay an atomic increment and decrement.
     - JIT code units, AOT contexts and specializations hold a count on each mortal derived type they embed or key
       by, released when the unit, context or specialization is freed.  This is the only way the immediates can be
       covered.
     - The registries and caches keyed by address remove a freed type's entries first; the mortal types' identity
       serials (see above) make any missed entry harmless.

### Bounding and reporting the delay

The delay comes from a thread that stays inside Qore code without passing a quiescent point: a long native call, a
loop with no blocking call, or a foreign thread inside an entry.

- **Memory bound.** The pending list holds exactly what is kept forever today (`retired_type_owners`,
  `retired_derived_types`).  The scheme never keeps more than today, and keeps it only until the slowest thread next
  passes a quiescent point.  The worst case, a thread that never leaves Qore code, is today's behaviour, not a leak
  the scheme adds.
- **Bookkeeping** (stage 1a): each retired declaration and derived type records its epoch (parallel vectors of
  `retired_type_owners` and `retired_derived_types`, under the type lock).  `qore_type_retirement_info()` counts the
  pending items, those whose grace period has passed (freeable), the oldest and newest pending epochs and the
  lowest epoch of the threads in Qore code; it reads the items before it scans the threads, so an item counted as
  freeable is one no thread can read.  Debug builds report it with `dbg_type_retirement_info()`.
- **Diagnostic of who blocks** (stage 1a): `dbg_type_retirement_blockers()` (debug builds) returns each thread that
  runs Qore code since an epoch before the newest pending item, with its TID and epoch.  The thread's location is
  not read there, as another thread's stack is read only with the handshake of `getAllCallStacks()`: a test or an
  operator calls `get_all_thread_call_stacks()` for it.
- **Teardown report** (stage 1a): with `QORE_DEBUG_TYPE_RETIREMENT` set, library cleanup prints the bookkeeping
  (`[TYPE-RETIREMENT] ...`) before it frees everything, as it does today.
- **No forced progress.** A grace period is never forced by interrupting a thread: it would need signals or safe
  points in native code, a far larger change.  The report makes the delay visible; it is not bounded in time.

### What the scheme does not cover

- **Transient pointers held across a quiescent wait.** Any C++ code that loads a type through an orphanable pointer
  and then waits in one of the quiescent waits.  Stage 1 must review each quiescent wait.  The list is deliberately
  limited to builtin-level waits (see above).
- **Native code that reads values without a counted entry.** A module that keeps Qore values in its own threads and
  type-checks them (a list `push()` from a JVM or Python callback thread) without entering a Program has no
  `type_epoch`.  Each such C++ API entry must be found and wrapped in an epoch entry, or the free is unsafe.
  - The binary modules in this repository and the module-* repositories need an audit.
  - The alternative is to publish in the type-check functions themselves, which covers every caller at the cost of
    a TLS lookup per check.  I propose the audit and an assertion: in debug builds, a type check of a mortal type
    asserts that the thread's `type_epoch` is set.
- **Stage 2 only, not stage 1:**
  - JIT units that no owner releases (units of AOT IR without a Program, OOM-recorded units, `deps` chains): their
    derived types are kept while the unit lives.
  - `aot_deferred_type_info_map` placeholders and derived types built on them: never freed (path-keyed, process
    lifetime).
  - `jit_owned_ir` keeps every IR generation of a variant, and with it its derived types, until the variant dies.
- **Found by the inventory and handled separately** (not derived types): the type arguments that a call reference
  or a closure holds did not keep their declarations; they keep them since #6489 (`QoreTypeDeclRefs`), as values
  and objects do since #5790.

## Stages 1b and 1c: what was built

Stage 1b (freeing declarations) and stage 1c (quiescent waits) ship together: without 1c, the main thread runs Qore
code for its whole run and holds back every retirement.

### Tombstones (`lib/QoreTypeTombstone.cpp`)

**Deviation from the proposal above.** The proposal said a retired declaration matches no value except values of an
equal declaration, "of which none exist", and that a name-only tombstone matches the same set.  It does not: another
Program parsed from the same source has equal declarations, and today a value typed with a deleted Program's
declarations (`list<Foo>`, `list<hash<HD>>`, `list<E>`) accepts their values, and an empty `list<Foo>` is a
`list<Base>` of the new Program.  A name-only tombstone would have broken that reload pattern, so the tombstones
reproduce the equality of the declaration (decision by prof, recorded for David):

| Kind | Equality the type checks use | The tombstone keeps |
|---|---|---|
| class | `qore_class_private::equal()`: class ID, or name and signature hash | the name, path and signature hash; the tombstones of the base classes (with their access and virtual flags, and the parameterized parent types); the type parameters with the tombstones of their bounds and defaults; the raw-acceptance flags |
| hashdecl | `typed_hash_decl_private::equal()`: name, path and members, also the inherited ones (the parents are compared in the same way), member types compared with `QoreTypeInfo::equal()` | the name, path and type parameters; the members, with the tombstones of their types and their defaults when they are simple values; the parent's tombstone; a concrete declaration of a generic hashdecl is that of the generic hashdecl's tombstone with the tombstones of its type arguments |
| enum | `qore_enum_decl_private::parseEqual()`: name, base type and members | the name, path, base type and members |

- A tombstone is a real, empty, builtin (`sys`) declaration, so it is never retired, and the existing type check code
  runs on it unchanged.
- Tombstones are **interned by a fingerprint** of the properties above, so a Program created and deleted repeatedly from
  the same source adds no tombstone after the first deletion.  Declarations that refer to each other are a group, which
  has one fingerprint, written from the first one of its declarations by name; each of them is named by the ID of that
  fingerprint and its place in it.  A declaration is written at most twice for a request, by however many paths it is
  reached (`examples/test/qore/classes/type-retirement-linked-hashdecls.qtest`), and the fingerprint does not depend on
  the declaration that the group is entered at.  When the tombstone of one declaration of a group is found, those of the
  others are recorded with it (`QoreTombstoneBuilder::cacheGroup()`), as the group is not fingerprinted as a whole once
  one of its declarations is replaced by its tombstone.  The exception is a group with two declarations of the same kind,
  path and name (of two Programs): its fingerprint depends on the declaration that it is entered at, so a deletion that
  keeps the declarations in another order can add the tombstones of that order, once for each order.  The same
  holds for a declaration outside a group that names a concrete declaration of a generic hashdecl inside it.
- The recursion ends at builtin declarations and builtin types, which are referenced directly; a user declaration is
  always tombstoned, live or not, so a tombstone never points to a user declaration and keeps nothing alive.
- The tombstone of each declaration is cached in its `QoreTypeOwner` (`type_owner_tombstone`).  A tombstone is made when
  a pointer is orphaned, and so only for a declaration that a type kept until library cleanup names: the mortal types
  of stage 2 are freed with the declarations that they are built on and are not orphaned.
- What a tombstone is made from is kept until the declaration is freed, so it can be made at any time until then:

  | Declaration | Made from | Kept by |
  |---|---|---|
  | class | its base classes | `type_owner_retire_held()` |
  | class | what the bounds and defaults of its type parameters and the types of its generic base classes name | `type_owner_walk_names()` |
  | hashdecl | its parent | `type_owner_retire_held()` |
  | hashdecl | what the types of its members name | `type_owner_walk_names()` |
  | concrete declaration (`HD<X>`) | its generic hashdecl and what its type arguments name | `qore_type_owner_keep_names()` |
  | enum | nothing else | |

  A type parameter type loses its pointer to its declaration when that is retired.  It keeps the declaration's serial
  number (`getOwnerSerial()`), by which the declaration is found among those that the tombstone is made from; if it is
  not found, no tombstone is made and the declaration is kept until library cleanup.
  Each of them keeps in turn what its own tombstone is made from.  Debug builds assert that each declaration and type
  that a tombstone is made from is not freed (`qore_assert_tombstone_source()`).
- `~QoreTypeOwnerBatch()` makes the tombstones of the declarations that do not make the types built on them mortal
  (those of a Program that an embedder creates) before it releases any declaration, if derived types name them: these
  types are all kept until library cleanup.
  A parse that fails removes its declarations (`qore_program_private::internParseRollback()`) in a batch of the same
  kind (`qore_ns_private::getRollbackTypeOwners()`: the pending declarations of the namespaces that existed, and every
  declaration of the namespaces the parse added); they name each other's types without references as well, and the
  lists free them in hash order.
- A type parameter of a function or method has no declaration to make a tombstone from.  Once the function is
  destroyed, its name, its index and "or nothing" are all that is left of it, and the tombstones' registry has one pair
  of types (`A`, and `*A` built on it) for each name and index that all Programs share.  The pair belongs to no function
  from the start and is not in the cache of type parameter types, so no function that exists is given it.  It is freed at
  library cleanup after the types that name it.
  The type checks compare type parameters by their addresses, so a type that names the type parameter of a deleted
  function is not equal to the one of a tombstone that was made from it.  No way is known in which a value gets such a
  type: each call of generic code binds every type parameter, and a closure or call reference made in it keeps the type
  arguments.
- A type that is freed with a declaration, but whose names have been replaced already, as one built on an orphaned
  immortal type, is made from its parts again (`examples/test/qore/classes/type-retirement-generic-arguments.qtest`).
- What cannot be tombstoned (a type parameter of a function or method that still exists, an unknown kind of derived
  type that names a user declaration, nesting deeper than 64, a refused type): no tombstone is
  made, the pointer is not orphaned, and the declaration is marked unfreeable (`type_owner_unfreeable`): it is kept
  until library cleanup, as before.
- A concrete declaration of a tombstone is a builtin one, which is never retired, and only the cache of its generic
  hashdecl holds it.  A type argument of it can be a derived type that names a tombstone already and that the generic
  caches give up with its declaration: `ParameterizedHashDeclCache::evictDeadTypes()` leaves the entry of a builtin
  declaration that belongs to no binary module in the cache, as the types that are kept until library cleanup name it.
  Its type arguments are kept as long: a derived type that is not mortal is, and a mortal one never becomes a type
  argument of a tombstone, as no tombstone is made with it (`QoreTombstoneBuilder::tombType()`).  Its path is frozen,
  as that of a declaration that leaves the cache is
  (`examples/test/qore/classes/type-retirement-generic-arguments.qtest`).
- Not reproduced: the `orig` identity shortcut of hashdecl equality (the structural comparison that follows it gives
  the same result for the copies of one declaration), a member default that is not a simple value (a plain hash
  converted to the hashdecl through a kept value gets no such default), and `injectedClass`.

### Orphaning

- The orphanable fields are read with acquire loads: `QoreTypeSpec::u` through `uTi()`, `uQc()`, `uHd()` and `uEd()`
  (the union is `mutable` and the stores are `__atomic` stores, so the `const` spec members could stay const);
  `QoreOrphanablePtr<T>` for `QoreParameterizedClassTypeInfo::base_class` and `type_args`,
  `QoreUnionTypeInfo::members`, `QoreComplexCodeTypeInfo::returnType` and `paramTypes`, and
  `QoreWildcardTypeInfo::bound`; vectors are returned as read-only views (`QoreOrphanablePtrVecView`).
- A gap found in review: the conversions of `softlist<T>` captured the element type in lambdas.  They read it from a
  shared orphanable cell now.  `QoreComplexReferenceTypeInfo`'s hard reference type, made on demand, is orphaned with
  its parent.
- **A retired derived type is orphaned from the declaration being retired.**  Its pointers to that declaration and
  to its own types are repointed to the tombstone.  Its pointers to other user declarations, which are alive, are
  left as they are, because code that compares declarations by identity must still find them.  (An earlier version
  orphaned every user declaration at once, and the substitution of `T` in `Box<*Foo>::set(T)` failed after `Foo`'s
  retirement, as the base class had become the tombstone of `Box`.)  They are recorded
  (`retired_derived_naming`: declaration to retired derived types) and orphaned when that declaration is retired in
  turn.  On the destructor path (a declaration destroyed, not retired), the destroyed declaration's own pointers are
  left, as before; they are compared by address and never read, as the declaration can be partly destroyed.
- The order is: the purge removes the derived types from the caches (under `ctl`), the orphaning stores run outside
  the lock (the tombstones are made under their own registry lock, which is taken before `ctl`), then the epoch is
  incremented and recorded for the derived types and, after `retireTypeOwner()`, for the declaration.  An epoch
  recorded is therefore always after the orphaning stores that it covers.
- **A derived type whose named declarations are retired concurrently is orphaned from each of them** (issue #8442).
  - A retirement publishes the thread's epoch before the purge and keeps it until its derived types are orphaned, and
    marks the declaration's `retired_derived_naming` entry taken (`QoreTypeOwner::type_owner_naming_taken`, under
    `ctl`).
  - A pair (declaration, derived type) found afterwards is recorded in the entry unless it is taken; then the thread
    that found it orphans the type from the declaration at once, within its epoch, and takes the declaration's epoch
    again if it has one (`qore_record_named_decl()`, `qore_orphan_late_derived_types()`).  The purge, and the hand-off
    of derived types made immortal (`qore_retire_immortal_derived_types()`, whose epoch spans from its read of the
    retired bases to the end), both do so.  A pair of an unfreeable declaration is dropped (its pointers need no
    orphaning), and each pair is processed once, so the orphaning ends.
  - The hand-off also takes the epochs of the retired bases that it orphaned the types from again, after the
    orphaning stores: once the types are unlinked, such a base can be an ordinary candidate of the same free, and a
    thread that entered Qore code after its retirement can hold a pointer read before the orphaning.
  - A retired derived type is unlinked from its bases when it is recorded (`qore_record_retired_derived_type()`, after
    the record, so that a failed record leaves it linked).  The link kept its retired bases, and the type can still name
    them until they are orphaned from it (by a late orphaning or a hand-off in another thread): the retired bases that
    it is unlinked from take the recording's epoch, which the recording thread took under the lock after its own
    epoch was published, so that it holds their free back until it has orphaned them.  The hand-off skips a type that
    such a recording unlinked before it read its bases.
  - A free compares a declaration's epoch with the one it read with its candidates, and leaves a declaration whose
    epoch was taken again to a later scan (`qore_type_retirement_free()`); the free of a group skips a declaration
    whose epoch was taken after the scan read the global epoch, or that a thread in Qore code has not passed
    (`qore_free_derived_type_groups()`).
  - A failed allocation after the entry was taken keeps every declaration that the types concerned name until library
    cleanup (`QoreDerivedTypeOrphaner::keeper()`, which allocates nothing).  A hand-off whose allocation fails keeps
    the bases of the types still linked and what those types name the same way and returns normally: the types stay
    linked, and as their bases are unfreeable, they are not handed off again.  A type that is not linked anymore was
    recorded, by a retirement of one of its bases or by the hand-off itself before the failure, and is left to that
    record: its bases can have been freed, and are not read.  A live base made unfreeable so is not orphaned from the
    types when it is retired later (its pairs are dropped): they keep naming it, which is safe as it is never freed
    before library cleanup.  Only allocations fail there: the hand-off catches `std::bad_alloc` only.
  - Debug hooks: `dbg_type_retirement_hold_arm()`, `dbg_type_retirement_hold_wait()` and
    `dbg_type_retirement_hold_release()` hold a thread at a point of the retirement or free of declarations
    (`QoreTypeRetirementHoldPoint`); `dbg_type_retirement_decided_twice()` tells how often a declaration was decided by
    another thread while a thread was held in the release of its reference to it (always 0);
    `dbg_type_delete_quiescent()` deletes an object with the calling thread quiescent;
    `dbg_type_retirement_fail_alloc_at()` makes an allocation of the retirement or free of declarations fail at a
    point (`qore_retirement_alloc_point_e`), in the calling thread;
    `dbg_program_set_deletable_decls()` makes a Program's declarations keep their derived types until
    library cleanup, as those of a Program that an embedder creates; `dbg_type_decl_spec_tombstones()` tells whether
    the specs of a type name tombstones (`examples/test/qore/classes/type-retirement-concurrent-naming.qtest`,
    `type-retirement-unfreeable-naming.qtest`).

### Publishing the epoch

The 1a publish (`exchange(load(epoch))`) had a gap: a scan made between the thread's load of the global epoch and its
store reads 0 and frees, while the thread goes on with an epoch from before the retirement and can read the pointer
before it was orphaned.  `qore_publish_type_epoch()` stores the epoch and loads the global epoch again: in the total
order of sequentially consistent operations, a scan that read the slot before the store is ordered before the second
load, which then reads the retirement's epoch and synchronizes with its orphaning stores.

### The free (`qore_type_retirement_free()`)

A retired declaration is freed when:

1. its epoch is recorded (its derived types are orphaned) and every thread's epoch is 0 or at least it;
2. it is not unfreeable, and no declaration keeps it (`type_owner_kept_by`).  A retired hashdecl keeps what is recorded
   as named by its members (`type_owner_names`, taken for the declarations of a Program when it is deleted); a retired
   class keeps only the declarations of the bounds and defaults of its type parameters and of the types of its generic
   base classes (`Box<Foo>`), which its tombstone and the type checks read (`type_owner_get_kept_names()`); and so does
   each declaration that they reach through these names, through parents and base classes and through the source of a
   copy (`type_owner_walk_names()`; see below).  What a declaration keeps is counted per keeper and released when the keeper
   is freed.  What it held by reference before it was retired (`type_owner_retired_held`: its base classes, for
   example) is referenced again before `type_owner_kept_by` is lowered, under the same hold of the type lock
   (`type_owner_release_keeps()`), so that it is always either kept or referenced until the keeper's destructor
   releases it.  A concrete declaration of a generic hashdecl (`HD<Foo>`) keeps its generic hashdecl and the declarations
   that own its type arguments and the types of its own members, or that those types are built on, from before it is
   published (`qore_type_owner_keep_names()`);
3. only its retirement holds a reference to it (the reflection API and #6489's references keep it).

A holder that keeps the declarations of a mortal type and does not count the type itself (`QoreExternalTypeDeclRefs`,
`QoreTypeDeclRefs`, `QoreTypeDeclPin`) references every declaration of its **base set**, also for wildcard, union and code
types.  By point 3 for each of the bases, such a holder keeps the type, too.  For the types that are kept until library
cleanup, the bound of `? super X` is not kept whole: their pointers are repointed to the tombstone at the retirement.

The declarations that a declaration names must exist when it is retired and as long as it is retired.  Two rules give
that:

- **Each declaration keeps what it names itself.**  The walk from a declaration makes every declaration that it reaches
  keep its own names, once (`type_owner_names_kept`), so what a declaration names is kept as long as that declaration
  exists, whichever of the declarations that keep it is freed first.  The total cost is proportional to the number of
  names, however many declarations keep each other.  That a declaration is kept is no proof that it was walked: a
  concrete declaration of a generic hashdecl keeps what it is compared by without a walk.
- **Keep first, then release.**  The declarations of a Program, and the members that leave a group of survivors, name
  each other without references and are released one after the other, in no particular order.  Those that will be
  retired (something keeps them, or a derived type is built on them) are walked before the first one is released, under
  the same lock: in `~QoreTypeOwnerBatch()`, `type_owner_group_sweep()` and `type_owner_collect_group()`.  A member of a
  group can be one of them without being retired yet: a derived type can be built on it while the group keeps it.  The
  last live member of a group is decided again after the group was collected (`qore_type_owner_release_last()`), as a
  member that leaves can keep it.
- **One thread decides.**  The last reference to a declaration is released with the type lock held, and the declaration
  is decided before the lock is released (`qore_type_owner_release_last()`); every other reference is released without
  the lock (`QoreTypeOwnerReferenceCounter::derefShared()`).  Code that references a declaration again without having a
  reference to it (the maps of derived types, a member of its group) does so under the same lock, so the declaration is
  either still referenced then or already decided.  Some references are taken without the lock: the count is therefore
  read again before the declaration is decided, and the release of a reference to a declaration that is already marked
  as retired decides nothing.
  No code releases a reference that can be the last one while it holds the type lock (asserted in debug builds).
- **Held members stay complete.**  A member of a group that is not retired can hold another one without a reference (a
  subclass holds its base classes).  Each declaration counts the members that hold it so
  (`QoreTypeOwner::type_owner_group_held_by`): while there is one, a declaration whose last reference is released is
  kept for the group as it is, also if a derived type names it.  It is retired when it is released after it left the
  group: when the members that held it were released, or keep it as retired declarations themselves.

A concrete declaration of a generic hashdecl belongs to the cache of the generic one.  When the generic one is retired,
its cache is closed: a concrete declaration that a cache gives up, or that is made afterwards, is retired when its last
reference is released (`type_owner_retire_always`), so it stays valid for a thread that got it from the cache or made
it.  One of a builtin generic hashdecl whose type arguments name declarations of Programs has a lifetime as they do;
those of the generic hashdecls of binary modules stay module declarations.

The scan runs at the outermost exit of a thread from Qore code
(`ProgramThreadCountContextHelper::restoreContext()`, `~QoreProgramContextHelper()`), at the end of each quiescent wait
and from the debug hook `dbg_type_retirement_free()`; not after a retirement, as the retiring thread usually runs
Qore code since before it (it holds the retirement back itself) and can hold locks of the Program being deleted.  It
never waits; a free that releases a keeper rescans.

With fewer than 256 retired declarations (`QORE_TYPE_SCAN_ALL_MAX`), every scan examines all of them.  With more, most
are ones that earlier scans could not free, and examining all of them each time would make every wait cost more with
each of them.  Full scans in a row (a burst of three, longer while they free many) then alternate with a pause of one
scan for 64 retired declarations, or of 60 seconds of the monotonic clock if that is shorter
(`type_owner_scan_begin()`, `type_owner_scan_end()`):

- a scan in a pause examines only the declarations retired in the last 64 to 128 scans of the pause or since the last
  burst, and does not search for cycles; a new retirement does not restart the pause, and ends it only when the number
  of retired declarations has doubled since it began, so that new cycles, which the pause does not free, cannot make the
  list many times longer before the next burst;
- a declaration that such a scan does not free, a new cycle included, is examined by the scans of the next burst, which
  are full, and so by one that begins at most (number of retired declarations / 64) scans after the last burst.  The
  first scan of a burst checks the blockers of the cached result of the cycle search;
- in a chain of declarations that keep each other, each layer can need a burst of its own if threads in Qore code hold
  the snapshots back; without such threads, one full scan frees the whole chain.  A scan that ends early (for lack of
  memory, or while a retirement orphans types) does not count for a burst;
- the time limit keeps a pause far shorter than `QORE_DERIVED_GROUP_MAX_WINDOW`, so that a snapshot that a long-running
  thread holds back can still be used after it.  A process whose waits are rare therefore makes full scans more often,
  at most one burst a minute besides the ones that the number of scans starts;
- `dbg_type_retirement_free()` examines everything by default, and library cleanup frees everything.

The average cost of scans that run one after another is bounded this way, not the cost of a single one.  Every scan that
begins during a burst is full, also when many threads scan at once, and only one of the scans that run at the same time
counts for the burst.  The walk over the groups of declarations that
live ones name is made by every scan: it depends on the number of these groups, not on the retired declarations.

The
freed declaration is released through its normal last-reference path (`qore_type_owner_release_last()` decides
nothing for it), so its destructor runs the same purges and dispatch-epoch bumps as any other free.

From the start of library cleanup (`qore_cleanup()`, once every thread has ended: `qore_type_retirement_shutdown()`),
the declarations retired (those of the modules' Programs, which are deleted then) are kept until library cleanup frees
them, as before: no tombstone is made and nothing is orphaned or freed, as the process ends.

### Binary module declarations that Programs' declarations name (qore#7533)

Builtin (system and binary module) declarations are not decided with the declarations of Programs
(`isTypeOwnerSystem()`): they name each other directly and are freed with their namespace.  `qore_cleanup()` deletes
the modules (`QMM.cleanup()`, user modules before the modules that they require) before it clears the Programs that are
still referenced (`clearRemainingPrograms()`, such as a Program that holds itself in a global variable), so a binary
module's declarations can be freed while a declaration of a Program still names them, and the Program's
`QoreTypeOwnerBatch` read the freed types.  The declarations of the system namespace (`Qore::`) are freed with
`staticSystemNamespace`, after every Program, so only the original declarations of binary modules
(`isTypeOwnerModule()`) are referenced.

The rule is ownership, not the module context of a declaration's creation.  A builtin declaration that belongs to no
binary module is marked (`not_module_decl`, `setNotModuleDecl()`): the constructor of `StaticSystemNamespace` marks
every class, hashdecl and enum of the namespace tree that it has built, with the concrete declarations that its generic
hashdecls have made by then, such as `KeyValueInfo<auto>` (`mark_static_system_namespace_decls()`, before any other
thread exists); the pseudo-classes (`pseudo_classes_init()`) and the tombstones (`QoreTombstoneBuilder`) are marked
when they are made.  A copy of a hashdecl or enum, a concrete declaration made afterwards and an imported copy of a
class keep the mark of their source, and a class shares its private data with its copies in Programs; a concrete
declaration copies the mark rather than reading its generic's, as it does not reference its generic, which can be a
module's that it outlives.  Every other original builtin declaration is a module's, whenever it is made: module-jni and
module-python create builtin classes when they are first needed, after the module's initialization, with no module
context or with the context of a user module being parsed.  Copies are never module declarations themselves, as before
(`isTypeOwnerSystem()` is false for a hashdecl or enum copy).

The references follow compound types: a member of type `list<ModEnum>` or `hash<string, hash<ModHd>>`, a union, a
parameterized class or a code type names the module declarations of its element, member, argument, parameter and return
types (`qore_type_owner_add_module_names()`, which walks the orphanable views of the type arguments and parameter types,
as `QoreDerivedTypeOrphaner` does, and does not walk into the declarations that it finds nor into type parameters).  A
module class is the exception, one level deep: a class's type is shared with its copies, so a Program names the
module's original class, whose member, static variable, signature and type parameter types (and those of its module
base classes) are read by the code of the Program that calls it, so the module declarations that they name are
referenced with it (`getTypeOwnerModuleSignatureNames()`, added by `qore_type_owner_add_module_class_names()`, once
per class in a `QoreTypeOwnerBatch`), but not what those name in turn.  A Program names a copy of a module's hashdecl,
which references what its members name itself (below), and an enum names no declaration.  The derived-type retirement
does not cover them: a builtin declaration is never retired, so a derived type that names one is not what keeps it.
Three references close the window:

- A hashdecl copied into a Program shares the types of its source's members, so a copy of a module's hashdecl names
  the module's original enums, hashdecls and classes; a module's enum could then live on only through the constants of
  the Program, which `waitForTerminationAndClear()` releases before the batch reads the member types.  A hashdecl copy
  (and a concrete declaration of one) references the module declarations that its member types name, and those of its
  parents for as long as they are module declarations (a parent's members are read with the copy's), with what the
  module classes among them name in their own types, from when it is made (`copy_module_names`), and releases them
  last in its destructor, after its source (`copy_source`).  A copy of a copy reuses its source's list, and a module's
  hashdecl computes its list once for all its copies (`getBuiltinModuleNames()`).
- An enum copied into a Program references its original if the original is a module's (`orig_ref`), released last in
  its destructor: the module's C++ code makes values from its original's members (`QoreValue::makeEnum()`), and the
  code of a Program cleared after the modules can call it.
- Every other declaration of a Program references the module declarations that it names from the first batch that it
  is in (`QoreTypeOwner::type_owner_module_refs`: `getTypeOwnerNames()` lists them with the user declarations that it
  names directly, and `QoreTypeOwnerBatch::init()` takes them apart from the names, which only list the declarations
  of Programs) until it is destroyed (`qore_type_owner_destroyed()`), whether it survives, is retired or is freed: a
  class of a user module whose signatures name a binary module's class (a class's type is shared with its copies, so
  it is the module's original) survives the module's Program through its copy in another Program, which reads the
  signatures when it is deleted.  A hashdecl copy does not list them, as it references them itself.

So the batch of a Program cleared after the modules reads no freed module type: a declaration that it reads is either
a copy that references what it names, or one whose own Program's batch (which ran while the Program's copies or the
module kept the module declarations) took the references.  Builtin classes copied into a Program are builtin
declarations themselves and are not walked by the batch.

### Quiescent waits (1c)

`QoreTypeQuiescentWaitHelper` stores 0 in the thread's slot before the wait and publishes the epoch again after it,
unless the thread runs an unsafe frame (below); then it frees what can be freed.

| Wait | Where | Review |
|---|---|---|
| `Queue::get()`, `shift()`, `pop()` (also the result Queue of every synchronous `Socket` operation, which the async I/O controller runs) | `qore_queue_private::waitReadIntern()`, around the condition wait only | the queue lock is held; no type is read in the wait; the room and consume notifiers, which can run code, run after the lock and outside the quiescence |
| `Condition::wait()` | `condition_wait_impl()` | the smart lock is released and taken again inside; no type is read |
| `Counter::waitForZero()` | both variants | no type is read |
| `WaitGroup::wait()` | | no type is read |
| `thread_join()` | around `QoreThreadList::joinThread()` | no type is read |
| `sleep()`, `usleep()`, `Socket::poll()`'s sleep, the file lock retry | `qore_cancellable_sleep()` | no type is read |
| file, stream and backquote I/O | `qore_quiescent_cancellable_poll()` in `QoreFile.cpp`, `InputStream.cpp`, `OutputStream.cpp`, `BackquoteNode.cpp` | no type is read; not in `qore_cancellable_poll()` itself, as the AOT jobserver wait uses it in the middle of a compilation |
| the blocking waits of binary modules (qore#8758) | `QoreQuiescentWaitHelper` (public, qore/qore_thread.h), made by the module around the blocking call | the module's contract (see the class): in the scope it dereferences no value, checks, converts or creates no value of a non-builtin type, calls no Qore code and raises no exception; debug builds assert that no Qore code is entered (below) |

Not quiescent: the lock waits (`Mutex`, `RWLock`, `VLock`, `SmartMutex`, the lvalue locks), the `Queue` write waits,
and every wait of library code that is not listed.

A binary module's wait made without `QoreQuiescentWaitHelper` holds back the free of every declaration retired after
the thread entered Qore code, for as long as it blocks.  A server's threads that block in a module's receive for the
life of the process (the ZeroMQ receivers and the event caches of Qorus, qorus#1548) kept every declaration retired
after startup, with what each keeps (the copies of the classes that it inherits, its code): the Programs of services
whose initialization failed leaked a class graph each.  The ZeroMQ module makes its waits with the helper.

The internal `QoreTypeQuiescentWaitHelper` and the public helper share one implementation
(`qore_quiescent_wait_enter()`/`qore_quiescent_wait_leave()` in `lib/thread.cpp`): every wait is counted in the
thread's `ThreadData::quiescent_wait_depth`, whether or not it cleared the epoch (an unsafe frame, an outer wait, a
thread outside Qore code), and the epoch is published again and the free run when the wait that cleared it ends.

- **No Qore code in a quiescent wait** (debug builds): `CodeContextHelperBase::init()`, which every frame of Qore
  code enters (user and builtin functions and methods, call references, destructors, the JIT and AOT entries),
  asserts that the depth is 0 and that the thread is not freeing retired declarations
  (`qore_quiescent_wait_check_entry()`); the type-check assertion (`qore_type_check_epoch_assert()`) reports the
  depth.  The hook `dbg_quiescent_wait_misuse()` makes the entry check count instead of assert, for the tests.
- **The free at the end of a wait** runs with the locks that the waiting code holds (the queue lock, the smart lock
  of a `Condition`, a module's own lock), as it runs no Qore or module code: a retired class has released its
  methods, static variables and data when it was retired, and freeing it only drops links, purges caches and
  releases declarations.  The entry assertion above covers the free too.
- `q_deregister_foreign_thread()` asserts that the thread is in no quiescent wait: the wait would write to its freed
  `ThreadData` when it ends.

### Frames that hold types read through derived types (the audit)

A wait is quiescent only if no frame of the thread holds a pointer that it read through a derived type and uses after
the wait.  The audit of `lib/` found:

| # | Holder | Handling |
|---|---|---|
| 1 | the call's inferred type arguments (`CodeEvaluationHelper::type_param_instantiation`, current as `runtime_type_param_instantiation`), read from the arguments' derived types (`T` = `Foo` from a `list<Foo>`) | unsafe frame |
| 2 | the substituted return type (`setReturnTypeInfo()`), read through the receiver's type arguments or #1 | unsafe frame (only in a frame with a receiver type or type arguments) |
| 3 | `LocalVarValue::type_substitution_cache` | reset when the slot is set for a new variable (`LocalVarValue::set()`), so it never outlives its frame; filled only in unsafe frames |
| 4 | the parameter types substituted for default argument processing (`Function.cpp`) | unsafe frame (the receiver is set before the arguments are processed) |
| 5 | `BGThreadParams::type_param_inst` and `receiver_type_info`, copied to a new thread, which publishes a later epoch | the new thread's frame is unsafe if it has type arguments or if the receiver type is unsafe (`QoreTypeInfo::isUnsafeReceiver()`), and `BGThreadParams` holds `QoreExternalTypeDeclRefs` on what they name, as the starting thread's epoch is not inherited; a plain class receiver is referenced too, as its type is a part of its class, and so is the class context (`class_ref`) |
| 6, 7 | `QoreHashIterator::value_type` (from the iterate operator, `HashIterator`, `HashPairIterator` and their reverse forms): kept for the iterator's lifetime, so a persistent holder | `QoreTypeDeclPin`: references to the user declarations that the type names (no allocation and no lock for a type that names none) |
| 8 | the element types of `QoreListIterator`, `SingleValueIterator`, `QoreChannelIterator` (read only through the virtual `getElementType()`) | `QoreTypeDeclPin` |
| 9 | hmap and hmap-select: the common value type, which can outlive the last value of it (a duplicate key replaces it) | the value that the type was read from, as the result hash holds it; before a value is replaced (`qore_hash_private::keepCommonType()`), or if the type changes or comes from a value that does not own its type (a weak reference, an enum value), a `QoreTypeDeclPin` with the result hash (`pinCommonType()`); released at the end of the operator (`HashSetCommonType` in compiled code) or with the hash |
| 9a | hash and list literals in the AST interpreter: the common value type while the next key and value are evaluated, which can outlive the last value of it (an equal key replaces it) | the hash under construction, as in row 9; `QoreTypeDeclPin` for a list; compiled code evaluates and holds all values first |
| 10 | running specialized code (IR, JIT) for `Box<Foo>`, whose IR and code embed `Foo`'s types; the running call holds the specialization, not `Foo` | unsafe frame: every entry into generic code goes through a frame that sets a receiver type or type arguments |
| 11 | closures and call references made in generic code (`QoreClosureTypeContext`) | #6489 (`QoreTypeDeclRefs`), which must land with or before this; a reference to a static method keeps those of the type arguments of its receiver; the closure's frame is unsafe while it runs |

The frames that set a receiver type whose type arguments name user declarations (`QoreTypeInfo::isUnsafeReceiver()`,
one load of a flag set when the parameterized class type is made: a plain class receiver, the type of the object's
class, and a builtin generic such as `Queue<int>` are not counted), or infer type arguments that name user
declarations, are counted in `ThreadData::type_unsafe_frames` (`qore_type_unsafe_frame_add()`): `CodeEvaluationHelper` (when it sets a receiver type or infers type arguments),
`QoreClosureTypeContextHelper`, the JIT's `ReceiverTypeInfoGuard` and `TypeParamContextHelper`,
`BGTypeParamInstantiationHelper` and `HashDeclDefaultReceiverHelper`.  The count is changed only in generic code.  The
IR and AOT specialization guards of the lowering (`Function.cpp`, `QoreAOT.cpp`) and `IRClosureSpecializationGuard`
run no user code and are not counted.

An ordinary call runs develop's code in `CodeEvaluationHelper`: the frame is marked only in branches that generic calls
take.
- An explicit receiver is tested in `substituteCallerReceiverTypeParams()` with the value that it tested before: the
  contains-type-parameter cache of `QoreTypeInfo` (-1 not known yet, 1 or 0) also holds `QTI_CTP_UNSAFE_RECEIVER`, so
  the test of a value that is not 0 takes the receivers that can contain a type parameter or name user declarations;
  the type of a plain class is 0, and the other readers of the cache (the IR and JIT coercions of local variables)
  are unchanged.
- The receiver of a call with an object only (`setObjectReceiverTypeInfo()`, inlined as
  `qore_get_object_receiver_type_info()` was) is tested in the branch of an object instantiated with type arguments.
- Inferred type arguments are scanned after the test for a generic variant (`setTypeParamInstantiation()`).
- The mark and the restoration of the caller's type parameter instantiation share one byte (`generic_frame`), which the
  destructor tests once, as it tested the restoration before; `markTypeUnsafe()` is out of line and cold.
- `examples/test/qore/classes/type-retirement-unsafe-frames.qtest` checks the count in each kind of frame.

The acquire loads of the pointers of a `QoreTypeSpec` are not moved before a test, merged into a conditional move or
removed by the compiler, as the plain loads before them were: a getter whose callers usually find another kind loads
only after its test, and `getComplexHash()` and `getComplexList()`, which hash and list types ask, load first and select
(the union is always wholly set); they still take an instruction or two more than the plain loads on some paths.  The
rows of the AST interpreter's and the JIT's assignments to local variables depended on the inlining of
`LocalVar::tryGetLValue()` and of `getLValue()` in the JIT runtime, which the compiler stopped doing when the unity
chunks that compile them grew: `tryGetLValue()` is always inlined, and the JIT runtime uses `getLValueInline()`;
`getLValue()` itself is left to the compiler, which calls it from the IR interpreter's `execute()` (forcing it inline
there raised the register pressure of that function).

Checked and safe (no type read through a derived type held across user code): foreach; the functional value types of
select, streaming and range; map, select and mapselect (every value is kept in the result); sort with a callback; the
list and hash pseudo-methods; `LValueHelper` (index expressions are evaluated before the lvalue is navigated); the fold
and retype loops (the element type is read again in each iteration, and the hash being built pins its hashdecl); the
type checks themselves; the casts; references (`lvalue_ref` reads its target type through its derived type each time);
implicit argument types (parse time only).

### Threads that read types without a Program context

The orphaning and the tombstone creation run with the thread's epoch published (`QoreTypeEpochEntryHelper`), also
when the thread is outside Qore code.  Code in a thread that has no `ThreadData` (a foreign thread that is not
registered) cannot publish an epoch: a module that type-checks values in such a thread must register it and enter a
Program.

The audit of the threads that run without a Program context (the threads of `q_start_thread()` and the foreign
threads have `ThreadData` and no Program):

| Thread | Type work | Handling |
|---|---|---|
| the JIT's background compile thread (`QoreJIT::bgCompileThreadLoop()`; a raw thread, no `ThreadData`) | lowers queued IR, whose types the enqueuing thread read (a specialization for `Box<Foo>` names `Foo`'s types) | each work item holds a `QoreTypeEpochHold` armed with the enqueuing thread's epoch, which the scan counts as a thread, until the item is compiled or cancelled |
| async I/O threads and callback workers (`AsyncIoControllerPriv.cpp`) | builtin hashdecls with user objects as members; builtin call references | the user classes are those of live objects, which reference them; no derived type that names a user declaration is read |
| ONNX async threads (`modules/ml`) | `hash<auto>` lists of user hashes | builtin types only |
| `ThreadPool` cancel code, the signal thread's exception handling, the release of thread resources | dereferences, exception printing | no type check of a derived type |
| AOT batch workers (`qcc`) | code generation from the parsed Program | the Program outlives them, and no Program is deleted meanwhile |

Debug builds assert that a runtime type check (`QoreTypeInfo::acceptInputInternImpl()`) of a derived type that names
a user declaration directly is made in a thread that publishes an epoch (`qore_type_check_epoch_assert()`); a
declaration's own type is not checked, as it is read from an owner that keeps the declaration.  Modules outside this
repository that check values in threads of their own (registered with `q_register_foreign_thread()`) must enter a
Program for it.  The builtin declarations that a binary module adds to a Program at run time are mortal as user
declarations are (qore#7540, see `design/declaration-lifetime-api.md`): the threads of such a module that check values
against types that name them must enter a Program as well.  Such a declaration that something keeps to the end of
the process is not retired at library cleanup: it is freed whole after the modules' `del` functions have run, as the
module classes of the static system namespace are (binary modules are never unloaded; retiring a class that is still in
use, with live objects or a Program that shares its static variables, would release what they use).

### Child processes created with fork()

The locks of the scheme (the registries of tombstones, epoch holds and generic caches, the debug registries of types
and declarations, and the lock of the debug count of entries into quiescent waits) are acquired before `fork()` by fork
handlers, and the epoch hold of a background JIT compile that a child loses with its thread is released in the child
(qore#7549); see "Type retirement" in `design/fork-handlers.md`.  A free or a retirement that another thread had begun
at `fork()` is not finished in the child: the declarations that it had taken off the retire list stay allocated there.

### Bounding and reporting the delay

A long native call, or a thread blocked in a wait inside generic code with type arguments, delays the frees; it never
makes them unsafe.  `dbg_type_retirement_info()` reports the pending, freeable and freed declarations and the
tombstones; `dbg_type_retirement_blockers()` names the threads that hold the newest retirement back.

### Measured

Release RSS growth per Program generation (`measure.q` of step (b) with a quiescent point, `usleep(1)`, after each
generation, as a server thread reaches when it waits; 5000 generations after 200; GCC 15.2):

|Program|1a (`92cf90db85`)|1b+1c|
|---|---|---|
|a plain class|0.00 KiB|0.00 KiB|
|a generic class and hashdecl, unused|1.38 KiB|1.37 KiB|
|generic values of its own classes|10.47 KiB|4.34 KiB|

Debug builds count no retired declaration left per generation (`dbg_type_retention_breakdown()`); what is left is
six retired derived types per generation of the last Program (two type parameter types, two complex list types, a
complex hash type, `Box<Foo>`), which stage 2 would free.  Without a quiescent point (a thread that never waits and
never leaves Qore code), nothing is freed before the thread does, as before.

Callgrind instructions per iteration (`rows.sh` plus `bench-generic.q`, `bench-guardprof.q` and `bench-pseudo.q`, the
minimum of 5 allocation layouts, GCC 15.2, Release; the fix built with `-g`, which does not change the code),
develop `f446244fba` and the head at paths of equal length:

|Row|ast develop|ast fix|ir develop|ir fix|jit develop|jit fix|
|---|---|---|---|---|---|---|
|fc|14025|14025 (+0)|2893|2894 (+1)|315|315 (+0)|
|sc|13944|13946 (+2)|8119|8120 (+1)|3387|3381 (-6)|
|m|16362|16363 (+1)|10259|10260 (+1)|4946|4937 (-9)|
|fs|16674|16675 (+1)|9389|9389 (+0)|4553|4548 (-5)|
|mp|24334|24335 (+1)|14813|14816 (+3)|2042|2042 (+0)|
|mm|63232|63245 (+13)|44659|44661 (+2)|23520|23488 (-32)|
|tc|14875|14875 (+0)|14228|14234 (+6)|2218|2216 (-2)|
|tl|14545|14552 (+7)|7184|7186 (+2)|3044|3046 (+2)|
|tl0|14194|14201 (+7)|6534|6537 (+3)|1856|1855 (-1)|
|th|16228|16235 (+7)|12899|12914 (+15)|8445|8454 (+9)|
|go|34651|34725 (+74)|33525|33679 (+154)|24694|24822 (+128)|
|hd|19115|19094 (-21)|13112|13110 (-2)|6114|6114 (+0)|
|gp|29967|29980 (+13)|31980|31988 (+8)|17096|17103 (+7)|
|pv|9650|9655 (+5)|7845|7867 (+22)|2906|2913 (+7)|
|pl|8955|8960 (+5)|3740|3740 (+0)|258|258 (+0)|
|pt|9308|9313 (+5)|6062|6070 (+8)|3229|3236 (+7)|

`go` (an object of a generic class with a class type argument) pays its unsafe frame; the other rows pay the
acquire loads of the `QoreTypeSpec` getters (an instruction or two on some paths) and the remaining shifts of the
compiler's inlining in the unity chunks (see above).

### Known limits and risks

- A declaration whose tombstone cannot be made is kept until library cleanup, as before: one nested deeper than
  `QORE_TOMBSTONE_MAX_DEPTH` (64) declarations and types (ex: a class at the top of a chain of 40 diamonds, which is 80
  classes deep), and the kinds listed above.  A fingerprint stops as soon as it fails, as the declarations on its path
  are not memoized: a walk that went on would follow every path of a chain of diamonds.
- A request for a tombstone that fails leaves the tombstones that it had made itself, unregistered, in memory until the
  process ends, as they can refer to each other: a later request does not find them, and library cleanup does not free
  them.
- A cache entry of a core generic hashdecl whose type argument is built on a concrete declaration of a generic hashdecl
  of a binary module (`Core<list<Mod<A>>>`) stays, while the entry of `Mod<A>` goes with the declaration `A`: only the
  concrete declarations that belong to no binary module are kept.  No module in `modules/` has a generic hashdecl.
- A frame counted as unsafe whose `CodeEvaluationHelper` constructor ends with a C++ exception (`std::bad_alloc`)
  after it was counted leaves the count raised: the thread's waits are not quiescent afterwards, which delays frees
  and never makes them unsafe.
- A declaration destroyed rather than retired (a class deleted with its class object, builtin declarations of an
  unloaded module) leaves the pointers that retired derived types have to it, as before.
- A type that a Program makes only of declarations copied into it (a declared `list<hash<ExceptionInfo>>`, for example)
  is immortal, as the copies do not make a type mortal: it is orphaned when the Program is deleted and is kept until
  library cleanup, as before stage 2, about one type for each such type and Program.  A type made of such a copy after
  the deletion is freed.
- The types of a Program that an embedder creates (type parameters, list types and the types of variables, for
  example) are kept until library cleanup, so their number grows with the number of such Programs.  So does the number
  of the type parameters of functions, and of the types built only on them, with any Program.  Retired declarations and
  tombstones do not grow with the number of Programs made from the same source, except declarations that cannot be
  tombstoned (see above and the next item).
- A generic method of a class in a nested namespace still has its signature when a generic hashdecl of an outer
  namespace that it names is retired: hashdecls of a namespace are released before the classes of the namespaces in it.
  If the type is kept until library cleanup, the hashdecl gets no tombstone and is kept until library cleanup, too.
- Out-of-tree modules that type-check values in threads of their own must enter a Program (debug builds assert it for
  derived types that name user declarations).
- The three stack-limit tests of `qore/threads` (`frame-check-stack`, `parse-stack-boundary`, `small-thread-stack`)
  overflow their deliberately small stacks under ThreadSanitizer's larger frames; there is no TSan report.

## Stage 2: what was built

### Mortal derived types

A derived type is **mortal** when it is built, directly or through the derived types it is made of, on a user
declaration (class, hashdecl, enum) of a Program that can be deleted before library cleanup (made with
`Program::constructor()`, not a module Program), or on a declaration that is already retired.  Its base set has all
the declarations that it names, itself or through mortal types, except the original ones of the system and of binary
modules, also those that do not make a type mortal themselves (see below): a mortal type is not orphaned from a
declaration, so each of them must be kept while it lives.  A declaration that it reaches only through an immortal type
is not among them: that type is orphaned from it itself.  The base set is computed when the type is made
(`qore_set_derived_type_base_owners()`), as the union of the base sets of its components and of the declarations that
the type itself names: it can have copies of the pointers of an immortal component, which has no base set (a union has
the specs of its members).  They are read in the new type, not in its components, as a retirement can orphan a
component meanwhile without the type lock.  The base sets of the mortal types that the new type names besides its
components belong to it, too: the value types of the members of a union are taken before the type lock is, and one of
them can be made on a declaration that another thread retires, while the member, which was made before, is immortal
and is orphaned from it before the union is made.  Every other derived type (`list<int>`, a type built on a builtin or
module declaration) is immortal as before, and costs only a predictable branch on its holders' paths.

- A mortal type is linked into a derived list of each of its bases (one link per base, allocated with the type, so
  linking never fails half way) and gets a nonzero identity serial from the never-reused counter, so the (address,
  serial) keys of the caches never match a type made at a reused address.
- A class's or hashdecl's own type parameter types are mortal with the declaration as their only base; the type
  parameter types of a signature stay immortal.
- A type built on a type whose base set is not known (an AOT placeholder whose resolved type is not known yet) or on
  a type that was mortal and was made immortal is immortal, and so are the mortal types it is built on.
- Declarations copied into a Program while it is constructed (the root namespace copy of a child Program) are not
  read as deletable: the Program's state that says so is not set yet (`QoreTypeOwnerProgramCopyScope`).  A type built on
  such copies only is immortal and is orphaned from them when they are retired; a mortal type that is also built on one
  has it in its base set.
- A type can be made of the types of a retired declaration that another type keeps (by the inference of a type
  argument from a value that outlives its Program, for example).  The retirement does not orphan it, so it keeps the
  declaration: it is mortal, linked and retired from its creation, also if the declaration does not make a type mortal
  otherwise.  If it is immortal because of another component, it is linked all the same, to the declarations that it
  names, and a scan hands it to the stage 1 orphaning, as a type that was made immortal later.
- An immortal type that is not linked is found in the caches by its components when a declaration that it names is
  retired.  A derived component can have left the caches before that, so what such a type names is also recorded in
  `retired_derived_naming` when it is made.

### References

A mortal type has a count of the holders that outlive their Program, in shards, and an immortal flag.

- A shard has two counters, of the references taken and released in it, which are only incremented and cannot wrap:
  the count is the difference of their sums over the shards, and a scan that finds every counter unchanged knows that
  the count did not change, also if it went to zero and back.
- A thread takes and releases its references in its own shard (assigned round robin when it first counts, 8 shards),
  so threads that make and free containers of the same type do not write the same cache line: a reference is one
  atomic increment, as with a single word.  A reference taken in one thread can be released in another one.
- The shards are in an arena of 32 KiB chunks: row i of a chunk holds shard i of 256 types, so a type takes 128 bytes
  and the shards of different threads are in different cache lines.  A type takes its entry under the type lock when
  it is made mortal and returns it when it is freed; a type freed at library cleanup does not, and the chunks are kept
  until the process exits.

- Holders: the type of a typed list, hash, object or reference, typedefs, variables, constants and the other
  `QoreTypeRefSlot` holders; `QoreTypeRefSet` holders: the types that a Program's parse made (released when the Program
  is deleted), the types that a declaration's member initializers were parsed with, the types of a signature
  (`AbstractFunctionSignature::type_refs`, released when its declaration is retired, so that a closure that outlives
  its Program keeps them) and the types that a JIT code unit embeds (released when the unit is freed).
- Members and the other parts of a declaration hold their types without a count: they are freed with the declarations
  of the same group, before the types.
- A signature counts its derived types, but not the declarations that its types are built on.  The signature of a
  function or a closure that a call reference keeps after the deletion of its Program is therefore read through
  `QoreSignatureTypeAccess`: the first request for its typed callable type holds the Program
  (`qore_program_private::tryHoldForSignature()`), and the signature keeps the type made, so that a later request takes
  no hold.  If the Program was deleted before the type was made, the type is `code`, and the callable is not accepted
  for a `code<...>` type.  No hold is taken if no type of the signature is built on a mortal declaration
  (`AbstractFunctionSignature::namesMortalDecls()`, decided when the types are set), or for a method, whose class
  keeps the declarations that it names, with those of the default types and bounds of the method's type parameters
  (`qore_class_private::forEachTypeOwnerType()`).
  - The hold covers only the lookup, as the comparison of two types can initialize classes.  The comparison uses the
    typed callable type.  Where the types of the signature itself are needed (the inference of type arguments, the
    choice between overloaded variants, a signature without a typed callable type), the declarations are referenced
    with the hold (`QoreTypeDeclRefs::addMortalParts()`) and released after the comparison.  The release takes the hold
    again, so that it only decrements the counts, as the Program keeps its declarations.  If the deletion of the
    Program has started meanwhile, the release could free declarations, and the caller of the type check can hold
    locks: the references are handed over then (`QoreTypeDeclRefs::defer()`) and released where a thread has left
    Qore code (`qore_type_retirement_exit_scan()`) or by the library cleanup.
  - The hold takes the Program's lock: the type of a callable must not be requested with a Program's lock held.  A
    debug build checks this in the sections marked with `QoreDbgProgramPlockGuard`.
- A type made immortal keeps the mortal types that it is built on, those that it names besides them (the value types of
  the optional members of a union, for example) and the types that it caches for lock-free reads (its
  or-nothing list type and its reference type); a type cached later in an immortal type is made immortal when it is
  stored, under the type lock (`qore_make_derived_type_immortal()`, `qore_set_or_nothing_list_type_cache()`).
- The release of a reference reads the type before the count is decremented: once it is 0, another thread can free the
  type, and the releasing thread may have no published epoch (thread-local cleanup, a foreign thread).

### Freeing a group

A retired declaration with derived types and its derived list form a group.  The scans of retired declarations free a
group in two phases, normally in different scans (`qore_free_derived_type_groups()`); the scans run where a thread
leaves Qore code at its outermost exit and where it leaves a quiescent wait (socket I/O, `Queue::get()`, ...), so
long-lived threads that wait free the groups as well:

1. A scan takes a snapshot of each group that became ready (retired, released by everything but its derived types)
   and whose types have no count: the link generation of the declaration and the counters of the shards of its
   types.  A release of a reference to a retired type makes the next scan examine the groups again.  The
   snapshots are made in locals under the type lock; then, with nothing left to allocate, the scan bumps the method
   dispatch and free epochs once in the group's lifetime (only after that is the group marked as bumped, so an
   allocation failure leaves the bump to a later scan), then the retire epoch, which the snapshot records, and keeps
   the snapshot with the declaration (`QoreTypeOwner::type_owner_derived_snap`).  An immortal type found in a group is
   handed to the stage 1 orphaning: it is unlinked from its bases and recorded as a retired derived type (once), and
   kept until library cleanup.
2. A scan in which every thread in Qore code has published the snapshot's epoch or a later one (the same scan when no
   thread is in Qore code) frees the group if its snapshot is unchanged.  Scans run in several threads at once: a
   scan reads the retire epoch before it reads the epochs of the threads, and frees only the snapshots whose epoch is
   at or below it, as a snapshot that another scan took later can be newer than a thread that entered Qore code after
   the epochs were read.  An unchanged snapshot is freed: its types are removed from every cache and
   unlinked, the declarations are freed first, and then each type once (a type built on two declarations is in both
   groups).  A group whose snapshot changed, or whose snapshot is older than `QORE_DERIVED_GROUP_MAX_WINDOW` (the
   counters cannot wrap in any case), gets a new snapshot from a later scan.

A thread that runs Qore code all the time and never waits holds back the free of the groups retired since it last
entered or waited.

A C++ embedder that deletes its `QoreProgram` objects directly, without `Program::constructor()`, makes no mortal types:
its derived types are kept until library cleanup as before.

A lookup that returns a retired mortal type from a cache marks its group as touched, so a free decided before the
lookup restarts.  A type made on a retired base is retired from its creation.

### Debug hooks

`dbg_type_retirement_info()` reports the freed and live mortal derived types besides the stage 1 counts;
`dbg_type_retirement_free()` frees what can be freed with the calling thread quiescent;
`dbg_type_retention_breakdown()` counts the kept items by kind; `dbg_make_type_immortal()` makes the type of a value
immortal (and the mortal types it is built on), for the tests of the stage 1 paths that stage 2 bypasses for mortal
types.  Debug builds only: `dbg_type_mortality()` reports the mortality of a type, of the types it is built on and of
the types it caches; `dbg_type_retirement_fail_alloc()` makes a snapshot fail with an allocation error;
`dbg_hold_derived_deref()`, `dbg_wait_derived_deref_held()` and `dbg_release_derived_deref()` hold a thread without
an epoch after it released a reference to a retired type (`dbg_hold_derived_deref_in_code()` holds it in Qore code
with its epoch), and `dbg_type_retirement_info()` then also reports the reads of the type after it was freed
(`reads after free`); `dbg_hold_type_scan()`, `dbg_wait_type_scan_held()` and `dbg_release_type_scan()` hold a scan
after it read the epochs of the threads, for the tests of concurrent scans.

### Measured

Debug build RSS growth per Program generation of a Program with a generic class, a generic hashdecl, a class whose
members and methods name itself and their values (`examples/test/qore/classes/mortal-derived-types.qtest` covers the
same cases with the debug counters):

|Head|growth per generation|kept derived types per generation|
|---|---|---|
|before mortal type parameter types|0.77 KiB|one type parameter type per generic declaration|
|stage 2|0.02 KiB (noise)|none|

Contention of the reference counts (`mtbench.q`: each thread makes and releases values of the same mortal derived
type in a loop; Release, GCC 15.2, 5 interleaved rounds on a 16-core host under load, nanoseconds per iteration and
thread):

|Head|1 thread|8 threads|
|---|---|---|
|before stage 2|651|1643|
|8 shards per type (`QORE_TYPE_REF_SHARDS`)|638|1620|

Callgrind instructions per iteration of the sharded counts (`rows.sh`, the minimum of 5 allocation layouts), against
the head before stage 2, which has no counting at all (not against the shared count word of the first stage 2 head):
the standard rows are at most +167 (`mmse` in ast; `mi` and `ms` +132 in ir), most of them within 20; the rows of
`bench-mortal.q`, which make and release values of mortal derived types, are at most +397 (`ml`: ast +397, ir +147,
jit +209); the rows of `bench-gen.q` are at most +55 (`gh` in ir).

Releases of a retired type (its Program deleted) cost no more than those of a live one.  In a bench where every thread
copies one shared list of a retired `list<Foo>`, 8 threads were about 10% slower than the head before stage 2, but
`perf c2c` attributes 98% of the cross-core cache line transfers to the reference count of the shared list itself,
which every copy takes and releases, and none to a type, its counters or `qore_type_retirement_pending`; the scan
(`qore_type_retirement_free()`) does not run in the loop, which neither waits nor leaves Qore code, and
`qore_deref_derived_type()` takes 0.3% of the cycles.  The contention on the shared list depends on the timing of the
loop, which is shorter with the sharded counts (762 against 815 ns per iteration with 1 thread).  With a list of the
retired type per thread, so that only the type is shared, 8 threads take 1863 ns per iteration against 1950 ns before
stage 2 (5 interleaved rounds on a loaded host), and `perf c2c` finds no shared line of the type.

## Costs (estimates, to be measured)

- **Stage 1:**
  - outermost entry and exit: one load and one store (release) each;
  - type checks: acquire loads of the spec pointers, which compile to plain loads on x86-64 (`ldar` on AArch64);
  - quiescent waits: one store each.
  - Expected: tl, tl0, th, go and hd within noise (±0.1%); fc, sc, m, fs, mp and mm unchanged; a small one-off cost
    per Program deletion (a scan of the thread list).
- **Stage 2:** an atomic increment and decrement per value of a mortal derived type.  The baseline rows use builtin
  element types, so they should only show the flag branch.  A new row with containers of a user class type
  (`list<Foo>`) would show the counting cost; I estimate it at 20-40 cycles per typed container created and
  destroyed.

## Proposed order

1. **Stage 1a.** Pending list, global epoch, `type_epoch` publishing at outermost entry and exit, the counters and
   the debug hooks.  Nothing is freed yet, and the pending items are freed at cleanup as today.  The test checks the
   counters and that a scan finds a blocked thread.
2. **Stage 1b.** Orphaning of every derived-type pointer to a declaration (atomics, tombstones) and freeing
   declarations after the grace period.  The #6419 test gets its expected-zero assertion for the declarations.
   valgrind and TSan run on the retirement tests and the generic suites in every mode.
3. **Stage 1c.** Quiescent waits at the builtin-level blocking calls, each reviewed against the inventory.
4. **Measure** what is left per generation (only derived type shells), and decide whether stage 2 is worth its
   complexity.
