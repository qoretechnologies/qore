# AOT Constant Value References

## Status

Implemented. This document records how a value node that appears inside more
than one constant is serialized into an AOT object, the rule that keeps the
resulting references acyclic, and when lowered code may name a constant instead
of rebuilding its value.

Relevant code:

- `lib/QoreIRLowering.cpp` — `QoreIRLowering::lowerConstant()` and
  `constantContainerLoadsByReference()` (whether lowered code names a constant
  or rebuilds its value)
- `lib/QoreIRAnalysis.cpp` — `qore_ir_load_read_only_constant_containers()`
  (a small rebuilt constant that is only read is loaded instead)
- `lib/QoreAOTBinary.cpp` — `aot_add_constant_value_reverse_mappings_impl()`
  (which constant a node is recorded under),
  `QoreAOTBinaryWriter::writeValue()` (`VT_CONST_REF` emission),
  `qore_aot_resolve_constant_path_value()` and `RuntimeConstantPathRefNode`
  (the load side)
- `include/qore/intern/ConstantList.h` — `ConstantEntry::getInitSeq()` and
  `~ConstantEntryInitHelper()` (the rule and where the sequence is stamped)
- `lib/ConstantList.cpp` — `ConstantEntry::getReferencedValue()` and
  `qore_constant_deep_resolve_in_flight()` (the load-side cycle guard)
- `examples/test/ir/AOTAliasedConstantPathOwnership.qtest`,
  `examples/test/ir/IRConstantContainerMaterialization.qtest`,
  `examples/test/ir/AOTPendingConstantRecovery.qtest` — the tests

## Why constants reference each other at all

The parser folds a constant used inside another constant's initializer into
that initializer's value, so both constants end up holding the *same* node:

```qore
const InterfaceSystemOptions = {"stack-size": {"type": "byte-size"}};
const OptionInfo = {"system": InterfaceSystemOptions};
```

Some of those shared nodes cannot be written as values at all — an object or a
closure inside a folded hash literal has no serialized form. The writer
therefore keeps a program-wide reverse map from node pointer to the constant
path the node can be recovered from, and emits a `VT_CONST_REF` naming that
path instead of a value. The load side resolves the path back to the live node,
so the sharing survives the round trip as well.

A path is either a plain constant FQN or an *encoded* path: an FQN plus a chain
of subscripts, `H<len>:<key>` for a hash key and `L<index>:` for a list index.
The number of subscripts is the path's **depth**; a plain FQN has depth 0.

## The rule

**A node is recorded under the constant with the lowest initialization sequence
that reaches it** (`ConstantEntry::getInitSeq()`, stamped when the entry's value
is finished — see `~ConstantEntryInitHelper()`).

Initializing a constant resolves its initializer, which initializes every
constant that initializer reads, so completion order is a topological order of
the "holds another constant's value" relation: the constant that *defines* a
shared value is always finished before every constant aliasing or containing it.
Two properties follow, and the rule is the only one tried so far that gives
both.

**Acyclic.** The sequence is a single total order over constants, so every node
a given pair shares is won by the same one of them; references between any two
constants run one way only.

**Resolvable across compilation units.** A reference always names a constant
declared before the one holding it, which is a constant that any unit able to
see the holder has already loaded. This is the property no ranking of *paths*
can express, because a path's shape says nothing about which source unit is
upstream — see below.

It has to be *completion* order and not declaration order. Constant initializers
are resolved lazily, so an entry is created when its declaration is parsed —
which can be long before the constant its initializer reads exists. One application
declares

```qore
class MapperFieldCodeTypeHelper {
    const JavaTypeMap = OMQ::MapperProgram::JavaTypeMap;   // Classes/…, source 160
}
```

115 sources ahead of the library source that declares `MapperProgram::JavaTypeMap`
(source 275) in the same batch, so by creation order the alias comes first and
takes the value — the very failure this rule exists to prevent. Completion order
cannot be fooled that way: the alias cannot finish until the definer has.

Constants a compile inherits from its preload are stamped as they load, which
need not match how they were originally initialized. Ownership discovery must
walk their **stored** value graphs, without evaluating the references inside
them. A reference already names another constant's value; its target's nodes
must not become ownership candidates under the preloaded holder's sequence.

### Preloaded aliases during recompilation

The partial-build evaluation in [#5542](https://github.com/qoretechnologies/qore/issues/5542)
exposed a sequence that a single whole-group compilation does not exercise:

1. Compile a base constant and derived constants that merge and embed its value.
2. Recompile the base while the older derived objects are in the preload closure.
3. Recompile a derived source against the new base object.

The old derived constant can contain a deferred reference into the base source
being parsed. Reading its fully materialized value after the base initializes
reaches the new base's nodes, but the derived constant still has its earlier
preload initialization sequence. Building the reverse map from that materialized
view therefore gives the derived constant ownership of the base's value. The base
object then references its own consumer. On the third compile, the reference can
be unresolved or cyclic; the application build failed while serializing
`ObjectOptionsRestClassV7::InterfaceSystemOptions["stack-size"]`.

`ConstantEntry::getAOTOwnershipValue()` returns an owned reference to the stored
graph under the entry's value lock. All AOT reverse-map builders use this accessor.
They retain ordinary initialization-order ranking for nodes actually present in
that graph and do not claim the targets of deferred references. This also avoids
indexing temporary container copies created by deep materialization. Ordinary
constant reads and serialization of constant values still materialize references
through `getReferencedValue()`.

`AOTAliasedConstantPathOwnership.qtest` covers the three-step sequence for both
class and namespace constants, then links and executes the resulting objects to
check the original and merged values.

### What the rule requires of the build

The rule makes a reference resolvable *in principle*: it always names a constant
declared upstream of the one holding it. Whether it resolves *in practice* is the
build's half of the contract, and it is a real obligation rather than a
consequence:

> **Every preloaded object's constant owner must be preloaded with it.**

An alias serializes its value as a `VT_CONST_REF` naming the owner's constant,
not as a copy, so a consumer that preloads the alias and not the owner has
nothing to resolve it against and the whole compile stops. For example, with simplified class names:

```
error: sibling .qo cross-resolution failed: AOT cannot deserialize value for
  class constant 'TypeInfoRestClass::DataTypeInfo': cannot resolve
  const_ref 'DataTypeCatalogue::Info' in the current program
```

`qore_aot_resolve_constant_path_value()` can defer a constant it can *see* but
whose value is not ready yet; it cannot defer one the program does not declare at
all, so this is fatal rather than deferred.

Two things carry the obligation, and an incremental build failed because
neither did:

1. **The fold must be recorded as a dependency.** A folded constant leaves no
   trace in the emitted object, so it is recorded at resolution time
   (`ConstantList::find()` → `qore_aot_note_referenced_decl()`) and narrowed to
   the provider's declaration contract. A batch attributes that record to the
   *consumer*, which it takes from the referring expression's own location — so
   every constant lookup that can record one has to be handed that location.
   `Owner::CONST` reaches the lookup through the scoped resolvers, and those did
   not pass it down; a batch resolves constant initializers at parse commit,
   after every source has been parsed, so there was no other consumer to fall
   back on and the dependency was dropped entirely. An unscoped `CONST` was
   unaffected: its resolver has always passed the location.
2. **The preload closure must follow that dependency.** It is deliberately a
   content dependency and not an ordering edge — see
   `design/qcc-incremental-scc-scheduler.md`, where promoting it collapsed an
   875-source group from 820 components to 435 — so a closure over required edges
   alone does not reach the owner. `componentPreloadOutputs()` in
   `tools/qore-qo-source-order` closes over both kinds for every caller: the
   standalone compile, the subset parse and the compile plan alike.

**An enum member is a folded constant too**
([#5460](https://github.com/qoretechnologies/qore/issues/5460)). `Enum::Member` is
resolved through the same `ConstantList::find()` hook, so it is recorded the same way —
provided the member constant carries the enum's source location. It did not, in either
compile mode:

- A parsed enum registered its members with `ConstantList::add()`, which stamps
  `<builtin>`, and `qore_aot_note_referenced_decl()` skips synthetic locations. A batch
  folding a member recorded nothing.
- A preloaded `.qo` shell registered no members at all. The writer skips member
  constants — they are builtin entries — and the enum's member namespace was restored
  empty, so a standalone compile found the namespace, found no member, and deferred the
  reference to run time as `auto`. Nothing was folded and nothing was recorded, and the
  same source published a different declaration than it did in a group parse, where the
  member folds with its declared type.

What kept consumers correct was only the source-symbol summary edge for the enum's
name, which needs that name to resolve to one provider: two sources declaring
same-named enums in different namespaces had no dependency of any kind.

Every path that makes members addressable now goes through
`qore_ns_private::addEnumMemberConstants()`, which gives each member the location of
its enum's declaration: the parser's, a module merge's (the copied declaration keeps
it) and a deserialized shell's (`deserializeEnums()` stamps the blob's source, as it
does for the blob's classes and constants, and restores the member namespace exactly
as the parser makes it). A system enum's declaration location is `<builtin>`, so its
members stay builtin.

Folding members in standalone compiles exposed a code-generation defect that group
parses had always had: AOT lowers `ConstEnum` to a load from the function's own
expression-slot table (the member is resolved by name when the object is loaded), but
the fast-entry analysis listed it as context-independent, and a context-independent
callee runs on its *caller's* context. A static method returning one enum member read
whatever its caller kept in that slot — another member, or an unrelated expression
(`expects type 'enum<Color>', but got type 'static method call'`). `ConstEnum` no
longer qualifies a function for a context-independent entry.

Coverage: `AOTIncrementalDeps.qtest` (the batch records the fold; standalone and batch
enum folds, the narrowed edge, same-named enums, and mode-independent declarations),
`AOTSmoke.qc` (`AOTSmoke-*.qtest`) (enum members returned through fast entries),
`AOTSccIncrementalDriver.qc` (`AOTSccIncrementalDriver-*.qtest`) (the closure reaches the provider) and
`CMakeBuildHelpersPreload.qc` (`CMakeBuildHelpersPreload-*.qtest`) (the whole path, through a real incremental
build).

Nothing breaks a cycle at load time, and both of its outcomes are build-stopping:

|!Cycle reached with|!Failure
|the other constant still a pending shell|the value deserializes to a deferred `RuntimeConstantPathRefNode` instead of a value. A later compilation unit that folds that constant into a new one hands the writer a node it has no case for: `AOT cannot serialize class constant '…' without data loss`
|the other constant already holding a value|`ConstantEntry::getReferencedValue()` and `RuntimeConstantPathRefNode::evalImpl()` call each other with no base case, and `qcc` dies of a stack overflow with no diagnostic at all

### Why ranking the candidate paths does not work

Every ranking of the *paths* is a per-node decision, and a cycle needs only two
nodes ranked in opposite directions. Three failed rules, in order:

- **encoded-string length.** A container constant with a short enough name
  encodes shorter *despite* the extra subscript:
  `ObjectOptionsRestClass::OptionInfo["system"]["stack-size"]` encodes 3 bytes
  shorter than `ObjectOptionsRestClass::InterfaceSystemOptions["stack-size"]`,
  so the container won its own holder's interior. That was the reported
  build failure.
- **path depth.** Containment shifts every node of the held constant down by the
  same amount, so preferring the shallowest path does make the owner win —
  *unless* the two constants are related in more than one way at once. A
  constant that both merges and embeds the same target shares that target's
  interior nodes at **equal** depth (a merge shifts nothing) and its root node
  one level down, so depth hands the interiors to the tie-break and the root to
  the owner. Each constant then wins one, and they reference each other. That
  shape crashed `qcc` outright.

- **claim order.** Keeping the node under whichever constant the traversal
  *reached* first is not a ranking of paths, so it has neither failure above. But
  the traversal walks namespaces and classes in tree order, which has no relation
  to which source unit is upstream. `MapperFieldCodeTypeHelper` sorts before
  `MapperProgram`, so the alias

  ```qore
  const JavaTypeMap = OMQ::MapperProgram::JavaTypeMap;
  ```

  claimed the value its own definer declares, and `MapperProgram`'s object was
  written referencing a constant declared in a unit that *depends* on it. A
  consumer is preloaded with a unit's predecessors, and the alias is not one, so
  nothing could resolve that reference: the incremental build stopped with
  `sibling .qo cross-resolution failed: … cannot resolve const_ref`.

Initialization order keeps claim order's freedom from path-shape cycles and adds
the direction claim order had no way to see.

### Objects need no exception

An object can never be written by value, so a constant holding one has nothing to
fall back on if the recorded path names the constant currently being written —
the writer refuses a self-reference, and serialization fails. Objects therefore
have to be recorded under the constant that *declares* the object, not under one
that merely stores it: `SoftTypeMap` in `DataProvider` holds the object the
`SoftIntType` constant declares.

Initialization order gives that for free — `SoftIntType` is finished before the
map that stores it can be — so objects follow the same rule as every other node
and need no exception. Under claim order they did need one, because tree order reaches
`SoftTypeMap` first, and the best-path fallback that provided it was itself able
to form a cycle in principle.

## Naming a constant from lowered code

The reverse map answers a second question as well: whether *lowered code* may
name a constant instead of rebuilding its value.

`QoreIRLowering::lowerConstant()` reaches a container constant through
`claimConstant()` whenever a folded hash or list value appears in an expression —
which is how a constant read looks after the parser substitutes the constant's
value node into the reading expression. Lowering it entry by entry into a
`MakeHash`/`MakeList` plants an O(entries) reconstruction at **every** read;
emitting a single `LoadConstant` materializes it once. Reading a 300-entry
constant hash cost 86us rebuilt against 1.8us under the AST interpreter, which
evaluates the value node to a reference to itself.

Runtime tiers hold the value in the instruction, so any concrete container
qualifies. An AOT image cannot embed the value: it recovers the constant through
a recorded path, so the node must be in the reverse map for the reference to be
recoverable at all — which is the same condition
`QoreIRLowering::lowerContainerLiteral()` already applies to a nested container.

### A constant its own initializer computes must still be rebuilt

The parser folds a hash or list literal to a value node, and evaluating that node
returns a reference to it, so the literal a helper returns **is** the value node
of the constant it initializes:

```qore
hash<auto> sub makeBase() { return {"driver": {"oracle": {"native_type": "date"}}}; }
public const Base = makeBase();
```

Both are the same pointer, and the reverse map names it `Base`. Naming it while
lowering `makeBase()` would make that helper read the very constant it computes;
`Base`'s generated `__const_init` then reads it while still pending and raises
`AOT-PENDING-CONSTANT`. The lowering invented a self-reference the source does
not have — `makeBase()` does not read `Base` — so making the recovery re-entrant
would be papering over it in the wrong place.

Nothing at the node distinguishes the two roles, so the rule is by constant, not
by node: **a constant whose value a deferred initializer produces is never named
from lowered code.** `AOTConstantReversePath::deferred_init` carries that from
where the map is built (`ConstantEntry::hasInitExpr()`) to
`QoreIRLowering::constantContainerLoadsByReference()`. A constant serialized by
value has no initializer to re-enter and is always safe to name; it also cannot
be the shape above, because a value that needed computing would have an
initializer.

Two narrower conditions were tried first and both admit `Base`:

|!Condition|!Why it fails
|the node is in the reverse map|`Base` is in it — that is how the false reference is emitted at all
|... and its path is top level, carrying no subscript chain|`Base` is top level too

The remaining ways to tell the roles apart are the initializer call graph — is
this function reachable from a `__const_init`? — and serializing the payload
inline, by value, at each reference. Neither is needed: excluding every
initializer-computed constant costs only the rebuild those constants already do,
and inlining would both duplicate the payload per reference and freeze a
load-time value at `qcc` time.

### The size bound

`qore_ir_max_rebuilt_constant_entries` (8) keeps the native `MakeHash`/`MakeList`
form for small aggregates in both modes. The fixed-aggregate scalar-replacement
pass consumes that form and can delete the container outright, which beats
materializing it once; it only ever applies to a handful of members, while
rebuilding costs O(entries) at every read. Loading *every* concrete container by
reference regressed ten IR tests that use 1-3 entry aggregates.

The scalar replacement cannot remove a container read through a run-time key or
index, though — `HttpCharsetLabels{enc}` in `http_get_charset_label()`
([#5977](https://github.com/qoretechnologies/qore/issues/5977)) — so such a read
rebuilt the constant, keys included, at every call: 10k instructions a call on the
HttpServer response path. `lowerConstant()` therefore records the constant on the
`MakeHash`/`MakeList` it rebuilds (`QoreIRRebuiltConstant`) whenever the container
could be loaded by reference — the same `constantContainerLoadsByReference()` and
full-concreteness conditions as above — and `qore_ir_optimize()` replaces the
instruction with a `LoadConstant` of it, right after the scalar replacement, when
the scalar replacement left it in place and every use only reads one element of it
(`HashDerefDynamic`, `ListIndexDynamic`, `HashKeyAccess`, `ListIndexAccess`).  The
operand definitions that only the replaced instruction used are removed with it, so
the entries are not built either.

Any other use keeps the rebuild: a store, a call argument, a return or a mutation
may rely on the container being a fresh one of its own, which the later in-place
mutation passes assume of a `MakeHash`/`MakeList`.  So does an instruction with an
exception target (a typed container whose entries must be checked), as its exception
edge is part of the CFG.  `QORE_DISABLE_IR_CONSTANT_CONTAINER_LOAD` turns the
replacement off, and `QORE_IR_OPT_STATS` reports it as `constant-loads`.

The other half of the #5977 cost was the call's value, not the call: `HttpServer` calls
`http_get_charset_label()` of `HttpServerUtil` namespace-qualified, which parses as a
static method call that replaces itself with a function call and parse-initializes it
itself.  `ParseNode::parseInit()` records the analysis only on the node it was called
on, so the replacement kept none, and code generation saw no type for the returned
string: a pseudo-method call on it was compiled to the dynamic dispatch.  Such a
replacement is initialized with `FunctionCallNode::parseInitReplacementCall()`, which
records it, and so is a call of a method of the class without a receiver, which a
`FunctionCallNode` replaces with a `SelfFunctionCallNode`
(`examples/test/ir/AOTCrossModuleCallReturnType.qtest`).  The cost of the
cross-module call itself was [#6035](https://github.com/qoretechnologies/qore/issues/6035):
such a call now calls the callee's native fast entry (see "Native Calls Between
Modules" in [`aot-object-files-and-module-artifacts.md`](aot-object-files-and-module-artifacts.md)).

## The load-side guard

`ConstantEntry::getReferencedValue()` records the entry it is materializing in a
per-thread in-flight stack (`qore_constant_deep_resolve_in_flight()`), and
`RuntimeConstantPathRefNode::resolvePath()` refuses to resolve a reference back
into an entry already on it, raising `RECURSIVE-CONSTANT-REFERENCE` instead. The
state is per-thread because a cycle is always contained in one thread's call
stack, which also keeps concurrent reads of the same constant race-free.

This mirrors the `rt_in_init` guard that `RuntimeConstantRefNode::evalImpl()`
already applies to runtime constant-value cycles. It is a backstop, not the fix:
a cycle should never be written in the first place, and reaching this means the
artifact is defective. It exists so that a defect of this family is a reported
error naming both ends rather than a stack overflow with no diagnostic.

## Builtin constants whose value depends on the running library

Most builtin constants describe the library build, so the compiler's value is
the value everywhere the code runs.  `Qore::Option::HAVE_SIGNAL_HANDLING` does
not: it is `False` when the library is initialized with
`QLO_DISABLE_SIGNAL_HANDLING` (`qore -b`).  The parser replaces a reference to a
constant with its value (`ConstantEntry::get()`, `ConstantList::find()`), and a
`bool` has no node the reverse map could name, so qcc froze its own value into
every object: a compiled module loaded into `qore -b` read `True`, and qcc could
not run without the signal handling thread without compiling `False` into every
program.

Such a constant is declared in qpp with
`qore_runtime(<value>, <parse define value in compiled code>)`, which registers it
with `qore_ns_add_runtime_constant()`:

- `ConstantEntry::setRuntimeDependent()` gives the entry its fully-qualified path
  and a shared `RuntimeConstantRefNode` naming it; each copy of the entry (every
  Program) gets its own node.
- `ConstantEntry::getParseValue()` returns that node instead of the value, so a
  parse-time reference, `!X`, a user constant initialized from it, and a
  parameter default all keep a reference; the user constant becomes a delayed
  constant with a `__const_init` function.
- `QoreIRLowering` never folds a runtime-dependent entry to a literal, and
  `qore_aot_resolve_runtime_constant_path_impl()` returns its path before
  consulting the reverse map, so every writer emits a by-name reference that the
  loading process resolves to its own entry.
- The value itself is unchanged, so evaluation, reflection, and the interpreter's
  parse defines read it as before.

Parse defines (`%ifdef HAVE_SIGNAL_HANDLING`) are decided when code is parsed,
which for compiled code is in the compiler, where the library the code will run
with is unknown.  qcc calls `qore_aot_set_compiler_process()` before
`qore_init()`, and `ConstantEntry::getParseDefineValue()` then gives a
runtime-dependent constant's define the value registered for compiled code — for
`HAVE_SIGNAL_HANDLING`, whether the library supports signal handling — so qcc
initializes the library without signal handling and still compiles the same code.

Test: `examples/test/ir/AOTRuntimeDependentConstant.qtest`.

## Why the failure needs more than one compilation unit

The writer never emits a reference into the constant it is currently writing
(`aot_constant_path_belongs_to_fqn()` against `current_const_path`), so a
single-unit compile folds the shared node in by value and looks correct. The
inverted reference is only written when the two constants are serialized as
peers, and it is only *read* when a separate unit compiled against that object
folds the constant into a new one — the incremental `qcc -c -L <preload>` model.
Tests for this shape must therefore compile two objects, not one.

## Reporting

`QoreAOTBinaryWriter::writeValue()` records the position and type of the
innermost value it could not write (`current_value_path`,
`value_failure_detail`), and the constant writers append it to the error. A hash
of plain strings and a hash holding a deferred reference are otherwise
indistinguishable in the message, which is most of the diagnostic work when this
does go wrong.

## Hashdecl defaults and constant registration

A hashdecl default can refer to a constant from the same module or another object
in a batch. Reading that default while creating the hashdecl shell is too early:
the `ConstantEntry` does not exist yet. QLS exposed this with
`FileScanOptions.excludeDirs = DefaultExcludeDirs`; its compiled module failed to
load and the module loader fell back to source.

The loader now retains each hashdecl default as a serialized payload. After all
declaration shells exist, it registers every class and namespace constant name
across the batch, then resolves types and hashdecl defaults, and finally resolves
constant types and values. Constant types must wait for hashdecl members: resolving
a parameterized hashdecl too early can cache an instance with missing defaults.
Both the normal load and source-parse preload paths use these barriers.

Defaults retain lazy references to the registered entries. Literal lists and
hashes containing those references are marked as expressions and evaluate their
children when the default is used. They must not expose runtime constant-reference
nodes as ordinary container values. Once a hashdecl takes ownership of a default,
the pending record is cleared so a later failure or cancellation cannot free the
expression twice.

The binary stores the lists and hashes of a constant default with the types that they
have themselves; a literal does not have the declared type of the member.
`convertConstantInitialValuesPhase()` gives them their declared types once the
members of all hashdecls of the batch are complete, so that code parsed later finds,
for example, a `hash<string, hash<MapperRuntimeKeyInfo>>`. A
default stays as it is written if the conversion would run an initializer (a hash in
it has no value for a member whose initializer is an expression), as the source runs
such initializers for each new hash: `typed_hash_decl_private::initMembersImpl()`
converts the default then. A default whose conversion fails stays as it is written,
too, and the first new hash of the hashdecl raises the error. Only missing memory
during the conversion is an error of the load, as for the values of constants.

The constant list or hash of a static class variable is converted in the same phase.
If its conversion would run an initializer
(`qore_aot_get_conversion_need()`), the compiler makes an init function for the
variable, as for a value that is an expression, and the loader keeps the value as the
variable's initializer until the function, or an earlier access, evaluates it once.
An initializer that is only a constant has been folded when the compiler looks at the
value, while the loader keeps a reference to the constant: such a variable has no init
function, and its first access converts the value.  A read through reflection
or by the serialization of the class can be that first access, too
(`QoreVarInfo::initForRead()`); both raise an exception of the conversion.

The parents of the hashdecls of all sessions are set before their types are resolved
(`resolveHashdeclParents()`), those with type arguments (`inherits Base<int>`) with the
members (`QoreAOTHashDeclLoad`), so the phase finds all members of the hashdecls of the
binaries, in whatever order they were read. A hashdecl of the source that is compiled
against the binaries, which can be the parent of one of theirs, is committed after the
phase, and its members are not all known before. A value that needs such a hashdecl
waits for `convertPendingConstantInitialValuesPhase()`, which runs when all sessions
have finished `finalizePostIndex()`.

`AOTHashdeclConstantDefaults.qtest` compares source behavior with source-stripped
module loading in AST, IR, JIT, and tiered modes, and with a linked executable whose
constants and hashdecls are in separate objects. It covers class and namespace
constants, nested container defaults, a parameterized hashdecl, and mutation of an
instance without changing its constant default.

## Constant references read by `readOneExpr()`

`read_expr_runtime_const_ref()` is the registry reader of `RUNTIME_CONST_REF`
for every caller of `readOneExpr()`, and it always resolves the reference with
`wrap = true`: it returns a reference to the constant (`RuntimeConstantRefNode`),
as the slot resolution (`resolveExprSlotIntern()`) and the source-loaded module
do, also when the constant has its value already. The callers are:

- the context of a compiled function, built when the module is loaded or lazily on
  the function's first call (`qore_aot_materialize_lazy_function_context()`);
- the default of a class member (`resolveDeferredNativeExprDefault()`) and the
  default of a static class member (for a constant that has its value when the module
  is loaded, the reader now produces a `RuntimeConstantRefNode` instead of copying
  the value directly; the generated `__svar_init::...` function does its own compiled
  constant load and assigns the value at module load, while the reference in `vi->exp`
  is evaluated on first access only when no init function was generated);
- the default of a parameter or of a closure (`VT_EXPR_NATIVE`).

When the module is loaded, the constants of the module are still pending, so a
reference is the only possible result for them, and the defaults of members and
parameters that read them were references before the change as well; the constants
that have their values already (those of other modules, for example) were read as
values by the defaults, and are now read as references. A function context built on
its first call is the case that leaked (qore#8972): the constant has its value by
then, and reading the value itself instead (`ConstantEntry::getReferencedValue()`)
gave the context a reference of its own to it. A value that refers back to the code
that holds the context, such as a hash of closures in a class constant, then kept the
class and its Program alive until the process ended. The source-loaded module holds
only the reference. A default cannot form such a cycle: the constants of its own
module are pending when it is read, and a value of another module does not refer back
to it. The list, hash and complex literal readers wrap their children in expression
nodes evaluated at run time, so a reference child is evaluated where it is used and
never becomes a container value; the hashdecl defaults above are the place that has
to mark such a container as an expression.

Two readers still resolve a constant with `wrap = false` and so take a reference to
the value when the constant has it:

- `VT_CONST_REF` (`QoreAOTBinaryReader::readValue()`) is written only for a node of a
  folded container literal that is the value node of a constant of the program
  (`QoreAOTBinaryWriter::writeValue()`, through the reverse map of the constants). The
  parser put that value into the literal, so the source module holds the value there as
  well; the reader reproduces it, and defers a constant that is still pending.
- `EN_CONST_REF` of an expression tree (`read_node_EN_CONST_REF()`) is written for a
  node that is the value of a constant in the same way, and for a
  `RuntimeConstantRefNode` that has no native form. Contexts of functions read their
  expressions with `readOneExpr()`, which has native forms for the constant
  references, and the constructs that are checked (reads through `map`, list and hash
  literals, a conditional, a closure, `try`, `call_function_args()`, `sprintf()`, a
  `+` of hashes, in a method called first) resolve only through
  `read_expr_runtime_const_ref()` with `wrap = true`; neither reader is reached and
  valgrind reports no loss.

`examples/test/ir/AOTLazyContextConstantRelease.qtest` checks with
`QORE_TEARDOWN_REPORT=1` (debug builds) that no Program declaration is left after
`qore_cleanup()`, for the source module and for an AOT image whose methods and static
methods are called first (these fail without the change), and, as regression checks of
the changed readers, whose functions are called first and whose same-module and
cross-module member defaults, static member defaults and parameter defaults are used
first (these hold with and without it; the cross-module defaults read a constant of
another already-loaded module and therefore exercise the changed `wrap = true` branch,
which the test verifies via `QORE_AOT_CONST_TRACE`).
