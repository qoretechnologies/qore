# Pending class types

Issue: [#7703](https://github.com/qoretechnologies/qore/issues/7703) (the libqore part; the jni module uses it).
Public API: `include/qore/QorePendingClass.h`; implementation: `lib/QorePendingClass.cpp`,
`include/qore/intern/QorePendingClassIntern.h`.

## Purpose

A binary module that creates builtin classes at run time (the jni module creates the Qore class of a Java class on
demand) needs the type of a class in the signatures and member declarations of another class while that class is
still being created, by another thread or by an outer frame of the same thread.  Waiting for it there can deadlock
(also across threads: thread 1 builds `A` and needs `B` while thread 2 builds `B` and needs `A`), and a looser type (`object`, `auto`) changes the signature, which is the identity of the variant (#7985).  A pending
class is the type of the class that will be published under a namespace path given in advance; the module binds it to
the class when it publishes the class.  A module creates one only for a class that cannot be completed now (jni: when
it detects a cycle in its creation markers), so there are few.

There are two kinds:

- **global** (`qore_create_pending_class()`): for a class of no Program, which lives until the module's cleanup;
- **Program-scoped** (`qore_create_program_pending_class()`): for a class that the module adds to a namespace of a
  Program (jni: classes of a Program's own class loaders), which is freed with the Program, and created again with
  the same path when the Program is reloaded.

## Creation, and a path unique in its scope

A path is unique in its scope (the global scope, or one Program) among the pending classes that can still be bound.
The registry indexes them by scope and path (`QorePendingClassRegistry::by_path`, a `std::map` keyed by the Program
pointer, `nullptr` for the global scope, and a view of the path; `qore_pending_class_private::indexed`).  A pending
class reserves its path from the start of its creation until the first of:

- it is bound (`bind()`, under the registry lock; erasing allocates nothing, so `bind()` still allocates nothing);
- the module releases its last reference (`deref()` that leaves one reference: while the path is reserved, that one
  is the reference of the registry or of the Program, which release the path before their reference).  `deref()`
  decrements a count above two with a CAS loop and takes the registry lock to release one of the last two, so that it
  can release the path after its decrement: the private data is not deleted while the lock is held, as its deletion
  follows the release of its last reference, which takes the lock first;
- its Program releases it (`qore_program_release_pending_classes()`, with `closed`), so that a later Program at the
  same address finds no entry of it; a reloaded Program is a new scope (a creation in progress for the Program, not
  yet in its list, keeps its entry until its second locked section, which finds the Program closed and releases it:
  the caller keeps the Program alive for the call, so no later Program can have its address meanwhile);
- library cleanup (`qore_free_pending_classes()` clears the index).

The placeholder's destructor (`qore_pending_placeholder_destroyed()`) releases it too, as a no-op: the references keep
the placeholder.  Creation (`qore_create_pending_class_intern()`) reserves the path first, under the registry lock and
atomically with the check that no entry has it, before it creates the placeholder class: a duplicate is refused
(`PENDING-CLASS-ERROR`) without making a placeholder, and of two threads that create the same path at once, one gets
the pending class.  It then creates the placeholder without the lock and registers the pending class under it; a
failure from there on (library cleanup or the deletion of the Program meanwhile, `std::bad_alloc`) releases the
reservation and the placeholder, and changes nothing else (the strong guarantee).  The path is free again for a new
pending class once the earlier one is bound (the new one can be bound to the same class), released by the module or
released by its Program.  A pending class that is not bound can be bound to any later class with its path:
`checkBind()` records nothing that a later binding depends on (for a scoped one, only the derived-type key of the class
validated, which is then retired instead of freed), so a module whose first attempt to build the class failed binds
the same pending class to the class it builds next.

Creation takes the registry lock (`QFLR_PENDING_CLASSES`) twice, and between them, while it creates the placeholder
class, the class ID sequence lock (`QFLR_LEAF`), for a scoped pending class the complex types lock (`QFLR_LEAF`, to
record the placeholder's derived-type key), and in a debug build the debug registries of the live types and
declarations (`QFLR_TYPE_DEBUG_REGISTRIES`), one at a time (traced with gdb on every `pthread_mutex_lock` and rwlock
call made by `qore_create_pending_class()` and `qore_create_program_pending_class()`).  A creation that succeeds takes
no namespace or Program lock, waits for no other thread and calls no module code: a module may call it with its own
locks held.  A refused creation raises `PENDING-CLASS-ERROR` once the registry lock is released, and the exception, as
every exception raised in an `ExceptionSink`, takes the Program lock (`qore_program_private::plock`) of each Program
with a frame on the thread's call stack, one at a time (`QoreExceptionBase::init()` -> `getCallStackHash()` ->
`getStatementId()`).  Only a creation that fails after the placeholder is made releases it, which retires it (the
type retirement locks).  `deref()` of a scoped pending class after its Program
is deleted reads nothing of the Program (the pointer is compared only while `closed` is false, and the Program
released its reference and its path when it set `closed`).

## Model: a placeholder class whose class specs are rebound

`qore_create_*pending_class()` creates a **placeholder class**: a builtin `QoreClass` with the name and path of the
class, no methods, members or base classes, in no namespace (`qore_class_private::pending_placeholder`, `sys`,
`not_module_decl`, `committed`, `initialized`).  The types of the pending class are the placeholder's own types
(`QoreClassTypeInfo`, `QoreClassOrNothingTypeInfo`): plain class types (`QTS_CLASS` specs) named `object<Name>` with
the path `object<path>`, exactly as the types of a class created with that path (so the path is spelled as the
class's, also in its leading `::`).

`QorePendingClass::bind(cls)` stores the class that `cls`'s own type names into every class spec of these types
(`QoreTypeSpec::bindPendingClass()`, a release store of the spec's class pointer, the same store that orphaning makes:
`QoreTypeSpec::orphanClass()`), then publishes the binding (`bound`, release).  A type check reads a spec's class with
an acquire load (`uQc()`), as every check of a class type does.  So:

- **No new kind of type.**  Every code path that checks, matches, converts or compares a class type handles the types
  of a pending class as it handles any class type: before the binding they are the types of a class of which no
  object exists; after it, they are class specs of the class.  The other types pay nothing: no new `q_typespec_t`, no
  new branch on a hot path.
- **Equality after the binding.**  `QoreTypeSpec::operator==` compares the classes of two class specs
  (`qore_class_private::equal()`), so `qore_type_equal()`, `isInputIdentical()` and the other comparisons find the
  types equal to the class's own types once the specs name the class.  Before it the placeholder is equal only to
  itself (its signature hash is not set, and its class ID is its own).
- **Text and identity.**  The names and paths are those of the class from the start, so the signatures of the
  variants that use the types, the signature hashes of their classes and the AOT identities (which name types by path)
  are the same before and after the binding and the same as with the class's own types.
- **Type to class.**  Code that goes from a type to its class (`getUniqueReturnClass()`, `QTS_CLASS` spec
  `getClass()`) and on to the class's types (`get_or_nothing_type()`, the soft list match handler) finds the
  placeholder, whose types are those of the pending class, before the binding, and the class after it.

## Compound types

A compound type that names its element or member types by pointer (`list<T>`, `softlist<T>`, `hash<string, T>`, a
parameterized class, a typed callable) follows the types of the pending class as they are rebound.  Two kinds copy the
specs of their members: unions (`qore_make_union_type()`) and wildcard types with a bound
(`qore_get_wildcard_type_intern()`).  Such a type is made under the complex types lock, and calls
`qore_pending_class_track_copied_specs()`, which takes the lock of the registry of the pending classes
(`QFLR_PENDING_CLASSES`, above the complex types lock) and registers its copies of an unbound placeholder's class
specs with the pending class.  Wildcard types are internal (no public function makes them), so a module cannot reach
that path through them: it is covered by the debug hook `dbg_pending_class_wildcards()` (`lib/ql_debug.cpp`, used by
`pending-class-scoped.qtest`), which makes `? extends T` and `? super T` of a pending type and checks their copies
before and after the binding.  `bind()` takes the complex types lock and then the registry lock, so a compound type
copies either the placeholder (and its copy is registered and bound with the types) or the class.

## Before the binding

No object of the class can exist, so the or-nothing type accepts only no value and every other value is refused.
`QoreTypeInfo::appendPendingClassNote()` appends `; class '<path>' is not available yet` to the description of the
`RUNTIME-TYPE-ERROR` of an object refused by a type that names an unbound placeholder (directly, as a union member or
as the element type of a container type), and `qore_variant_unbound_pending_class_path()` (`lib/Function.cpp`) to the
`RUNTIME-OVERLOAD-ERROR` of a call with positional arguments matched at run time whose object argument (or list of
objects) only such a type could take; both on their cold error paths.  A check that ran before a binding that completes
before the error is described gives the description without the note.  Parse-time matching (`match_QTS_CLASS()`)
takes a class spec of a placeholder as an unresolved class: a class that does not match it may match (`QTI_AMBIGUOUS`,
`may_not_match`), so the call is checked at run time; a method called on a value of the type gives the
`non-existent-method-call` warning and is resolved at run time.  Variant matching never waits.

## Lifetime of a global pending class

Its private data, its placeholder class and so its types are kept until library cleanup (`qore_free_pending_classes()`
in `delete_qore_types()`, after the tombstones), as the derived types that can name them are.  The class bound must be
a class of no Program (`checkBind()`: not created for a Program, or added since to a namespace of no Program, which
clears its Program, and not in a namespace of a Program), which lives until the module's cleanup; it is used without a
reference.

## Lifetime of a Program-scoped pending class

The placeholder is a mortal declaration (`program_local`, #7540) of its Program, and the declaration lifetime system
decides it as any declaration of the Program:

- **Holders.**  The private data (`qore_pending_class_private`) is reference-counted by the `QorePendingClass`
  references and by its Program (`qore_program_private::pending_classes`), which releases its references in
  `qore_program_private::del()` once its namespace, its code and its native code are released
  (`qore_program_release_pending_classes()`, also from the destructor); creating or binding a pending class of a
  Program whose references are released is refused.  The private data holds a reference to the placeholder.  The
  release marks the private data `closed`: from then on its Program pointer is never compared or returned
  (`getProgram()` returns nullptr), `checkBind()` refuses it, and `bind()` does nothing, as the Program can be freed
  while the module still holds the pending class.
- **Naming.**  The types of a scoped pending class name its placeholder (`QoreClassTypeInfo::getPendingPlaceholder()`,
  used by `type_owner_of_decl_type()` and `qore_user_decl_type_owner()`), also once their specs name the class bound.
  So a declaration of the Program that survives its deletion (`QoreTypeOwnerBatch`) and whose signatures use the types
  references the placeholder, as it references the declarations whose types it names, and the variants that a module
  adds at run time reference it (#7680).
- **Retirement.**  The placeholder's key is a derived-type key from its creation, so when its last reference is
  released it is always retired, not freed: the compound types made from its types are purged from the caches (no
  later placeholder at the same address finds them) and orphaned to the tombstone types
  (`QoreTombstoneBuilder::tombType()`: the tombstone of the class bound, the class itself if it is a builtin, or the
  tombstone of the placeholder if it is not bound; one tombstone per path, interned), and it is freed by
  `qore_type_retirement_free()` once every thread has passed a quiescent point.
- **The class bound.**  A scoped pending class accepts only a class of the same Program (created for it, `spgm`, or in a
  namespace of it).  `checkBind()` records the class's key as a derived-type key, so that the class is retired, not
  freed, when it is released; `bind()` records the class's declaration in the pending class (`bound_owner`, compared,
  never read).  When the class is retired, `qore_purge_and_orphan_derived_types()` calls
  `qore_pending_class_collect_named_locked()`, which adds the types of the pending classes bound to it and the compound
  types that copied their specs (`copies`, kept after the binding) to the types that its retirement orphans to its
  tombstone, before it is freed, and forgets the class.  It takes a reference to each placeholder found, released once
  the orphaning (which runs without the locks) is complete (`qore_pending_class_release_held()`), so that a retired
  placeholder, freed only when its retirement reference is its last one, is not freed meanwhile by another thread's
  `qore_type_retirement_free()`.  The registry leads to a placeholder through its private data (`placeholder_priv`),
  never through its class object, which `qore_class_private::derefLast()` frees before the private data, whose
  destructor removes the entry.  A placeholder whose count is zero is in one of two states, told apart under the complex
  types lock that the collection holds: `qore_type_retirement_free()` is freeing it (`type_owner_freeing`), and it is
  skipped, as its class object can be freed already and its types and the compound types that copied their specs are
  freed with it; or its last reference was released and `qore_type_owner_release_last()` is retiring it, and it is
  referenced as any other, as it lives on retired after the class bound is freed (only the placeholder of a
  Program-scoped pending class can be bound to a retiring class, and it is always retired, never freed directly, when
  its last reference is released, as its key is a derived-type key from its creation): its last reference is
  released and it is marked retired under one hold of the lock, and the release of a reference taken afterwards leaves
  the decision to the retiring thread.  Compound types made after the binding with copies of the bound specs are
  recorded as naming the class (`qore_type_note_named_locked()`).  A copy whose compound type is retired (purged with
  another declaration that it names) is removed from its pending class (`qore_pending_class_untrack_copied_types()`), so
  the copies of a global pending class do not accumulate with the Programs that are deleted; a union that cannot be
  published removes its records before it is freed.  The private data of a pending class stays in the registry while its
  placeholder lives (also after its references are released), so that a class bound to a placeholder that survives its
  Program is still found; the placeholder's destructor removes it (`qore_pending_placeholder_destroyed()`), and runs
  only after the quiescent point of its retirement.  The placeholder holds no reference to the class, and the class none
  to the placeholder, so two classes of a Program whose signatures use each other's pending types form no reference
  cycle.

## Validation and the module's commit

`checkBind()` runs in the module's staged phase, before the class is published, and `bind()` in its commit, after the
class is added to its namespace (a scoped `bind()` requires the class published in the Program's namespace, which makes
it a mortal declaration whose retirement orphans the types) (the jni module publishes a class in one section under its
class map lock, in which nothing may fail).  Both check that the class is a builtin class whose types are plain class
types, with the path and the name of the pending class spelled the same way, of the right scope, and that the pending
class is not bound to another class (binding the same class again does nothing).  The scope: the same Program for a
scoped pending class (a class created for the Program passes before its publication); no Program for a global one, which
a class created for a Program has only once it is added to a namespace of no Program, so `checkBind(cls, xsink, true)`
(`will_be_global`) judges it as it will be then.  `bind()` checks the class as it is now; after a successful
`checkBind()` with the class published as it was told, it cannot fail, allocates nothing (`checkBind()` made the
derived-type key of a scoped binding) and takes only the complex types lock and then the registry lock, which no code
holds while it calls module code, so it may be called with module locks held.  A call that breaks that contract is
refused with an exception and changes nothing.

## Tests

`examples/test/module-cpp-api/pending-class/` (the `pendingprobe` module): the semantics before and after the binding,
the comparisons with the class's types, signatures, compound types made before and after the binding, validation
errors, a method call parsed while the class is not bound, a global pending class that is never bound (also at
teardown), Program-scoped pending classes (binding, refusals across Programs and with global classes, a Program
deleted before the binding, 1000 reloads with the same path and bounded placeholders, an import copy of a class that
uses the types and outlives the class bound, whose retirement orphans the types to its tombstone), concurrent readers
and union creation during the binding (ThreadSanitizer), the retirement of the class bound while its placeholder is
being freed or retired (deterministic with the debug holds of `dbg_pending_placeholder_hold()`, which hold the thread
that frees a placeholder after its class object is freed and before its entry is removed, or the thread that retires
it after its last reference is released and before its retirement takes its own), executables compiled by `qcc`
against the unbound signatures, and the uniqueness of a path in its scope (`holdPending()`: duplicates refused in the
global scope and in a Program, the same path in another Program and in the global scope, the path free again once the
pending class is bound or released or its Program deleted, also over 50 Programs deleted and created again, threads
that create the same path at once, a second reference of the module that keeps the path, no placeholder made by a
refused creation) with the binding of a pending class after a class built for it was discarded (`retryBind()`).  Not
covered by a test: a Program release or library cleanup that runs between the reservation of a path and the
registration of its pending class (no debug hold point stops a creation there).
