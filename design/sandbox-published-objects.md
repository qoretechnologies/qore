# Published objects (qore#6945, qore#6947)

A process-wide registry or cache that publishes a model of objects to every Program (data provider types and fields,
schemas, catalogs) needs two protections: the registration of the value (qore#7882, so that governed code cannot
attach its own objects or code to it later) and the shared mark on the model's objects (qore#6843, so that restricted
code cannot change, delete, copy or serialize them). The publication primitive does both with one call that never
waits for a lock that other code can hold.

User documentation: `@ref sandbox_published_objects` in `doxygen/lang/222_sandboxing.dox.tmpl`, and the API
documentation of `SandboxManager::freezePublishedObjects()` (`lib/QC_SandboxManager.qpp`),
`LazySharedValue::setPublicationClasses()` (`lib/QC_LazySharedValue.qpp`) and `qore_freeze_published_objects()`
(`include/qore/QoreSharedObject.h`).

## API

- `static nothing SandboxManager::freezePublishedObjects(auto value, list<string> class_paths, bool strict = False)`
- `static nothing SandboxManager::checkPublishedObjects(auto value)` (qore#8992; see "Strict publications" below)
- `LazySharedValue::setPublicationClasses(list<string> class_paths)`: an opt-in, set once before the first build; the
  process-shared commit of the value is then a publication
- C++: `int qore_freeze_published_objects(const QoreValue value, const QoreClass** classes, size_t count,
  ExceptionSink* xsink)` (`QORE_HAVE_FREEZE_PUBLISHED_OBJECTS`); the overload with `bool strict` and
  `int qore_check_published_objects(const QoreValue value, ExceptionSink* xsink)` (`QORE_HAVE_STRICT_PUBLISHED_OBJECTS`)

The class paths are resolved once, in the calling code's Program (`qore_resolve_publication_classes()`,
`QoreProgram::findClass()`; an unknown path raises `UNKNOWN-CLASS`), to class IDs. An object is selected if its class
or a base class at any access level has one of those IDs (`QoreClass::getClass(cid)`, which searches the flattened
list of base classes; the access-checking `getClass(cid, priv)` does not search past a `private:internal` base),
never by `isEqual()`, which a look-alike class of another Program with the same name and signature hash could
satisfy. Imported copies of a class keep its ID.

## Implementation (`lib/QoreSandboxManager.cpp`)

`qore_freeze_published_objects_intern()` runs `qore_process_wide_registration_of_intern()` (the body of
`qore_check_process_wide_registration_of()`) with a `QorePublication`, which holds the selected class IDs and collects
the selected objects; their shared marks (`qore_object_private::setShared()`, the bit that `shareObject()` sets) are
set only after the call returned success: a refused publication marks nothing as shared.

Admission is that of `checkProcessWideRegistrationOf()` (`qore_process_wide_registration_decision()`): host code is
admitted; governed code is admitted for values that pass the detached-value check; restricted code, code acting for
it, isolation domains and unresolvable sandboxes are refused. The process-shared commit of a lazy value
(`trusted_build`) skips the admission of the calling code: the build is trusted, whoever called `get()`.

All walks are `QoreDetachedValueCheck` walks in publication mode (`setPublication()`) or the #7882 marking walk
(`QoreRegisteredGraphMarker`) with `no_wait`:

- **governed caller**: the #7882 flow unchanged, with every walk in publication mode: decision walk (provenance check of
  every object, before any mark) → `markPending()` → re-walks until no new object appears (at most 8 rounds) → the
  objects of the final walk are selected → `markDone()`.
- **host caller / trusted build** (`qore_publication_host()`): a provenance check walk (no marks) → the marking walk
  (`qore_sandbox_mark_registered_values(..., no_wait=true)`) → a second check walk of the now registered graph, which
  collects the objects to select. An object attached between the first check and the marks is seen by the second
  check; after the marks, governed code can only add data and registered objects.

Publication mode of `QoreDetachedValueCheck`:

- members are read with `getMemberValuesForCheck(..., try_lock=true)`; `QRMV_BUSY` fails the walk as busy; a closure's
  captured variables are read with the `busy` out-parameter; a private-data visitor that returns nullptr with
  `qore_private_data_values_busy()` set fails as busy
- the nesting is bounded (`MaxDepth`, 256 levels below the value itself, which is at depth 0), and so is the shared
  count of **graph nodes** (lists, hashes, objects, and call references/closures, each counted once on first visit;
  scalars are not counted against the node limit; `MaxNodes`, 1M) across both governed and host/trusted publication
  walks, while a separate step counter over all visited values (scalars included, the value itself included) has an
  absolute bound (`MaxSteps`, 16M, independent of the caller's sandbox limits; see `module-sandboxing-audit-guide.md`);
  a value beyond any of them is refused with a description that names the limits and the remedy
  (`qore_value_limit_desc()` with `QoreValueLimit::Depth`, `Nodes` or `Values`; also used by the registered-value
  check and the drop rule of a change of a registered object, which bound the values at 1M and no nodes, and whose
  description names the member's current value as the cause, or the current values of several members together with
  the remedy of changing fewer members at a time, by the marking walk and by the check of a lazy shared value, whose
  remedy is to split the value), and every 4096 values the cancellation and interrupts of the thread (host:
  `qore_check_cancel_no_limits()`) or the limits of the governed caller's sandbox (`qore_check_cancel()`) are
  checked; a stop refuses.
  Shared schema graphs (such as `RestSchemaActionSet` action sets and deferred output types in
  `DataProviderActionCatalog::resolveOutputTypes()`) are published **once per set** (`registerActions()` / batched
  `publishForCatalog()`) rather than re-walking the shared graph per action
- host mode (`pub_host`): weak list/hash references are skipped (not followed, as in the host marking walk), every
  reference (an element, a member, or one that a closure captured) is followed to the storage that it designates
  (`QoreDetachedValueCheck::checkReference()`, as the host marking walk follows it, qore#9043), and the
  private data of a builtin class with no rule is not read; governed mode refuses both, as the registration check
  does; the object that a call reference or closure is bound to is skipped by the rule of the
  host marking walk (`QoreDetachedValueCheck::hostSkipsBoundObject()`, the #7882 option A rule of
  `QoreRegisteredGraphMarker::skipsBoundObject()`): the host's own registry object behind a callback is neither
  checked, registered nor frozen. The contents of a `Queue`, and the private data that a visitor makes readable only
  for the check of host code (a class whose visitor is not registrable: the event queue and the observer of a
  `Datasource`, the global variables of a `Program`, the values of a `TreeMap`, ...), are checked and registered, also
  where the marking walk does not reach them (`qore_host_recheck_marked()`, qore#6948)
- the walk is deep: it follows lists, hashes, the members of every object at every access level (also
  `private:internal`), closures' captured values and bound objects, and private data through registered visitors only,
  so a selected object under an object of a class that is not selected is frozen too. Queue contents are channel data:
  they are checked for their origin, and need not be frozen (see the strict publication below). A node that the
  collecting walk reaches first in a Queue's contents is walked again, and its objects collected, when the walk reaches it outside them (the #7882 F1 fix in
  `QoreDetachedValueCheck::seen()`), so the order of the edges does not decide what is frozen
- governed selection: code that a sandbox governs (and the commit of a lazy value that such code created,
  `governed_creator`) freezes only the objects created detached (`qore_object_private::createdDetached()`, created in
  `SandboxManager::callDetached()` or the detached build) by its own sandbox (qore#8574); an object of the host, or one
  that another tenant created detached, that the value reaches is registered but not frozen, so that governed code
  cannot permanently take the changes of every other user of such an object away. The creator is
  `qore_object_private::detached_creator`, not the owner: host code that a detached call runs creates objects that no
  sandbox owns. It is the context that the creation would have recorded without the detached call (the sandboxes of
  the call's caller); a copy marked as created detached takes the copying code's sandboxes if a sandbox governs it,
  else the source's. `QorePublication::publisherRelation()` compares it with the publisher's sandboxes
  (`QoreSandboxCreatorMatcher::match()`, which resolves the publisher's managers once per publication): those of the
  calling code, captured once per publication, or for a lazy value's commit (run in the `get()` of any caller) the
  `publisher_ctx` of `QoreLazySharedBase` (the creator's `detach_ctx`, else the builder's provenance, else the sandbox
  that governs the code of the sandboxed Program whose code the builder runs, `qore_program_sandbox_context()`). Only
  managers at `QSEL_TENANT_ISOLATION` decide, as for the owner rules; with P the publisher's and C the creation's, the
  result (`QoreSandboxCreatorRelation`) is:
  - `Same` (frozen): P is a subset of C (the publisher's sandbox, or one nested in it, created the object, as the owner
    rules decide); a publisher that only code-safety sandboxes govern freezes every detached object that it reaches,
    and tenants that share one `SandboxManager` are one tenant
  - `Other` (registered, not frozen): P and C share no manager (another tenant's object, or one that no
    tenant-isolation sandbox created); this is the host-object rule, and it leaves the same exposure as for a host
    object: another tenant's restricted code can change such an object in the registry
  - `Refuse` (decision code 9, `SANDBOX-REGISTRATION-ERROR`; nothing is shared, the objects reached stay registered,
    and those of a governed publication stay pending): P and C share only some managers, no creator is recorded, the
    publisher is missing or cannot be resolved (a failed allocation, or code of a Program that is sandboxed but that
    no manager governs: one whose manager was removed, a module of such a Program, or one whose creator sandbox is
    not attached yet), or a failed allocation while comparing. Overlap includes C being a strict
    subset of P: the publisher runs in a sandbox nested in the creator's. The managers cannot tell a sandbox that
    the creating tenant's own code nests (a `Program` with a manager of its own, `callGovernedComposed()`), which must
    not keep the tenant's objects from being frozen, from another tenant's code that composes the creator's sandbox
    with its own (`callGovernedComposed()` with the creator's `Program`), which must not freeze them, so both are
    refused. A governed publication fails closed rather than registering an object of its own tenant without the
    freeze; a refusal fails only the publication of the code that attempts it (a value that reaches an object that
    it cannot decide for is not published by that code), except that a publisher that cannot be resolved is refused
    for another tenant's detached objects too (fails closed). The code of a `Program` that a tenant's code
    creates with no manager of its own is not such a publisher: it publishes as the tenant that created it, which
    freezes the tenant's detached objects and only registers another tenant's (`governed: a Program that a tenant
    creates with no manager` in `sandbox-published-objects.qtest`), also as the builder of a lazy value that the
    host creates (`qore_program_sandbox_context()` resolves the sandbox of the Program's creator)

  An object that a sandbox owns is compared as its owner too (a copy that the publisher made of another tenant's
  object keeps that tenant as its owner): `Refuse` if either is, else `Other` if either is, else `Same`.
  The selection of a lazy value is governed whenever its builder is governed code's (`deep_publish` in
  `QoreLazyShared`: a closure or call reference with the provenance of a sandbox, or a function of a sandboxed
  Program), not only when governed code created the value: the builder decides what the value holds. A value that
  the host creates with such a builder is not built in a detached call: an object that the builder creates keeps the
  sandbox's provenance, so the check of the value refuses it (`SHARED-INIT-ERROR`), and an object of the host that
  the builder returns is registered but not frozen (`lazy: the host's value with a governed builder` in
  `sandbox-published-objects.qtest`).

The walk keeps everything that it read referenced until it ends, so no destructor runs inside it; it calls no Qore
code, method, gate or iterator of the value, and holds no lock while Qore code runs. The locks of objects and closure
variables are only try-locked; the private-data visitors of some builtin classes (`Queue`, `LazySharedValue`,
`LazySharedMap`) take their own internal mutex, which is held only briefly and never while Qore code runs.

## Strict publications (qore#8992)

A value that a registry publishes is handed to every caller of the registry, so an object that it reaches and that
the publication does not freeze is shared by all of them: registered, but changeable by restricted code under the
rules of a registered object. The rule for every publishing registry is to refuse such a value (fail closed): every
object that a published value reaches must be frozen (shared) or a constant of the process (`process_constant`).

- A strict publication (`QorePublication::strict`) refuses, in `select()`, an object that it does not freeze and that
  is neither shared nor process-constant (decision code 14 of `qore_registration_raise()`): an object of an unselected
  class, and, in a governed publication, an object of a selected class that it leaves unfrozen (the host's, or another
  tenant's, #8574). `select()` runs before `share()`, so a refusal marks nothing as shared (the registered marks stay,
  as for every refusal after the marking walk started); a non-strict governed publication still registers such objects
  without freezing them. Queue contents and the values of a visitor that is not registrable (host mode only, as
  governed code cannot publish an object of such a class) are checked for their origin, but not collected by this
  check, so an object that only they hold need not be frozen (qore#6948); one that the value also holds in another way
  must be. In host mode the object that a host callback is bound to is not collected either.
- `qore_check_published_objects_intern()` is for a registry that freezes its values itself (`shareObject()`, or the
  `freeze()` of `DataProvider` types): it makes the check walk of a publication of the calling code
  (`qore_publication_check()`, governed or host mode by `qore_caller_is_sandboxed()`), collecting the objects that it
  visits, and refuses the value with code 14 if one is neither shared nor process-constant. It makes no admission of
  the calling code (the registry decides who may register) and marks nothing as shared; once the whole check passed,
  it records every object that it visited as checked (a refused check records nothing).  The registries that share a
  value only to check it next pass `checked` False to `shareObject()` (`qore_share_object()` with `checked` false in
  C++), so that a refused value leaves no object that later host checks stop at.  A registration of trusted code that a
  sandbox governs checks in governed mode, which records only the governed bit there: later host checks walk such a
  value too, where the vouching share stopped them before.
- After the shared marks of a strict publication are set, a refusal of the walk of its reach other than an object
  that is not frozen (a busy lock, a limit) is raised as code 16 (`SANDBOX-REGISTRATION-ERROR`, the marks stay), not
  with the message of a refusal before the marks.
- The registries call it after they froze the value and before they store it:
  `Hl7v2SchemaRegistry::registerSchema()` and the `loadFile()` cache, and `EdifactSchemaRegistry::share()`; the type
  cache publishes the type and the `info` hash of `setOrReplaceType()` strictly instead (see the type cache below).  A
  refused value was frozen (the registry froze it first), but it is not stored; the remedy is to share the held object
  first, or not to hold it.
- The library's own types hold immutable values that a type cache entry reaches: the `Type` of a `QoreDataType`, the
  `TypedHash` of a `HashDeclDataType` and the `TimeZone` options of the date
  types.  `AbstractDataProviderType::freeze()` shares them with the type, when it marks the type as shared, through
  `shareHeldValues()` (a private method that a subclass holding another object overrides, calling its base class's
  method); sharing them also keeps restricted code from deleting them for the other callers.  A core class flag for
  immutable builtin classes (objects that count as frozen without being shared) was considered and left to a later
  version.
- An object below the root of the value is a leaf of the check walk (`QoreDetachedValueCheck::setCheckedLeaves()`) and
  of the strict refusals (`QorePublication::strict_reach`, collected by `qore_publication_strict_reach()`) only if it
  passed such a check before, and nothing that the check could miss changed since:
  `qore_object_private::setPublicationChecked()` sets the object's mark (`pub_checked`: the publication generation at
  which the check started, shifted left by one, with bit 0 for the stricter check of governed code) on every shared
  object that a whole `checkPublishedObjects()` visited, or that a strict `freezePublishedObjects()` reached, once the
  check passed; a refused check sets it on nothing, and neither does a check or strict publication of restricted code
  (`qore_caller_is_restricted()`, in `qore_publication_mark_checked()`): a tenant could otherwise make a shared object
  a leaf of the later checks of other code, also of the host's, and then call the class code of that object, which may
  add to it in an update scope what such a check would refuse (review of WIP33).
- A mark is valid only while the global publication generation (`qore_publication_generation`) is the one that it
  records (`qore_publication_mark_valid()`), so that one change makes every mark invalid: a leaf stands for the whole
  graph below it, and an object has no link to the objects that hold it.  A check that may mark
  (`QorePublicationCheckScope`; not one of restricted code, which marks nothing) reads the generation before it reads
  anything, raises `qore_publication_open_gen` to it, and marks with that value.  `qore_publication_note_change()`
  raises the generation by one (compare-and-swap) when `qore_publication_open_gen` equals it, read in that order,
  after:
  - an accepted write, merge or initializer store of a member of a shared object, with the object's write lock held
    (`qore_object_private::noteSharedChange()`, in the shared lvalue binds, `setValueStoreIntern()`, both
    `mergeImpl()`s and `initMember()`, which takes the lock only for an object that an earlier initializer
    shared; any code may write a shared object that is not registered: a governed tenant
    could otherwise add an object that is not frozen to a checked one, seat 2's B1);
  - a weak reference taken to a list or a hash (`qore_weak_holder()`, `qore_publication_note_weak_holder()`, after a
    fence): the container can then be changed in place, without a write of the members of its owner.
  A check that starts at the current generation after the writer read `qore_publication_open_gen` reads the object
  after the change (it takes the lock that the writer holds, or reads after its own fence); a check that started at a
  lower generation sets no valid mark.  The writer reads `qore_publication_open_gen` first: reading a check's mark
  or a count of running checks after the change instead left a window where a check marked the object and ended
  between the two reads (review of the delivery, H1).  The generation is raised at most once for each generation at
  which a check started, so that a loop of writes or weak references cannot use up the 31 bits of a mark (M1); a
  loop of checks of restricted code raises nothing.  A walk marks nothing (`markable()`) if it read
  something that can change without such a write: an object that was not shared when its members were read (with its
  lock held: a process constant, or an object that was written unshared and shared after the read), a list or a hash
  that a weak reference designates, a variable that a reference or a closure designates, or the values of the private
  data of a builtin class.  The generation is 64 bits, a mark keeps 31 of them, and marking stops for good above
  `QORE_PUB_GEN_MAX` (checks then walk everything: fails closed, never wraps).  A frozen object without a valid mark is
  walked, its members at
  every access level: `freeze()` and `shareObject()` check nothing that the object holds, so the rule "frozen before the
  publication" let a type frozen before its registration, a retry of a refused registration, or the public members of
  a frozen leaf (`getOptionValue("holder").v.inner.v = 1`, a lock that every caller could take) through unchecked
  (qore#8992, review of WIP23).  The internals of a frozen object (a `Mutex`, a cache) must therefore be frozen when
  it is first published: a shared REST schema object shares the `Regex` that it compiles in its update scope.
- Trusted code that shares an object (`SandboxManager::shareObject()`, `qore_share_object()`, `shareChecked()`) vouches
  for what it knows of it: the members that its own class declares (the class context of the caller of `shareObject()`,
  which must be a class of the object's hierarchy; for the C++ API, the builtin class whose method calls
  `qore_share_object()`, never the object's class, which can be a subclass that Qore code declares, and no class when
  no builtin method calls it); code that a sandbox governs vouches for nothing (`qore_caller_is_sandboxed()`), as the
  vouch makes the host's check skip the members (seat 2's S1).  It sets `WG_VOUCHED` and records the class in a table
  that only vouched objects enter (`setVouchedBy()`, removed when the object is destroyed; every class that vouches is
  added: `OpenApi3Schema` inherits both `AbstractObjectBase` and `AbstractRestSchemaValidator`, whose constructors both
  share it), never a publication-checked mark.  A write of a member that a vouching class declares by code of another
  class (or a merge or a write of an unknown member by code of another class) drops that class's vouch
  (`dropVouchesForWrite()`, from `noteSharedChange()`); the vouching class's own code keeps it, and the vouch then
  covers what it stores (the residual of the decision: the vouch covers the member for the object's life).  A check of
  code that no sandbox governs reads such an object below the root without the members that the vouching class declares
  (its normal and `private:internal` members, also transient ones, each decided by its declaring class in the member
  map, as the storage of a class also holds the members of the classes that it inherits with `private:internal` access;
  `getMemberValuesForCheck()` with `skip_cids`) and with every other member: a member that a subclass declares (set
  after the base class's constructor shared the object) and one that a base class declares (`LoggerWrapper`'s logger,
  which a constructor sets from its argument) are checked (review of the delivery: a vouch of the whole object hid
  both).  Private data of builtin classes is read by its rule.  Code that runs in no class of the object vouches for
  nothing.  A check of code that a sandbox governs reads every member until such a check accepted it.  The vouch covers
  the member slots for the object's life, also values that the vouching class's own code writes into them later or that
  a copy or deserialization sets (the `deserializeMembers()` of the REST schema classes); a write by code of another
  class (a public member of a shared object, such as `AbstractObjectBase.vendorExtensions`, written by any code) drops
  the vouch.  Documented at `shareObject()` as a rule for the classes that vouch.  Only code that may share objects
  (`qore_caller_may_share_objects()`) can share one, and only code that no sandbox governs and that is not restricted
  vouches (restricted code may share an object in an update scope, but records no vouch), so this vouches as the host
  vouches for the value that it publishes.  The values that a shared type shares as immutable
  (`Priv::share_immutable_values()`, `shareHeldValues()`: a `TimeZone`, `Regex`, `Type` or `TypedHash`) are shared
  without the vouch, as an object of a subclass of these classes can hold members of its own.  Without it, under the
  rule above, every host check that reached a shared REST document (`AbstractRestSchemaValidator` shares itself on
  construction from its own constructors, keeping its `type_build_lock` `Mutex` and type-build lists as
  `private:internal` members that only its update scopes change; its logger is a member of `LoggerWrapper` and is
  checked) was refused: the AWS Textract provider decorates the cached types of its live document, whose
  `SchemaObject`s refer to it weakly, and the walk follows weak references to objects (qore#9043).  A registry that
  freezes a value only to check it passes `checked` `False`: `AbstractDataProviderType::freeze()` and
  `AbstractDataField::freeze()` do, so the types and fields that a registration freezes are walked below the root, and
  the immutable builtin objects that they share (`shareHeldValues()`) are shared without the vouch too, as an object of
  a subclass of their classes can hold members of its own.  A publication's own marks (`QorePublication::share()`) set
  no bit.
- What a checked object's class adds later in an update scope, or any code adds to a shared object, makes the marks
  invalid (above), so the next check walks the object again.  The root of a checked value is always walked.
- A strict publication walks its reach before anything is marked (refusals there mark nothing) and again once the
  shared marks are set: the selected objects cannot be changed by governed code then, so a value changed between the
  walks that reaches an object that is not frozen is refused (code 15 of `qore_registration_raise()`), and the objects
  that were marked stay shared (fails closed).  The objects of the second walk are then recorded as checked, with the
  generation that the second walk started at.
- `AbstractDataProviderType::changeOptions()` checks the values given before the change (after sharing the immutable
  builtin objects among them), so that no caller of a registry gets an object that is not frozen from a shared type
  meanwhile, and checks the options again after the change (converted values), restoring them on a refusal.
- `LazySharedValue` commits do not publish strictly (no registry of the library sets publication classes).

## Errors

- `SANDBOX-REGISTRATION-ERROR`: admission, provenance (an object with sandbox provenance, of a class that sandboxed code
  declared, or code with origin restrictions), a value that cannot be checked, a lock that the thread holds itself,
  a stop by a limit or a cancellation, an object that is not frozen in a strict publication or the check of a
  published value (code 14, qore#8992)
- `SANDBOX-REGISTRATION-BUSY`: a lock that another thread holds (decision code 7; marking failures `QRMR_BUSY`,
  `QRMR_PRIVATE_DATA_BUSY`, `QRMR_CONCURRENT`); retryable.  The setters of the async I/O loggers
  (`qore_publish_async_io_logger()`) publish with `wait_locks` (`QorePublication::wait_locks`): for code that no
  sandbox governs, the walks then wait for the locks of objects and captured variables, as those of a registration
  do, because a logger's appenders are locked for each line that other threads log.  This cannot deadlock: no Qore
  code runs with such a lock held, except that of an iterator whose values a store puts into a list (qore#9672), and
  the setters hold none.  Locks of private data are only tried, as a class can hold one while it runs Qore code
  (qore#9880)

A refusal after the marking walk started leaves registered (possibly pending) marks on the publisher's objects: the
#7882 over-mark. Objects and call references that the publication refuses itself are never marked or followed, also
when they are attached to the value between the first check and the marking walk. A governed publication checks
before every mark. The host-mode marking walk (`qore_publication_host()`) runs with the `publication` flag of
`QoreRegisteredGraphMarker`, which applies the check's own tests of a value itself (not of what it holds; both allocate
nothing) before it goes on: `markObject()` applies `QoreDetachedValueCheck::objectPassesSelfTest()` (the test that
`checkObject()` makes) before it marks each object, and the walk applies
`QoreDetachedValueCheck::callReferencePassesSelfTest()` (the test that `checkCallReference()` makes) before it follows
each call reference to what it holds (captured values, its bound object or callback). A value that fails stops the walk
(`QRMR_NOT_DETACHED`) before it is marked or followed, and the publication is refused as by the check
(`SANDBOX-REGISTRATION-ERROR`; its message says that the objects marked before stay registered), so a refused
publication never marks a sandbox's object, nor anything that only such an object or call reference holds, whatever
stops the walk (a refusal, a busy lock or a stop). Marks are never reverted: the objects that the walk marked before it
stopped stay marked (registered, never shared: the #7882 over-mark), as does an object that an earlier registration
marked, because another thread can rely on a registered mark as soon as it is set (a host marking walk does not read
the contents of a registered object that is done).

## LazySharedValue (`lib/QoreLazyShared.cpp`)

`QoreLazySharedValue::setPublicationClasses()` stores the class IDs (an empty list turns the publication off) in `QoreLazySharedBase::publication_cids` under the
build lock, refused (`LAZYSHAREDVALUE-PUBLICATION-ERROR`) once the value is built or being built, so a build reads them
without the lock. In `getIntern()`, the process-shared commit (`build_cap`) runs the publication after
`lazy_shared_check_value()` and before the value is stored; a refusal takes the failed-build path (nothing stored, the
next caller builds again). Private objects never publish. Setting the classes is refused to restricted code and code
under an isolation domain; the classes are set only once (`publication_set`), and for a value that host code created
(`created_by_host`) only host code sets them, so governed code that holds the value cannot turn the freeze off or
change the classes, also not after a refused or busy commit; for a value that governed code created
(`created_by_sandboxed`) only the code of the creating Program (`creator_pgm_id`) sets them, so trusted code of another
Program cannot set them first and lock the creator out.

## Pause after a failed build (`lib/QoreLazyShared.cpp`)

The lazy values and maps of library code are shared by the process, and a build that fails is repeated by the next
caller. So that the code of a sandbox cannot have trusted code run such a build as often as it calls, `getIntern()`
keeps the error code and the description of a failed process-shared build in `QoreLazySharedBase::failures`
(`keepFailure()`) and raises them again to callers that a sandbox governs (`qore_caller_is_sandboxed()`) until the pause
ends (`raiseKeptFailure()`): 1 second, doubled by each failure that follows, at most 10 seconds. The host always builds.
Errors that the state of the calling code can cause (`lazy_shared_failure_of_caller()`: interrupts, limits, cycles,
busy locks; and a walk of the build that the caller's state stopped, of the check of the value, of its publication or
of the builder itself, which `qore_value_check_stops()` counts, as its error has the code of a refusal) are not kept,
so one tenant's limit never pauses the others. A builder that turns such an error into one of its own hides the cause,
so it lets them through.

The callers of a map give the keys, and the memory of the kept failures is charged to no sandbox, so it is limited: at
most 256 failures (the one whose pause ends first makes room), the digest of a key of more than 64 bytes, 128 bytes of
the error code and 1024 of the description. A build that succeeds removes the failure, and a new failure removes those
whose pause ended 10 seconds ago or earlier (until then, the next failure of the key doubles its pause). The
description tells neither when the build failed nor when the pause ends, which would tell one tenant about the calls of
another (qore#7002).

## Obligation of trusted code

The freeze applies to the value given. Trusted code that attaches a child to a published, process-wide parent calls
`freezePublishedObjects(child, class_paths)` first and attaches only after it succeeded. This is not enforced: a host
attach marks the child registered (existing #7882 marking), not shared. An automatic freeze would need the selected
classes stored on the parent.

The class code of a published object changes it afterwards only in an update scope
(`SandboxManager::updateSharedObject()`, `qore_update_shared_object()`), whose update computes the new state from the
object itself, never from data that a caller gives; every scope of the library and the standard modules is listed
with the class of what it writes and checked by `examples/test/runner/test_shared_update_scopes.py` (see
`design/shared-update-scopes.md`).

Only a shared object gets an update scope (qore#8934).  A registered object is not shared when restricted code
created it and host code registered it, or when host code created it without sharing it (a DataProvider type that is
not frozen yet, which a registration reached through the graph of another value).  Its class code writes its caches
without a scope, so code that a sandbox governs, including the object's own methods when its Program is the
restricted one, writes them with the checks of a registered object: a cache that would hold an object that no
registration accepted is refused, and code under an isolation domain cannot write any cache of the object.
DataProvider (`Priv::write_unshared_cache()`) skips a write that is refused, as its caches only save work: the caller
uses what it computed.  `freeze()` of a type or field is not a cache, as its flag guards the object against changes:
when code under an isolation domain cannot set it, a type or field that already has it (one that host code created)
is left as it is, and one that does not is refused with `SANDBOX-REGISTRATION-ERROR`.  The schema modules
(`update_shared_cache()` in OpenApi3, Swagger and RestSchemaValidator) refuse it with `SANDBOX-REGISTRATION-ERROR`
(fails closed), naming the only remedies that work: create the document with code that is not restricted (and that
does not act for restricted code), which the module shares, or do not register it.  Sharing such a document
afterwards does not help (its schema objects stay unshared and its methods run as the restricted Program), and
`freezePublishedObjects()` refuses an object with the provenance of a sandbox.

## Data provider and REST schema registries

The process-wide data provider type cache, action catalog and REST codec registry publish the data provider types,
fields and schema objects they hold. A codec replacement becomes visible after publication succeeds. The action
catalog sets publication classes on its process-shared lazy values when it creates them. Private lazy values keep
their existing ownership.

The cache and catalog use `SandboxManager::checkPublication()` to validate inputs before calling provider methods.
They publish the graph retained by the successful registration, including derived field types and the result of an
action's output-type factory. The catalog reserves the application during publication and releases its catalog mutex
for the walk. Readers can continue to read the previous entry. A failed deferred publication follows the callback's
existing retry rules. A governed first reader requests resolution on the trusted catalog worker. The action that
a `get_dynamic_options` callback completes (`checkAppActionOptions()`) is published and stored only for a caller that
no sandbox governs, and only if the catalog still holds the action that the callback completed (qore#8803); a governed
caller gets the completed action for itself, and the callback stays registered.

### Publication once per action set (qore#6947)

`DataProviderActionCatalog::registerActions()` registers a list of actions (a `RestSchemaActionSet` and the
hand-written and event actions of its module) with one publication walk for the list instead of one per action:

- the whole list is checked (`checkPublication()`) before `prepareAction()` validates it. Outside a deferred
  initialization the admission check (`checkRegistrationAdmission(..., publication=True)`) makes that check; in a
  deferred initialization that trusted code registered (`Priv::_trusted_deferred_init`) or in an already-checked
  registration the admission check returns at once, and `registerActions()` makes it itself. It must:
  `prepareAction()` calls `get_options`, `get_output_type` and `get_dynamic_options` at once for code that a sandbox
  governs (and the first two when there is no catalog worker), and a deferred initialization can run a value
  that a governed Program passed to library code; the check refuses a closure that runs the code of a sandboxed Program
  before it is called (the qore#7745 rule).
- a duplicated action of the list is refused (`ACTION-ERROR`) before anything is registered.
- the list is registered all or nothing, also when it spans several apps, in three steps: (1) under the catalog lock,
  the destination checks of every app (the app exists, an action class is allowed, no conflict with a registered
  action; an equal registered action only adds the module as an owner); (2) one `publishAppsForCatalog()` of
  everything that the list adds, which reserves every app of the list (`publishing{app}`) and releases the lock for
  the walk: the walk checks all of it before it marks anything, so a refusal that its check finds (a value, a busy
  lock, a stop, a limit) marks nothing; other writers of the apps wait for the reservation, so the checks of (1) still
  hold after the walk, and the reservations end only when the publishing thread holds the lock again; (3) the stores,
  which are hash and list assignments under the lock that run no code of a caller, so that they cannot fail, and run
  with the cancellation of the thread deferred (`defer_thread_cancel()`), so that an interrupt cannot stop them
  halfway. A store can drop the catalog's last reference to a value (an action that a stopped run of the same deferred
  initialization registered and that the list replaces, the pending registration of an action, a retained failure),
  whose destructors would then run code in the middle of the stores: the stores keep these values until the lock is
  released (see "Values released after the catalog lock" below); an exception that such a destructor raises is raised
  to the caller then, with the list registered. A refusal in (1) or (2) leaves nothing of the list
  registered for any app. A walk refused after it started to mark leaves marked values that nothing stores, as a
  refused output-type batch does: a busy lock, a stop (cancellation, interrupt or limit) or the node limit met by the
  marking walk, a value attached meanwhile that the marking walk refuses, or a change made meanwhile
  that the last check walk finds.
- `waitForPublications()` waits until no publication reserves any app of the list before (1), and checks the list
  again from its start after each wait (each wait releases the lock, and an app before or after the one waited for
  can be reserved meanwhile); a list is reserved only as a whole, under the lock, so that two registrations of lists
  that share apps cannot wait for each other.

#### Values released after the catalog lock

The catalog can hold the last reference to a value that code of a caller created: a pending registration's closure,
the exception argument of a retained initialization failure, an action with its types and callbacks, a lazy value's
builder.  A destructor of an object that such a value holds runs the code of its class; while the catalog lock is
held, it could not use the catalog (the lock is not recursive: it would get `LOCK-ERROR`), and an exception that it
raised would stop a change halfway (`registerAction()` lost an action that way: the pending registration was removed
and the action not stored).  So a change made under the lock that removes or replaces such a value passes it to
`DataProviderActionCatalog::keepUntilUnlocked()`, which keeps it in a thread-local list (`Priv::_catalog_released`);
the section that releases the lock (the `DataProviderCatalogLock` guard, or `unlockCatalog()`) releases the list after
it has released the lock and delivered its changes, also when the delivery raises an exception.  The section of a
group of a publication batch (`publishBatchGroup()`, which runs in the owner's `runPublication()`) leaves the delivery
and the list to `runOutsideOwnerLock()`, which runs them after `runPublication()` has returned or raised an
exception, so that no catalog change listener and no destructor of a kept value runs with the owner's type build
lock held (a listener that waited for a type build of the schema in another thread would wait for the publishing
thread).  Only a thread that holds the lock keeps values (`keepUntilUnlocked()` asserts it).
A section entered with the lock already held leaves
the values to the section that holds it.  An exception that such a destructor raises is raised to the caller of the
section, with the change made.  A section that releases the lock in its middle and takes it again
(`waitForPublication()` around its wait, `publishAppsForCatalog()` around its walk) keeps its values in the list
meanwhile; a section that the same thread starts and ends there would release them early, without the lock and in the
middle of the outer change.  No code of a caller runs there, except the debug builds' test hooks
(`dbgSetPublicationHooks()`).  The values kept:

- `recordActionRegistration()`: the pending registration of the action; `clearSuccessfulInitializationState()`: the
  retained failure; `replaceAction()`: the replaced action, its scheme list and resolved callback (so
  `registerAction()` and `registerActions()` both);
- `reportInitializationFailure()` and `recordDeferredFailure()`: the failure that a new one replaces;
- `registerApp()`: the pending registration of the app and the generic API call action that an opt-out removes;
- `deregisterDynamicApp()`, `deregisterFailedApp()` and `deregisterAppIntern()`: everything of the app that holds such values (its pending
  registrations, deferred initializations, actions, failures, resolved callbacks, scheme list);
- `publishDynamicOptions()` (for `checkAppActionOptions()`) and `publishDeferredValue()`: the action that the resolved
  one replaces, a callback resolved before and the scheme list (`replaceSchemeAction()`).

Two other locks follow the same rule with a local declared before the lock (a local is released after the ones
declared after it): `removeLazyValue()` (the lazy value, under `lazy_worker_lck`) and `endListenerCall()` (a listener
failure dropped from the retained ones, under `listener_lck`).  The other removals under the catalog locks remove
flags, counters, names or weak references, or take the value into a local that outlives the lock (`runGated()` runs
the pending registrations that it removes outside the catalog lock; `runOnWorker()` reads its result before it
removes it).

`resolveOutputTypes()` calls the callbacks of the pending output types without the catalog lock, then publishes the
results of each app in one walk:

- with more than one callback to call, each callback runs with a thread-local publication batch of its own
  (`_dp_pub_batch`, module-private); `DataProvider::deferPublishedObject(value, commit, owner)` adds a value, the
  commit that stores it and the owner whose writers the walk must exclude there
  (`RestSchemaActionOperation::getResponseValues()` defers its built response type, with its schema as the owner,
  when the operation is shared and registered) and returns `False` with no batch, in a nested resolution without a
  batch of its own (the batch is removed while its callbacks run), and for sandboxed callers: the caller then
  publishes the value itself. A resolution in a thread that holds an owner lock (`DataProvider::holdsSchemaLock()`:
  a thread-local count that `runTypeBuild()` and `runPublication()` keep through the private
  `PublishedSchemaObject::runWithSchemaLock()`, whose record ends with its call; code that a sandbox governs cannot
  call it, so it can neither add nor end a record) collects no batch.
- the build lock across the publication (`publishAppBatch()`): the values of an app are published in groups, one walk
  each: first those of the actions whose deferred values name no owner, then one group per owner (an action goes with
  the owner of its first deferred value). A group with an owner is walked in
  `PublishedSchemaObject::runPublication()` of the owner, which `AbstractRestSchemaValidator` overrides to hold the
  schema's `type_build_lock` (`OpenApi3Schema` and `SwaggerSchema` inherit `PublishedSchemaObject` also through
  their object base class, which comes first in the method lookup, so each overrides `runPublication()` to call
  `AbstractRestSchemaValidator::runPublication()`): every type build of the schema writes its caches, and those of its
  schema objects, with
  that lock held (`runTypeBuild()`), so a type build of another thread, also one that does not go through the
  catalog (`RestSchemaActionOperation::processResponse()`, `RestSchemaActionDataProvider::getResponseTypeImpl()`),
  waits for the walk instead of holding a member lock that the walk's try-lock finds (`SANDBOX-REGISTRATION-BUSY`).
  Lock order: build lock -> catalog `lck` -> app reservation (`publishing{app}`) and `Priv::_catalog_released`; the
  build lock is taken without `lck` held, and no code that holds `lck` takes a build lock (the catalog runs no type
  or schema code under `lck`; the sites are listed in the handoff of #6947). A thread never holds two build locks for
  a publication: `runPublication()` raises `SCHEMA-LOCK-ERROR` in a thread that holds another schema's lock, which
  cannot happen through the catalog (no batch in a type build), as nested type builds can take two schemas' locks in
  either order. A value whose graph reaches a second schema is walked with the owner's lock only. The batch tests
  owners and output types with `exists`: the boolean value of an object is read with its member lock, which a writer
  holds.
- the wait for the build lock: a type build of the schema in another thread (an action run that builds a type of the
  schema, a reader of another app) waits while a group's walk and commits run, which the walk bounds limit (the
  first read of the Exa, Github, Stripe and MistralAi sets, 348 actions, held it 25 to 293 ms in a Release build on
  one host; the hold grows with the load of the host and the size of the values). It
  is a wait at the first read: a resolution publishes the pending actions of an app in one batch, in which each
  schema's group holds its lock once. A later batch takes the lock again only for the actions still pending then:
  actions registered later (a lazily loaded module, a new `registerActions()`), actions that a callback registered
  during the resolution (its next round), the actions of another app whose values the schema owns, and actions left
  pending by a stopped walk. Its walk also reads the shared parts of the schema that its values reach again (the
  publication check does not stop at objects already shared). An app read action by action (`getAction()`) publishes
  each output type alone, without a batch and without the build lock.
- the output types of an app are stored only once all its walks have succeeded, by the last walk, whose commits run
  with its lock still held and without `lck`; the commits of the groups before it run after it, each with the lock of
  its own owner. The apps are published one after the other, each completely: an app published before one whose walk
  is stopped or busy keeps its stored output types and commits.
- only the values of an action that still has the callback (not resolved, removed or replaced while it ran) go into
  the app's batch: its output type and its deferred values, which the output type need not reach. An app with one
  output type and no deferred value is published by `publishDeferredValue()` alone.
- the commits of the included actions run after the batch was published, outside the catalog lock (the commit takes
  the schema's build lock, which its group already holds). An action that the batch did not include commits nothing,
  and its output type is published by `publishDeferredValue()`.
- a refused batch (`DATA-PROVIDER-REGISTRATION-DENIED`) falls back to one publication per output type, so that only
  the refused actions record failures; nothing deferred is committed, and the shared objects stay pending. A stopped
  walk (`TransientFailures`: interrupt, cancellation, limit) and `SANDBOX-REGISTRATION-BUSY` are raised: the actions
  stay pending for the next reader.

Tests of the build lock across the publication: `examples/test/qlib/RestSchemaActions/PublicationBuildLock.qtest`
(a type build that holds the schema's member lock while the batch walks it, held with the debug builtin
`dbg_object_with_write_lock()`, which DEBUG builds only have; a type build of the action's data provider started
during the walk waits for it and gets the committed type; the lock released after a busy walk, a refused value and
a cancellation; an app published before a busy one stays stored; the order of the owners' walks and commits, ordered
with `DataProviderActionCatalog::dbgSetPublicationOwnerHook()`; no owner walk in a type build of another schema).

Tests: `examples/test/qlib/DataProvider/ActionPublicationBatch.qtest` (with the multi-app cases: a conflicting
action, a refused publication, direct and deferred; writers in other threads during the walk of a list, and a list
that waits for two reservations, ordered with the debug hooks `DataProviderActionCatalog::dbgSetPublicationHooks()`
and `dbg_registration_check_hook()`; the catalog's test hooks (`dbgSetPublicationHooks()`,
`dbgSetTrustedDeferredHostStart()`, `runWithCatalogLock()`) refuse code that a sandbox governs; values
released after the catalog lock: a replaced action, a pending registration and a retained failure whose destructors
use the catalog and raise, in `registerAction()`, `registerActions()`, a deregistration, a replaced failure, a
replaced output-type failure and an app registered over its pending registration; a lazy value removed by the
rollback of a failed module load, released after the lock of the lazy values),
`examples/test/qlib/RestSchemaActions/PublishedObjectsFu3.qtest` (walk counts).

### REST schema type builds

A type build on a published REST schema holds the schema's build lock while resolving nested fields and recursive
references. When the caller cannot publish, the transaction restores its cache writes before returning the private
result. A later host build starts with the original cache and publishes its own response type.

The types that such a build wrote are frozen and kept for the caller's next builds, in an object of the per-Program
cache (`AbstractRestSchemaValidator::keepCallerTypes()`). The cache is read and written before the build lock is taken,
and types that are not used any more are released after it is released: both can run a destructor of the caller's code,
which would otherwise hold up every other user of the schema. For the same reason a build inside the build of another
schema uses no kept types. A publication of types of the schema by trusted code makes the kept types unused, as a type
built from both would have two objects for one schema object.

The kept types are charged to the memory limit of the sandbox that built them, whose code cannot release them.
`limitCallerTypes()` therefore keeps at most `CallerTypesMax` types and fields for one caller, counted over all schemas
and reduced to an estimated tenth of the smallest memory limit that the call is charged to
(`SandboxManager::getThreadMemoryLimit()`), and releases those of the schema that the caller used first. The list of a
caller's schemas counts the changes, and a complete pass records the change that it covers: after an interrupted pass,
or if another thread adds types during one, the next build of the caller enforces the limit. The list refers to the
types and the schemas weakly and reads the number of the types from the types themselves, so an interrupted update
cannot leave a wrong total behind.

## DataProvider's factories, types and type cache (qore#8245)

`DataProvider::registerFactory()` publishes the factory with the factory, type and field classes, and the type cache
publishes each type that an entry of the process-wide cache stores (`DataProviderTypeEntry::freezeShared()`, used by
`setType()` and `setOrReplaceType()`, which also publishes the entry's free-form information) with the type and field
classes; both go through `DataProviderSandboxState::publish()`, before the registry stores the value. The admission
check before it, `DataProviderSandboxState::checkPublicationOf()`, is `checkRegistrationOf()` without its exception
for a deferred initialization of trusted code: the publication decides with the admission of the calling code.
The process-wide type cache checks a type (and its information) before it runs any code of the type
(`checkSharedCandidate()`, `DataProviderSandboxState::checkPublishable()`; `DataProvider::registerType()` makes the
same check first; #6947), and publishes it on the new entry after the type got its path and the entries of its path
were created.  The tests pin the outcome, not the order: a publication that fails on the entry takes both back, so the
cache looks the same whichever walk refuses (`busyDepthTest` in
`examples/test/qlib/DataProvider/PublishedRegistries.qtest` makes each walk of each publication call of a registration
busy).

- **No retry.** The registries publish a value before any other thread can reach it through them, and hold no lock
  that the publication waits for, so `SANDBOX-REGISTRATION-BUSY` means that the value is in use elsewhere; it fails
  the registration with `DATA-PROVIDER-REGISTRATION-DENIED` (whose message gives the cause), and nothing is stored.
- **The type cache.** The process-wide `DataProviderTypeCache` and its `DataProviderTypeEntry` objects are not frozen:
  trusted code keeps changing them. Trusted code marks them as shared objects (`SandboxManager::shareObject()`) when it
  creates them (the cache's constructor, `markShared()`, `newChild()`, and the constructor of the entry of a field), so
  that restricted code cannot change, delete, copy or serialize them, also through their own methods; the type and the
  free-form information that an entry stores are published at the store, with the type classes
  (`DataProviderSandboxState::TypeClasses`), strictly (qore#8992): an object of another class in the type or the
  free-form information must be frozen already, or the registration is refused (`DATA-PROVIDER-REGISTRATION-DENIED`,
  whose message gives the `SANDBOX-REGISTRATION-ERROR` of the publication), and nothing is stored.  The types and fields
  that the information holds are frozen first (`DataProviderTypeEntry::freezeInfoTypes()`, with
  `Priv::freeze_for_shared()`, as the type itself), so that they share the immutable values that they hold
  (`shareHeldValues()`), which the publication does not freeze, as they are not types or fields.  The data provider
  factory registry (`DataProvider::registerFactory()`) and the setters of the async I/O loggers still publish without
  the strict check or a check of the value: an object of another class that a factory or a logger reaches is
  registered, not frozen (an open gap of qore#8992).  The inventory class of the DataProvider type cache is
  `shared-trusted-mutable`, which `test_process_wide_registry_inventory.py` enforces (`share` lines).
- **Atomic registration.** A refused publication, like any other failure in `setType()` or `setOrReplaceType()`,
  leaves the cache as it was (qore#8950): the cache sets the type on a new entry for the path that is not attached
  (`DataProviderTypeCache::newPathEntry()`), and only once the type is accepted does it store it on the entry that the
  cache has at the path (`DataProviderTypeEntryPrivate::commitType()`, `commitReplaceType()`: the type, its lock, ID,
  information and the entries of its fields, after the entry's checks) or attach the new entry with the entries that
  its path needs (`attachPathEntry()`).  An entry computes everything that can fail before it changes: the entries of
  the type's fields first, then the publication, so that a type whose fields fail is not published.  So a refusal
  leaves no intermediate entry that would hide the path from its type loader.  The code of the type (`getName()`,
  `getFields()`, `freeze()`) runs once, on the new detached entry, outside the cache's lock unless the calling thread
  already holds the write lock (qore#9071), so concurrent cache operations are not stalled and type code can call back
  into the cache on the same thread or on another thread without deadlocking; nothing of the cache is resolved before
  it and used after it: the path is resolved and committed atomically under the write lock afterwards, with no code
  running in between, also when the entry refuses it (the refusal names the type's name read before its code ran and
  the class of the entry's type).  An entry that has
  another type, or a locked one, refuses a type before any code of the type runs, and a refusal calls no method of
  either type: the name of the type that is set (`getName()`) is read once, first, and the refusal names it and the
  class of the entry's type (`DataProviderTypeEntryPrivate::canSetType()`); a type that its own code made the
  cache refuse (it set a type at the path) stays published, which is harmless, as only trusted code stores types in
  the process-wide cache and the type is not in it.  The size and the path and ID indexes of the cache list exactly
  the types of its tree: a replacement removes the replaced type's ID, and the removal of a typed entry removes the
  types of the entries below it.  The rollback of a registration of a module whose initialization fails
  (`rollbackRegistration()`, qore#8961) removes the type and, from its entry up, the entries that the registration
  created while they hold nothing; `ImplicitModuleTransaction` undoes the registrations in reverse order in both
  `rollback()` and `destructor()`, running every rollback closure even if one throws and raising the first exception
  afterwards (qore#9071).  An entry that still holds something is marked (`DataProviderTypeEntry::orphan`) and removed once its last
  child goes (by a rollback, also one on another thread, or a removal of a type), unless a registration accepted
  since uses it, which takes it over; the marked entries that a registration takes over are, like its path, resolved
  only after the code of its type ran (`getPathOrphans()`), as that code can roll back or make registrations.
- **Changes through entries.** An entry of a type cache (its root and the entries below it) holds the cache with a
  weak reference (`DataProviderTypeEntry::type_cache`, set by `DataProviderTypeEntryPrivate::link()` when the cache
  attaches the entry and inherited by the children that the entry creates), so it does not keep the cache: a cache and
  its entries are destroyed when the last reference to the cache goes, and the cache's destructor detaches the entries
  that code still holds.  Every change of such an entry is made by the cache, under its write lock, which is taken in
  the same order as by a registration (no lock of the entry is held): `setType()`, `setOrReplaceType()`,
  `removeChild()`, `clear()` and `lockAll()` (`DataProviderTypeCache::setEntryTypeIntern()` and the other `*Intern()`
  methods), and `lock()`, `addChild()` and `getCreateChild()` (`changeEntryIntern()`, which runs the entry's own
  change under the lock, so that a child is created and attached while no removal of its parent can run).  A type is
  set as `registerType()` or `registerOrReplaceType()` sets it for the entry's path: a type registered at another path
  is refused (`TYPE-ARG-ERROR`), the type gets the entry's path, and it is indexed; it is not recorded for the
  rollback of a module's registrations (`ImplicitModuleTransaction`), which only `registerType()` with its rollback
  flag does.  A removed or cleared type leaves the size and the indexes with the entries below it, which are detached.
  `lockAll()` and `lock()` change no index; they hold the lock so that no registration or removal runs at the same
  time.  The cache checks under its lock that the entry is still attached, and again after the code of the type ran:
  an entry that another thread or that code detached is changed alone, as an entry that is not in a cache is.
  `lock()`, `addChild()` and `getCreateChild()` make their change under the lock also for an entry detached since the
  caller read its cache: its link was cleared under the lock when it was detached, so it makes the change as an entry
  in no cache does.  A call that the cache refuses because another thread is destroying it (`OBJECT-ALREADY-DELETED`
  before the call entered it, `DataProviderTypeCache::route()`) also changes the entry alone.  A deserialized cache
  attaches its entries (`deserializeMembers()`), and a copy of a cache (`copy()`) has copies of the entries, attached
  to it, and its own indexes and lock, as a copy of an entry is an entry in no cache with copies of the entries below
  it; the entries are copied under the read lock of the cache of the entry (`readEntryIntern()`), and keep the mark of
  an entry that a rolled-back registration left, so that the copy of a cache removes it as the cache does; as a class
  that declares `copy()` gives sandboxed code a copy of a shared object (qore#7667), both refuse a copy of the
  process-wide cache or of its entries first with the library's rule for a copy of a shared object
  (`DataProviderTypeEntryPrivate::checkSharedCopy()`, `SHARED-OBJECT-ERROR`): restricted code is refused
  (`SandboxManager::isRestricted() || !SandboxManager::createsSharedObjects()`, the pair of `HttpServer`'s
  `checkAnyOwner()`: the second also classifies the code of a Program that is restricted for good with no restricting
  sandbox, qore#7737, and the first fails closed when a sandbox cannot be resolved), and code that a trusted
  (governed) sandbox governs gets a copy, which is not shared.  A removal through the cache of an attribute of a type
  (the entry of a field) is refused before the cache changes.  As a change through an entry takes the write lock, it
  waits while another thread holds the lock (such as a concurrent registration commit or a type loader that
  `getTypeImpl()` runs with the lock held), and a thread that holds the read lock gets `LOCK-ERROR`, as
  `registerType()` does: code that holds the lock must not wait for a thread that makes such a change.
- **Deferred registrations.** No registration of trusted code runs on the thread of a reader that a sandbox governs
  or that is restricted, so dropping the exception for a deferred initialization from the factory and type checks
  needs no new capability:
  - a deferred registration is stored only when the catalog has a worker and no sandbox governs the registrar
    (`registerPendingApp()`, `registerPendingAppAction()`, `registerLazyAppActions()`); otherwise it runs when it is
    registered, on the registrar's thread (`runInitNow()`: detached for a governed registrar, which is then admitted
    by the governed rules), and a restricted registrar is refused by the value-aware check before anything runs;
  - so every stored registration has `governed: False`, and `initPending()` runs only the governed ones
    (`RunGoverned`) on the own thread of a reader that may not publish what it builds (`initPending()` with
    `mayPublishBuiltValue()`: `DataProviderSandboxState::mayPublishShared()` for a caller whose own code nothing
    restricts, qore#8804): none; the trusted
    ones go to a catalog worker (`runOnWorker()`), a thread that no sandbox governs, where they are admitted as trusted
    code and what they create has the provenance of trusted code.  A reader may not publish what it builds when a
    sandbox governs it (`SandboxManager::isSandboxed()`), when it may not change a process-wide registry
    (`DataProviderSandboxState::mayRegisterShared()`, `SandboxManager::isProcessWideRegistrationAllowedFor()`: also a
    restricted reader, and one that acts for restricted code), and when its creations record restrictions of any
    functional domain (`SandboxManager::recordsCreationProvenance()`), as those of host code that a sandboxed reader
    calls do: on its own thread the objects that the registration created would record the reader's sandbox (their
    creation origin), their publication would be refused, and the app would fail for every caller.  A reader whose own
    code is restricted, also only with parse options (`SandboxManager::isCallerRestricted(-1)`), records nothing, but
    waits for the worker as well, as what trusted code registered must not run with its restrictions; the host's code
    that it calls runs them itself.  `SandboxManager::isCallChainFreeOfRestrictedCode()` does not serve: it is False
    also for trusted code on a thread whose origin no host attestation captured, and in a module's
    initialization, so trusted readers there would be sent to the worker, and refused in a module load;
  - the reader waits for the worker's job (`runOnWorker()`); a reader that is loading a module cannot wait (the module
    cannot be loaded by another thread meanwhile) and is refused with `DATA-PROVIDER-LAZY-INIT-ERROR`, and the
    registration stays pending for the next reader;
  - the registrations of an app take one worker at a time (`lazy_app_jobs`).  A reader whose app has a job already
    waits for the end of this job (`waitForAppJob()`), and one whose app another thread initializes waits for that
    thread (`waitForInit()`), both on its own thread.  It then looks again at what is pending, and does not get an
    error of the job, which belongs to the job's reader.  Both waits are recorded in `init_waits`.  A reader that must
    not wait for the job, as the job waits for the reader's thread or needs a worker that does, has a job of its own,
    which is not recorded for the app.  A worker that takes a job for which neither its own reader nor another reader
    of the app waits drops it, in the step in which it would claim it (`claimJob()`): the registrations stay pending.
    Four workers run at most, so four apps whose registrations take long, or wait for a further one, delay the other
    readers and the deliveries of catalog changes;
  - code that may not publish what it builds and that a worker's registration or callback calls is a reader as any
    other, although it is on the worker's thread (qore#8407, qore#8970).  It does not queue its job, which could wait
    for this worker: `runOnWorker()` starts a host thread for this job only (`startHostThread()`), which no sandbox governs and
    which runs it as a worker does.  The host thread's ID (`lazy_job_running`) and then the reader's wait for the job
    (`init_waits`) are recorded after the thread started and before it gets the job, so that the cycle checks
    (`waitReaches()`, `jobWaitsFor()`) never see a wait for a job that no thread runs, and find the host thread by
    its job also when the reader ended its wait.  If the thread cannot start, the reader gets
    `DATA-PROVIDER-LAZY-INIT-ERROR` and the registration stays pending.  The host thread is not ended with the wait
    of its reader, so a reader has at most one (`lazy_host_jobs`): it waits for the end of the earlier job first, a wait
    that is checked and recorded in one step with `init_lck` held, as the other waits are.  If the earlier job waits for
    the reader, the reader is refused with `SHARED-INIT-CYCLE`; if the job starts to wait later, its own check finds the
    reader's wait.  The reader is not its thread: the thread keeps the ID of the unfinished job (`_host_job`) only while
    it runs the same job, or its outermost initialization, read of a lazy value or run of the static initializers.  What
    the thread runs afterwards, and another thread that gets its TID, do not wait for that job;
  - a worker that ends can leave only workers that wait for the reader of a queued job, as each of them waited because
    the one that ended could have run it.  `settleBlockedJobs()` looks for such jobs after the worker was removed, and
    starts another worker for them.  If none can start, it withdraws the job from the workers, and the reader has a host
    thread run it.  It reads the waits and handles the jobs in two steps, as `init_lck` and `lazy_worker_lck` are never
    held together, and a worker can get free or start between them.  So each job is claimed once, with `lazy_worker_lck`
    held: by the worker that took it from the queue (`claimJob()`), by the withdrawal, or by `settleLazyJobs()` when no
    worker is left.  A worker drops the queue entry of a withdrawn job (`lazy_jobs_withdrawn`).  The job keeps its ID
    and its output types until the host thread has ended, so that no other job attempts them; they are released if no
    host thread runs it, as when the reader has ended its wait.  From the withdrawal until the host thread has started,
    the reader is recorded as the thread that runs the job, so that a wait of another reader for these types leads to
    it, also while it waits for an earlier job of its own on a host thread;
  - nothing sticks because of the reader: a registration that fails by itself fails as it does for every reader (as
    before #8245: it is removed, and its error is retained, see `reportInitializationFailure()` and
    `getInitializationFailures()`), as the worker runs it as trusted code; a transient failure (the reader's thread
    stopped) is restored for the next reader as before.  So is a registration that ends with the error of a read that
    it made, for which no worker and no host thread could run the job: `runOnWorker()` marks the error on its thread
    (`_no_worker`), a job passes the mark on with its result, and `runRegistration()` compares it with the error that
    the registration ended with.  A request runs such a registration once (`leaveOut()`), and the next one again;
  - `doInitIntern()` is reached only from `doInit()`, `doLazyInit()` and the registration-time `runInitNow()` paths,
    and `doInit()` / `doLazyInit()` only from those paths and `runGated()`, which only `runPending()` calls (from
    `initPending()` and from the worker).
  Should a trusted registration still run on a restricted thread, its factories and types are refused, never
  published as trusted, and a type that the type cache would store unpublished (its code cannot create shared
  objects) is refused (`DataProviderTypeEntry::freezeShared()`).

- **What a trusted deferred initialization may reach.** A deferred initialization that code without restrictions and
  without a sandbox registers (the four catalog registrations and `registerPendingScheme()`) runs later as that code.
  Two rules keep restricted code from getting its rights through it:
  - *Registration.* `DataProviderSandboxState::checkTrustedInitialization()` (and the scheme cache's own copy) refuses
    the initialization if `SandboxManager::checkUnrestrictedOrigin()` refuses it. That check is a walk of its own
    (`QoreDetachedValueCheck::setRestrictedOrigin()`), not the publication's walk with its first refusal's cause. It
    refuses any value whose origin is restricted, wherever it reaches it: the restrictions of the creating, declaring
    or running code, including the creator of a sandboxed Program, which keeps them in its parse options; and the
    provenance of restricted code. The provenance of a sandbox is accepted (qore#6843). The walk also follows what
    a publication of host code skips: references and weak containers, the contents of a Queue, the bound objects of
    closures and method references. It fails closed on a limit, a stop, a held lock, and data it cannot read. The
    private data of a builtin class with no rule is accepted only if the class holds no values
    (`qore_private_data_holds_no_values()`: `EventNotifier`, `SandboxManager`, the string iterators, ...); any other
    such class (list and hash iterators, wrapping streams, `Socket`, the poll operations, ...) is refused, except
    `Program`, which is judged by its own restricting parse options: its values are global state, which the walk
    does not follow, like static variables.
  - *Run.* The trusted flags (`inTrustedDeferredInit()`, `ConnectionSchemeCache::trustedSchemeInit()`) cover only
    code that is not the code of a sandboxed Program (`SandboxManager::isCallingCodeSandboxed()`, the nearest
    non-module caller's Program, not the thread: a trusted init can run on a sandboxed reader's thread) and that is not
    restricted. Code of a sandboxed or restricted Program that the
    initialization calls is checked as itself, and registers nothing it could not register itself. This also covers
    code that the first rule cannot see, such as code reached through a static or global variable.

  Only such trusted code may also attribute a pending app to a module other than its own (`module_context` of
  `registerPendingApp()`, `checkModuleContext()`). The module an app is attributed to owns it, and for an app with
  uncontrolled external I/O that module is marked as uncontrolled.  The exception is an app that is registered with
  the claim that its module refuses it itself (`refused_by_module` of `registerApp()`): it does not mark the module, and
  the catalog refuses only the app and its actions, by name.  The claim is accepted from code whose statement counts in
  `registerPendingApp()`, for an app of one module, and ends with the registration.  It is compared with the Program
  that registered the app for this module (`app_programs`), not with the module of the caller: the catalog knows that
  module only during a load or a deferred initialization, and the module also makes the claim later.  The record is a
  Program ID, which is never used again; it stays when a failed start removes the app, and ends with an ordinary removal
  and with a failed load of the module.  Another module that registers the app has a record of its own.

- **Modules that are not library code.** Such a module takes the restrictions of the code that loads it first, so
  if restricted code loads it first, its classes are declared by restricted code: a sandboxed loader's module
  initialization is refused by the admission check (as before), and one with a restricting parse option (such as
  `PO_NO_TERMINAL_IO`) by the publication's check of the classes, which is new: `registerFactory()` stored such a
  factory or type before.  Both refusals name the module, its file and the remedy (install the module in a directory
  of library code, or load it first from code that is not restricted; `SandboxPublication::explainRefusal()`, which
  the LLM, RAG, media and speech registries use as well), for factories and for types (`registerType()` and the type
  cache's publication), unless the refusal can have another cause: a busy publication, or a caller other than the
  module's initialization whose own restrictions can be the cause (a restricted or sandboxed caller, or one that a
  restricting parse option restricts without a sandbox, whose objects record its restrictions:
  `SandboxManager::isCallerRestricted(-1)`).  A library module
  that restricted code loads first is library code and registers its factories, as does a module outside of library
  code that unrestricted code loads first (coordinator decision, option A).

`examples/test/qlib/DataProvider/PublishedRegistries.qtest` tests each of these.

## The EDIFACT and HL7 v2 schema registries and the global async I/O controller (qore#8245)

- **Schemas.** `EdifactSchemaRegistry::loadRelease()` and `Hl7v2SchemaRegistry::loadFile()` / `registerSchema()`
  publish a schema with `SandboxManager::freezePublishedObjects()` (selected class: the schema class; its members are
  hashes) before they store it, outside of the registry's lock (the private `publish()` helpers), in place of the
  shared mark alone.  The registration adds the registered mark, so code that a trusted (governed) sandbox governs
  cannot delete a stored schema (it changes plain data as the rules of registered objects allow), and the walk
  checks the whole schema.  A load (`loadRelease()`, `loadFile()`, `loadVersion()` and the two schema data
  providers) stores a schema only for code that may change the process-wide cache and whose objects record no sandbox:
  sandboxed code, code that a sandbox governs, and code that sandboxed code calls (a function or a closure of the host,
  or a method of an object of the host that it was given, also under a policy barrier) get a schema of their own, which
  they read with their own policy and which is not stored.  The last is decided by the rule by which a new object
  records its creator (`SandboxManager::recordsCreationProvenance()`, the test that DataProvider uses for its deferred
  registrations); not a thread that the host started, nor the initialization of a library module.  Such code may change
  the registry, but a schema that it builds records the sandbox, so that its publication would be refused.  Code that
  only parse options restrict records nothing: it shares the schemas of the registries and stores what it loads.
  `registerSchema()` stores the schema that it is given: one that such a caller created is refused by the
  publication, and the refusal names the cause and the remedy (create the schema in code that is not restricted),
  keyed to the same rule; one that unrestricted code created is registered.  A refused or busy
  publication fails the load or registration and stores nothing (the EDIFACT disk cache is written only after the
  publication).  The storage of both registries is `private:internal`, so a subclass cannot reach it.
  `Hl7v2SchemaRegistry::registerSchema()` also accepts code that a trusted (governed) sandbox governs; its publication
  freezes only what that sandbox created detached, so a schema of the host that it registers is only registered,
  which would let restricted readers change its plain data: the helper then marks it as shared as well
  (`shareObject()`, as before, qore#7683; `Hl7v2SchemaProcessWideRegistrations.qtest`).
  Residual: an object of another class that a subclass of a schema class holds is registered with the schema, not
  frozen (the selected class is the schema class): restricted code that gets it through the schema can change it (as
  for DataProvider's free-form type information).  The schemas of the library hold only hashes.
- **The global controller.** `GlobalAsyncIoControllerHolder`'s wrappers are identity-bearing (one process-wide
  controller) and trusted code keeps changing them (the logger), so they are neither frozen nor copied: the registry
  is `shared-trusted-mutable`.  Trusted code marks each wrapper as shared when it creates it (`create()`, the `share`
  line), and `getGlobalAsyncIoController()` refuses restricted callers the wrapper of restricted callers if it is not
  shared (module initialized by restricted code).

`examples/test/qlib/ProcessWideRegistries/PublishedSchemas.qtest` tests the schema registries; the controller's
tests are in `examples/test/qlib/AsyncSocketIo/`.

## The LLM, RAG, media and speech provider factories (qore#8245, qore#9651)

`LlmProviderRegistry`, `RagProviderRegistry` (embedder, reranker, vector store and chunker factories),
`MediaProviderRegistry` (image and video generator factories) and `SpeechProviderRegistry` (transcriber and speech
synthesizer factories) hand every caller the registered factory itself.  Each `register*Factory()` method makes the
admission check (`checkProcessWideRegistrationOf()`, unchanged), refuses a key that is taken (under the registry's
lock, with the registry's own `*-CONFIG-ERROR`), publishes the factory strictly with
`SandboxManager::freezePublishedObjects(factory, PublishedClasses, True)` outside of the lock (qore#9651), then takes
the lock, checks the key again and stores the factory (inventory class `frozen-on-publish`); the selected classes are
the registry's abstract factory classes (`PublishedClasses`), so the factory gets the shared mark, and any factory
that reaches an object that is not frozen (any held object of another class, such as a `Mutex`, `Queue`, `RWLock`,
`Counter`, or helper object) is refused with `SANDBOX-REGISTRATION-ERROR` (before any shared mark is set, unless the
value changes while it is published, in which case the objects already marked stay shared) and nothing is stored
(remedy: share the held object first with `SandboxManager::shareObject()`, or do not hold it).

- **Stateless factories.** The factories of the standard modules have no members (each method builds what it returns),
  so freezing them changes nothing for their callers; a factory with state that its callers change through its methods
  would need to be copied on hand-out instead.
- **No retry.** As for DataProvider, the factory is published before any other thread can reach it through the
  registry, so `SANDBOX-REGISTRATION-BUSY` means that it is in use elsewhere: the registration fails with it, and
  nothing is stored.  A refused publication raises the sandbox's errors (`SANDBOX-REGISTRATION-ERROR` or
  `SANDBOX-REGISTRATION-BUSY`) unchanged: they are not mapped to the registry's `*-CONFIG-ERROR`, as the admission
  check already raised `SANDBOX-REGISTRATION-ERROR` before.
- **A key that is taken.** The duplicate is refused before the publication, so that a refused registration leaves the
  caller's factory as it was (not frozen).  Two threads that register the same key at once can both publish their
  factory; the check under the lock at the store refuses the second, whose factory then stays frozen (harmless: its
  trusted code still changes it, and no registry holds it).
- **Modules that are not library code.** As for DataProvider, such a module takes the restrictions of the code that
  loads it first: if restricted code (one with a restricting parse option such as `PO_NO_TERMINAL_IO`) loads it first,
  its classes are declared by restricted code, and the publication refuses its factories, for every caller, as long as
  the module stays loaded.  The refusal names the module, its file and the remedy (install the module in a directory
  of library code, or load it first from code that is not restricted): `SandboxPublication::explainRefusal()` (module
  `SandboxPublication`), which each register method calls, unless the refusal can have another cause (a busy
  publication, a strict-publication refusal for a held non-frozen object (qore#9651), or a caller other than the
  module's initialization that may not register process-wide itself).  A
  library module that restricted code loads first is library code and registers its factories, as does a module
  outside of library code that unrestricted code loads first (as for DataProvider: coordinator decision, option A).
- **Lazy loads.** A getter that does not find a factory loads the module that provides it (`load_module()`), on the
  reader's thread; the standard provider modules are library code, so their factories are published whoever reads
  first (a trusted, restricted, sandboxed or governed reader).
- **Modules that register several factories.** A module's `init` block registers its factories one by one; when one
  registration fails (a refused or busy publication, or a key that is taken), the exception ends the initialization,
  and the factories that it registered before stay registered: the registrations are not all-or-nothing (as before
  qore#8245).  For a module outside of library code that restricted code loads first, the first registration is
  refused, so nothing is registered.
- **Module initialization.** The provider modules register their factories directly from their `init` blocks; the
  registry methods make the check themselves, so no module-init gate guards these registries (none was left from
  qore#7939).

`examples/test/qlib/ProcessWideRegistries/PublishedProviderFactories.qtest` tests each registry, the refusal of a
module outside of library code that restricted code loads first and the lazy loads of every kind of reader;
`examples/test/qlib/ProcessWideRegistries/PublishedProviderFactoriesStrict.qtest` tests strict publication, refusal of
held non-frozen objects, post-registration immutability, and the strict refusal message for out-of-library modules
(qore#9651).

## Test hooks (DEBUG builds, `lib/ql_debug.cpp`)

- `dbg_publication_busy_next(int n, int skip = 0)`: the n-th try-lock of the next publication of the thread reports
  busy (counted in the check walks and in the marking walk's `readObject()`, only while a publication runs; reset when
  it ends); with `skip`, the next `skip` top-level publication calls of the thread (publications or checks of one) run
  without it and the one after them takes it, so that a test reaches a later publication call of a registration
- `dbg_with_object_storage_locked(object o, code c)`: holds o's member-storage write lock while c runs (released also
  when c throws); a publication in another thread then refuses as busy, in the same thread as self-locked
- the #7882 hooks apply: `dbg_registration_mark_hook()` runs between the first check and the marks in both flows;
  `dbg_registered_change_check_stop()` stops a publication walk at its next 4096-value checkpoint

Tests: `examples/test/qore/security/sandbox-published-objects.qtest`.
