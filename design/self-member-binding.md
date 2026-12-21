# Reads of members of self without a linear search (#6272)

Status: approved (ba3079e4e3 with the folding tests added); implemented. The fold is made in
`runtimeGetMemberContext()`, not in `runtimeGetMemberInfo()`: see "Where the fold is made" below.

## Problem

A read of a member of `self` takes the same path in every execution mode:

- compiled code: `LoadSelfMember` → `qore_rt_load_self_member()` / `qore_rt_load_self_member_for_call()`;
- the AST interpreter: the self member reference node.

Both resolve the member by name at run time:

```
getReferencedMemberForSelf(name)
  ├─ member gate check:  cls->members.find(name)          (only if the class has a gate)
  └─ getReferencedMemberNoMethod(name)
       ├─ findAccessorMember(name)                       (only if the class has accessor members)
       ├─ runtimeGetMemberContext(name, class_ctx)
       │    └─ runtimeGetMemberInfo(name, class_ctx)
       │         ├─ class_ctx->members.find(name)         (for a private:internal member of the lexical class)
       │         └─ this->members.find(name)              (if class_ctx != the object's class)
       └─ getReferencedMemberNoMethodResolved()           (read lock, then the hash lookup in the object's data)
```

`QoreMemberMapBase::find()` is a `std::find_if` with `strcmp` over a `std::list`. Its cost grows with the number of
members of the class, inherited members included, and with the position of the member in the list.

Measured with callgrind (IR, debug build, develop e78bfd9d49) in the WebSocketConnection send benchmark of #6077:

| Part of one read of a member of self | Ir |
|---|---|
| `runtimeGetMemberInfo()`, with 2.09 `find()` calls per read at about 550 Ir each | about 1190 |
| the object-data part: lock, hash lookup, reference | about 490 |

The class-side resolution is about 70% of a read. Its result depends only on four things:
- the class of the object;
- the lexical class context (the class of the running method);
- the member name;
- the member maps of those classes.

None of these changes after the classes are committed. The exception is the builtin accessor members, which are added
only during module initialization.

## Option A: an immutable index for the member map of a class (runtime only)

**Scope:** `QoreMemberMap`, the map of a class's normal members, which every member read and write searches.
- `QoreVarMap` (static variables) and `HashDeclMemberMap` (typed hash members) share the `QoreMemberMapBase` template
  but are not on this path. They keep the linear scan, and can follow if a measurement shows the need.
- The `std::list` stays as the map's store and order. The AOT serializer, signatures, reflection and parse-time code
  iterate over it.

**The index:**
- It is a `std::unordered_map<std::string_view, QoreMemberInfo*>`, built once from the complete list when the class's
  members are frozen (see "When the members are frozen" below).
- The map holds a `std::atomic<const MemberIndex*>`, null before the freeze. It is stored with release semantics and
  loaded with acquire semantics.
- An index is never changed after it is built. No rehash, insert or erase ever runs on an index that a reader can see.
- `find()` reads the index when there is one; before the freeze, and for maps with fewer than N members, it keeps the
  linear scan.
- N is chosen from the release measurements (condition 3). The default is to always build the index.

### When the members are frozen

- **User classes:** at the end of `qore_class_private::parseCommit()`. Before that, the class is visible only to the
  parse that defines it (`parseAddMember()` refuses a committed class: `parseCheckSystemCommitted()`).
- **Builtin classes:** in `finalizeBuiltin()`, which `QoreNamespace::addSystemClass()` calls when it publishes the
  class (`QoreNamespace.cpp:527`) under the runtime namespace write guard.
- **Copies of a class** (imported or injected into another Program, `QoreClassIntern.h:4932`): at the end of the
  copy constructor (`QoreClass.cpp:866`, `QoreClass.cpp:973`), which builds the complete list before the copy is
  handed out.

### Condition 1: no change concurrent with reads

All structural changes of a class's `QoreMemberMap`, with what can see the class at that point:

| Change | Where | Class visible to running code? |
|---|---|---|
| `addNoCheck()` from `parseAddMember()` | `QoreClassIntern.h:3683` | no: a class being parsed; a committed class is refused |
| `addInheritedNoCheck()`, `replace()` | `parseImportMembers()`, `QoreClass.cpp:4378-4437` | no: run while the class is initialized for its parse, before `parseCommit()` |
| `moveAllTo()` | `QoreClass.cpp` (`QoreMemberMap::moveAllTo()`) | no: it moves a declaration's pending map into the class through `parseAddMember()` |
| `addNoCheck()` from `addMember()` | `QoreClassIntern.h:3879` | no: a builtin class, before `addSystemClass()` |
| `addNoCheck()` from `addBuiltinMemberWithAccessors()` | `QoreClass.cpp:3833` | no, by its API contract: "call before the class is initialized and published" (`QoreClass.h`, the method's `@note`). Enforced by the assertion below |
| `addNoCheck()` in the copy constructors | `QoreClass.cpp:953`, `QoreClass.cpp:1121` | no: the new class is not handed out until the constructor returns |
| list cleared and entries freed | `retireTypeOwner()`, `QoreClass.cpp:1252` | no: called when the class's last reference is released (`QoreTypeInfo.cpp:1333`). It frees the names and the `QoreMemberInfo` objects, so a concurrent read would already be a use-after-free today; the index adds no new requirement and is freed in the same place |
| destructor | `~QoreMemberMapBase()` | no: the class is being destroyed |

**Generic and lazily instantiated declarations:**
- A parameterized class is the same class with a parameterized type (`QoreParameterizedClassTypeInfo`); no member map
  is copied or changed.
- A parameterized hashdecl (`getParameterizedHashDecl()`, `TypedHashDecl.cpp:307`) builds its map completely before it
  is published through `parameterized_hashdecl_cache` under its lock. It is a `HashDeclMemberMap` in any case, outside
  the scope.
- The instantiation inside closures of #6268 is the same `getParameterizedHashDecl()` path. Its defect (a member
  default bound in the wrong frame) is not about member maps.

**Reflection and Program teardown:** they read the list; they do not change it.
- `releaseVarValues()` clears the values of static variables (`QoreVarMap::clear()` keeps its list).
- `releaseMethodsAndData()` changes no member map.

**The guarantee, enforced:**
- Each structural change of a class's `QoreMemberMap` goes through one private member of the map. In debug builds it
  asserts that the map is not frozen.
- `retireTypeOwner()` and the destructor assert that the class has no reference left.

**If the assertion ever trips,** for example in a module that adds accessor members to a published class:
- the late add builds a new complete index and publishes it with a release store of the pointer;
- the replaced index is kept until the map is destroyed, so a reader that loaded it never sees freed memory;
- the list itself is then changed under the class's `gate.asl_lock`. Today the list is changed with no
  synchronization at all; the change makes `find()` independent of the list after the freeze.

This fallback is designed and tested with a debug hook, but the expected and asserted path is that no class is
changed after its freeze.

### Condition 2: why a read makes two lookups

`runtimeGetMemberInfo(mem, class_ctx)` looks the member up:
- first in the lexical class's map (`class_ctx->members.find()`), because a `private:internal` member of the running
  method's class shadows a member of the same name of the object's class;
- then in the object's class's map (`members.find()`), which holds the merged members with their own `QoreMemberInfo`
  copies (access, internal storage contexts).

When the lexical class is the object's class, the second lookup is already skipped (`if (class_ctx != this)`). The
benchmark's 2.09 lookups per read come from an object of a subclass of `WebSocketConnection`, which is the common case
for handler connections.

As part of A, the second lookup is folded into the first when it cannot give a different result:
- **Condition:** the member found in the lexical class is not `private:internal`, and the object's class has no
  `private:internal` member in its hierarchy. That is a per-class flag computed when the members are frozen.
- **Why the result is the same then:** with no `private:internal` member below the lexical class, the object's
  class's entry for the name is the inherited copy of the lexical class's member, with the same storage (the object's
  main data) and the same access.
- **Check:** debug builds compute both lookups on every folded read and assert that they agree.

#### Where the fold is made

The approved design folded the second lookup inside `runtimeGetMemberInfo()`. The implementation folds one level up,
in `runtimeGetMemberContext()`, and folds both lookups, not only the second:
- **Why:** the read path calls `runtimeGetMemberContext()` only to choose the storage of the member (the object's main
  data, or the internal data of a class), and with no `private:internal` member in the object's class or in the
  lexical class (frozen classes only, where the flag is final) the answer is always the main data, so no lookup is
  needed at all.  `runtimeGetMemberInfo()` itself is left as it was, since writes and the checks of access and type
  (through the type information of the member) need the `QoreMemberInfo` that it returns, and gain nothing from a
  fold that only skips the second lookup when the first has already run.
- **Condition:** the object's class is frozen and has no `private:internal` entry in its map (its own or inherited:
  `QoreMemberMap::hasInternalEntries()`), and the lexical class is absent, the object's class, or a frozen class with
  no such entry either.
- **Check:** debug builds run the full `runtimeGetMemberInfo()` on every folded read and assert that the member it
  finds, if any, has no class context of its own (`getClassContext(class_ctx)` is null).

The read path has one more redundant lookup: `getReferencedMemberNoMethod()` calls `findAccessorMember()` (for classes
with accessor members), and `getReferencedMemberNoMethodResolved()` calls it again (`QoreObject.cpp:1488` and `:1502`).
The first result is passed on instead.

### Condition 4: the keys

- The index's `std::string_view` keys point at the list's `char*` names.
- No code renames an entry in place:
  - `replace()` changes only the `QoreMemberInfo*`;
  - the one `->first =` assignment near a class list (`BCSMList::resolveCopy()`, `QoreClass.cpp:4793`) is in the base
    class list, not a member map;
  - names are freed only with their entries (`retireTypeOwner()`, the destructor, `moveAllTo()` after the move).
- Once the list is private, its entries are reached through an iterator whose key is `const`, so an in-place rename does
  not compile.
- `replace()` on a frozen map is covered by the assertion of condition 1. Before the freeze there is no index to update.

### Effect and cost

- **Each `find()`:** drops from about 550 Ir (debug) to the cost of hashing the name plus one bucket compare.
- **Folding:** removes the second lookup on the subclass path.
- **Memory:** one immutable hash table per class with at least N members.
- **Generated code:** no codegen change and no AOT format change.
- **Reach:** every caller benefits — reads and writes in all modes, accessors, the member gate check and reflection.

## Option B: a per-call-site binding in compiled code

Each `LoadSelfMember` site (IR instruction, JIT code, AOT code), and the corresponding store and lvalue sites, gets a
cache. It holds the object's class, the class context and the dispatch epoch, and caches the resolved
`QoreMemberInfo*`, the member class context, and whether the member has accessors or the class has a gate.

- **Hit:** two pointer compares and an epoch compare skip the whole class-side resolution, about 20 Ir. The
  object-data part (about 490 Ir) remains.
- **Invalidation:**
  - the global method dispatch epoch already covers class addresses that are reused: `releaseMethodsAndData()`,
    Program teardown and the end of module lifetime all bump it;
  - member maps don't change after commit, and objects exist only of committed classes;
  - accessor members are added only during module initialization;
  - an object of a subclass misses on the class compare and is resolved the slow way. The cache is monomorphic and is
    replaced on a miss, or it could keep 2-4 entries like the AOT method dispatch cache.
- **Cost:**
  - the IR instructions need a mutable cache field, and JIT code a per-site global;
  - AOT code needs a per-site slot in `QoreAOTContext`. That changes what qcc emits and what the runtime reads: an
    AOT format version, which takes the batch's one format slot;
  - it covers compiled code only. The AST interpreter, writes through other paths and reflection still use `find()`;
  - concurrent first fills from several threads need atomics, as `method_dispatch_cache` has.

### Option B as implemented (#7856)

JIT and AOT code read a member of self with `qore_rt_load_self_member_cached()` (and
`qore_rt_load_self_member_for_call_cached()`), which `QoreIRToLLVM::emitLoadSelfMember()` emits with a cache of the
site (`QoreSelfMemberSiteCache` in `include/qore/intern/JITRuntime.h`):

- **Storage:** a zero-initialized internal LLVM global of the module (`[N x i64]`), in the writable data of the JIT
  module or of the AOT image. It needs no slot in `QoreAOTContext` and no AOT format change; the AOT runtime identity
  changes by itself with the new runtime function.
- **Entries:** four, each published with a sequence lock (odd while written). An entry is keyed by the instance serial
  of the object's class and of the class context (`qore_class_private::getInstanceSerial()`), which no other class
  ever has: an entry never matches a class created at the address of a destroyed one, nor a class of another Program
  that runs the same image. A miss with all entries taken replaces them in turn.
- **What is cached:** the class context of the member's data (`runtimeGetMemberContext()`) and the hash of the name.
  An entry is made only for a member that the object's class declares, with the member maps of both classes frozen,
  so the member gate is never needed for it (the gate reads only undeclared members).
- **What is not cached:** the accessor member test, the read lock, the deleted object check and the lookup are made at
  each read, by `getReferencedMemberNoMethodResolvedPrehashed()`.
- The IR interpreter and the AST interpreter keep `getReferencedMemberForSelf()`.
- `QORE_DISABLE_IR_SELF_MEMBER_SITE_CACHE=1` makes code generation emit the uncached call.

A store of the value of a member of self to a local of the identical type skips its coercion when the type is one that
an assignment leaves such a value unchanged with (`qore_ir_store_type_is_exact()`): the or-nothing forms of `object`,
of a hashdecl type and of a complex hash or list type, without a type parameter and not a soft list. A class type is
not one, as its assignment checks the access of the object's class from the class context. The lowering gives the
value `QoreIRValueFacts::exact_lvalue_type`, which only the store reads; a plain store (not weak, opaque or the variable
of a foreach loop) then calls `qore_rt_exact_member_store_value()` (`_aot`) in place of `qore_rt_coerce_value()` and
takes the no-coerce assignment, as a store of a coerced value does. The helper returns NOTHING, an object that exists
and a hash or list that can be changed as they are; any other value is one that a member can hold although its
assignment would not leave it unchanged, an object destroyed while the member holds it (a weak reference to it, or a
strong one after a delete) or a freed hash or list that a weak reference designated, and it is coerced with
`qore_rt_coerce_value()`, which stores it as no value, as the interpreters do (qore#9601).
`QORE_DISABLE_IR_EXACT_SELF_MEMBER_STORE=1` disables it. Tests: `examples/test/ir/SelfMemberSiteCache.qtest`.

AOT code calls a getter that cannot be overridden (of a final class, a final method or a `private:internal` method)
and that returns a member that its return type needs no conversion for with no call of the getter: it loads the member
(`emitAOTObjectGetter()`, `emitAOTSelfGetter()`; the same for the methods that assign or compound-assign a member and
return it, `qore_rt_object_member_set_get_aot()` and `qore_rt_object_member_compound_get_aot()`).  Such a member can
also hold a destroyed object or a freed hash or list, which the getter's return statement converts: the helpers give
the loaded value to `qore_rt_getter_return_value()`, which converts such a value with the getter's return type (an
or-nothing type gives no value, a type that requires one raises `RUNTIME-TYPE-ERROR`) and returns any other value as
it is, as it does for a getter of type `auto` (qore#9601).  Tests: the `getter-summary-*` checks of
`examples/test/qore/vars/weak-object-reads/`, also run as qcc executables and as a compiled module.

### Reads made only for a comparison, and repeated reads (#8233)

`QoreIRToLLVM::findComparedMemberReads()` finds, in each block, the reads of members whose value only one comparison
uses; JIT and AOT code then take no reference for them:

- **A member of self read by a hard comparison.** A `LoadSelfMember` (not the invoke of a try block) that is the right
  operand of the `EqHard` or `NeHard` that immediately follows it, its only use, is read by the comparison:
  `qore_rt_self_member_cached_hard_eq()` resolves the member with the site cache and compares the stored value under
  the object's read lock (`qore_object_private::compareMemberBitsResolvedPrehashed()`).  A value with the same bits
  as the left operand that is no float (NaN) and no value that a read evaluates (a weak reference, a reference) is
  identical without a reference; any other value is read with a reference, evaluated as a read evaluates it and
  compared with `isEqualHard()`, the left operand first, as the native code of a hard comparison compares it.  Nothing
  runs between the read and the comparison, so the order of evaluation, the exceptions (raised where the read was) and
  what a concurrent writer can be seen to do are those of the separate read.
- **A hashdecl member of a local read by a comparison.** A constant-key `HashKeyAccess` of a `LoadLocal` (of a local
  that only the frame writes: no reference, closure, weak or reference-flag local) whose only use is a comparison that
  does not consume its operands (`EqHard`, `NeHard`, `EqAny`, `NeAny`, `EqInt`, `NeInt`), with only `LoadLocal`,
  constants, the read of the restriction epoch or the fused read of the comparison's member of self between them, so
  that no Qore code runs and no local is written until the comparison.  AOT code reads such a member of a hashdecl by
  its slot without a reference (`qore_rt_hashdecl_member_peek_slot()`) when the member's type admits no list or hash:
  a weak reference to an object reads as its object, which the weak reference keeps allocated, and a weak reference to
  a list or a hash, which a read gives with a reference of its own, cannot be held.  The member found by the slot is
  identified by the length and bytes of its key; a hash whose layout changed is read by key.
- **The same member of self read again.** A `LoadSelfMember` of a member that the class of the method declares (so no
  member gate and no accessor runs for it), read the same way as an earlier one of the block, with only instructions
  between them that run no Qore code and write nothing (`LoadLocal`, constants, `ToBool`, `Not`, the comparisons above
  and the read of the restriction epoch), takes the earlier value with a reference of its own (`qore_rt_refself()`).
  A shared read is not fused.

The object's members are kept in a hash, so a read is a lookup of a key under the read lock; a load at a fixed slot
would need slot-indexed object storage (see "Not in scope" below).  `QORE_DISABLE_COMPARED_MEMBER_READS=1` disables all
three.  Tests: `examples/test/ir/ComparedMemberReads.qtest`.

## Recommendation

**Do A first, as #6272.**
- It removes the linear search everywhere, needs no format change and no invalidation rules, and is small.
- It is the floor that B would fall back to on every miss in any case.

**Measure B as a follow-up, only if it pays.** After A, measure the class-side share of a member read. If the
remaining resolution (hashing plus the two-map logic) is still at least about 25% of a read in the member-heavy row,
file B separately; it would take a batch's AOT format slot.

**Not in scope:** the object-data part (the read lock and the hash lookup of the value). Making that cheaper would need
slot-indexed object storage, which is a much larger change to `qore_object_private`.

## Measurements before and after (condition 3 and 5)

- **Decisions on release builds.** The decisions (N, and B go/no-go) are made from release builds. Debug numbers are
  given as a supplement.
- **Classes measured.** Classes of 3, 10 and 40 members, the last with 10 more inherited, each read:
  - by a method of the class itself (one lookup);
  - by a method of a parent class on a subclass object (two lookups before folding);
  - for a `private:internal` member of the lexical class (no folding).
- **Modes.** ast, ir, jit (synchronous compilation) and AOT (qcc).
- **Choosing N.** N is the smallest member count at which the index is at or below the linear scan in every row.
- **The +0 rule.** It holds on release builds for the IR loop rows `call`, `map`, `trycatch`, `onexit` and
  `onexit_ret` (#6074) in ir, jit and AOT.
- **Further rows.** The member-heavy rows above, and the WebSocketConnection send benchmark of #6077.
- **B go/no-go.** B is decided on the release member-heavy row: the class-side share of a read after A must be at
  least about 25%.

Tests:
- the member, inheritance, `private:internal`, accessor and gate tests (`qore/classes`, reflection,
  builtin-member-write-gates);
- a unit test in `ql_debug.cpp` that checks the index against the list for every class of a loaded Program, including
  the folding condition;
- tests of the folding, each run on a debug build, where the assertion that the folded and the two-lookup results agree
  runs on every read:
  - private inheritance: `class B inherits private A`, a method of A reading a member of self on a B object;
  - a subclass that redeclares a member of the same name;
  - a member gate on the subclass only;
  - accessor members on the subclass only;
- a debug-hook test of the late-add fallback;
- the tests of a module that adds accessor members (jni), run on a debug build, to show that the freeze assertion holds
  for it.
