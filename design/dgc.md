# Distributed Garbage Collection (DGC)

Qore's runtime detects and collects reference cycles of `QoreObject` instances automatically. **Qore code (`.q`, `.qm`, `.qc`) must never be asked to break cycles manually** — memory correctness is a platform guarantee, not an application concern. This document explains how DGC works and the rules C++ module authors must follow to keep that guarantee holding.

## Why cycles happen

Plain reference counting cannot reclaim objects that form a cycle (`A → B → A`); each participant's refcount stays ≥ 1 because its peer holds it. The standard idioms that produce cycles in Qore code are:

- Parent ↔ child back-pointers (connection ↔ manager, stream ↔ connection, observer ↔ subject).
- Handlers / listeners registered into a container held by their own target (`conn.poll_op.listeners[id] = self`).
- Closures captured by an object that also owns the closure's containing scope.

These patterns are fine in Qore code. DGC finds and breaks them at deref time without the Qore programmer thinking about it.

## Core concepts

Every `QoreObject` (via `RObject` in `include/qore/intern/RSet.h`) carries these fields on top of its plain `references` counter:

| Field | Meaning |
|---|---|
| `references` | Standard refcount (managed by `ref()`/`deref()`). When it reaches 0, the object is destroyed. |
| `rrefs` | "Real" refs: references known *not* to be part of a cycle (set by `realRef()`, e.g., method-call helpers, background thread ownership). If `rrefs > 0`, starting a scan at that object is **deferred**; scans initiated elsewhere still follow its edges. |
| `rcount` | Number of unique cyclic references pointing *at* this object, computed by the scanner. `rcount == references` ⇒ every ref to this object comes from inside the rset. |
| `rset` | Pointer to the `RSet` the object belongs to (a group of objects in one detected cycle). |
| `rclosed` | The object's `RSet` while that set is **closed** (nothing in it references anything outside it), otherwise null. A scan that reaches the object from outside the set does not enter it. |
| `rml` | Read/write lock with a special "r-section" mode used during scans. |

The cycle detector (`RSetHelper`, `lib/RSet.cpp`) traverses the graph reachable from a candidate object, divides it into strongly connected components, assigns the objects of each component with a cycle to an `RSet`, and computes each member's `rcount`. Detection runs opportunistically during `customDeref` (`lib/QoreObject.cpp`) when the normal path cannot prove the object is alive.

### The graph

The nodes of the graph are objects and closure-bound variables (both `RObject`s), lists, hashes, closures and
references. Each value held by a node is an edge: an object's members, a container's entries, a closure's captured
variables, a reference's variable and the values of Pattern B private data. The scan is Tarjan's strongly connected
components algorithm with an explicit stack, so a chain of objects or containers of any length is scanned without
recursion. Each node is visited once, and each of its edges is followed once, so a scan takes time linear in the size
of the reachable graph. The commit keeps that bound: a member is added to its new set, and to the list of the members
of a replaced set, without a search (`rset_t`), as the scan has one node for each object, and the replaced sets, which
can be as many as the objects, are kept in a hash table (`rs_set_t`)
(`examples/test/qore/misc/dgc-set-scaling.qtest`).

A strongly connected component with a cycle — more than one node, or a node that references itself — is a recursive set
if at least one of its nodes is an object or a closure-bound variable. A component that has only lists, hashes,
closures and references is not: an `RSet` is made of objects and closure-bound variables, and their dereferences start
the scans and the decision below. Such containers are not collected: they, and the values that they hold, stay until
the references between them are removed or the process ends. If an object joins the component later, the next scan that
reaches it makes it a recursive set. Its collection deletes the objects and closure-bound variables; lists and hashes
that also reference each other in a cycle without any of these stay even then, with the values that they hold.

A reference is internal if the node holding it is in the same component as its target: an object's `rcount` is the
number of internal references to it, and the set records the number of internal references to each of its lists,
hashes, closures and references.

## The decision rule (`RSet::canDelete`)

See `RSet::canDelete()` in `lib/RSet.cpp`. When an object's `customDeref` has dropped its ref, we decide whether the whole rset can be torn down:

```
for each object in rset:
    if object.rcount > object.references:  stale — rescan
    if object.rcount != object.references: external ref exists → keep
for each list, hash, closure and reference in rset:
    if node.references < node.internal:    stale — rescan
    if node.references > node.internal:    external ref exists → watch the node, keep
all equal → invalidate rset, collect everything
```

The invariant that drives the entire design is this: **for an rset to be collectable, every node of its component must
have only internal references**. If any node has more references, *something outside the rset* still points at it,
and we must not free the cycle. A list, hash or closure shared with a holder outside the cycle — a local variable, an
object outside the cycle or an event registry — keeps every object reachable through it alive.

That means any ref held by code the scanner cannot see counts as "external" and blocks collection.

## What the scanner can and cannot see

`qore_object_private::scanMembersIntern()` in `lib/QoreObject.cpp` walks the object's data hashes. It iterates:

1. `data` — the object's public member hash.
2. `cdmap` — one sub-hash per parent class, containing that parent's `private:internal` members.

Any reference stored as a `QoreValue` in either place is visible. Raw C++ pointers to `QoreObject` or to another object's private data (`AbstractPrivateData*`) held inside a C++ private struct are **invisible** unless the class provides a custom scanner (see below).

### The rrefs deferral

If `rrefs > 0`, `RObject::checkDeferScan()` defers starting a scan at that object. Scans are retried after the
last `realDeref()` drops `rrefs` to 0. If a `realRef()` is leaked, the external reference keeps the object alive.

The frame that creates a closure-bound local variable holds a real reference to it until the variable goes out of
scope (`ThreadClosureVariableStack::instantiate()` / `releaseEntry()`), since a frame is never part of a cycle. A
write to the variable through a `\var` argument, or while a closure holds it, therefore defers its scan to the
frame's release; see `closure-bound-locals.md`. For the same reason the frame lends the object the variable holds
the real reference a plain local variable gives its object (`QoreLValue::closure_lent`, set by
`ClosureVarValue::lendFrameReference()` and cleared by `revokeFrameReference()` when the frame releases the
variable), so a write to that object - by the frame, through a `\var` argument, or by another thread through a
closure - is deferred as well.

The IR storage of an object local (a body local of an object type that compiled code keeps out of the runtime stack,
`QoreIRFunction::real_reference_locals`) gives the object it holds a real reference in the same way: it is marked
with `setRealReference()` when stored and released with `realDeref()` (see `design/qore-jit-aot-current-state.md`).
IR storage that does not mark its object (an `auto` local) is correct, as its reference is external to any recursive
set, but each release of another reference to an object in a recursive set held only there is a collection decision.

A deferred scan is replayed by the first dereference that finds no real reference left while other references
remain. A constructor that writes to its members defers such a scan on the new object (its `self` holds a real
reference), so the new object must not be dereferenced again after it has been linked into a graph, or the replay
walks that whole graph: a registry adding one entry per operation would walk the registry each time. The AST
interpreter hands an assigned value over to the lvalue, and a value appended to a list with `+=`, `push` or `unshift`
over to the list; the compiled tiers do the same for an lvalue path when the value is not used again
(`qore_rt_lv_path_assign_consume()` / `qore_rt_self_member_assign_consume()` for an assignment,
`qore_rt_lv_path_compound_consume()` / `qore_rt_self_member_compound_consume()` for `+=` and
`qore_rt_lv_path_binary_mut_consume()` for `push` and `unshift`, in `lib/JITRuntime.cpp`; the IR interpreter's
`LValuePathAssign`, `LValuePathCompound` and `LValuePathBinaryMut`): the value's reference passes to the operation,
which owns it on failure as well, and a statement-form operation has no result, so no reference is taken for one.
The value is handed over only when it has a cleanup slot of its own, this is its only use, it is not a weak-reference
load, and it is defined in the same block as the operation - the use counts are static, so a value defined before a
loop and used once in its body would otherwise be handed over on the first iteration.
`examples/test/ir/lvalue-assign-ownership/lvalue-assign-ownership.qtest` checks that every tier releases values
exactly as the AST interpreter does.

A scan initiated at another object still traverses a reachable object's members under its r-section lock,
including when that object has real references. Skipping those edges can omit a live owner of a shared
container from a recursive set: the container's one physical reference to an object behind it can then look
entirely internal, and the smaller set would be collected prematurely. Including the owner completes the
cycle, and its real references keep `references > rcount`, preventing collection.

**A deferred scan marks the recursive set recorded for the object stale, every time it is deferred.** Because a
scan rooted elsewhere assigns a set to an object that has real references, a set can be attached between one
deferred scan and the next, and it describes the graph as it was when that scan ran: a hub whose container is grown
one entry at a time, while the hub is held by a real reference for each of those mutations, would otherwise keep
the `rcount` it was given when the container was shortest, and `RSet::canDelete()` would read the difference as a
live reference from outside the set for the life of the object. A removal under a deferred root is the other
direction: the set still counts the removed reference as internal, and without a rule a dereference would find the
references left from outside equal to the stale `rcount`s and collect objects that are still held.

`checkDeferScan()` therefore marks the set **stale** (`RObject::markRSetStale()`, `RSet::markStale()`) and clears
its closed mark, so that scans started elsewhere enter it again. `canDelete()` keeps a stale set - it neither
collects it nor rescans it - until the deferred scan is made: `qore_object_private::customDeref()` makes it when
the object's last real reference goes and its set is still stale, and a closure-bound variable's dereference does
the same. That scan, or any other scan that walks the set in the meantime, confirms the set in place when the
components are the ones recorded (clearing the mark, without a new set or the exclusive r-section of the graph)
or replaces it. A set that a scan started elsewhere has recorded since the deferral already describes the graph
after the change, so the deferred scan is not made for it. `rref_wait` counts the marks in flight, because more
than one thread can be making one at a time and the real references may only reach zero once the last has
finished, so the deferred scan always finds the mark in place.

**A dereference whose own scan is deferred stops.** A dereference that finds no real reference when it takes its count
may scan, and another thread can take a real reference before the scan starts (a thread that gets the object from a
`Queue` into a local variable, for example): the scan is deferred and recorded on the object as above, and
`qore_object_private::customDeref()` returns (`RSetHelper::deferred()`), as `ClosureVarValue::deref()` does. Deciding
again could not succeed while the real reference is held: with an invalid set, it scanned and was deferred again until
the real reference was released, and the thread spun (qore#8951). Nothing is lost by stopping: `rrefs` reaches zero only
in `derefRealIntern()`, whose caller either takes the recorded scan (`RObject::deref()`) or keeps the reference
(`unsetRealReference()`), in which case the deferred scan is taken by the next dereference that finds no real reference
(or cleared by a scan from another root reaching the object with no real reference via `needsScan()`), and the scan is
then made with no real reference left. A closure-bound variable's only real reference is its frame's, which is released
once, so its dereference never finds a real reference taken since.
`examples/test/qore/misc/dgc-deferred-scan-real-ref.qtest` holds such a dereference and releases the real reference at
the end of a block, at the end of a thread, by an exception and by copying the object to a list and removing the local.

The set used to be discarded on every deferral instead, which cost a new set - and the exclusive r-section of the
whole graph - each time: a plain local variable holding a cycle rebuilt its set when released, and the
server-controller shape in `dgc-scan-avoidance` walked half as much again (4,500 objects for 100 requests, now
3,000). `examples/test/qore/misc/dgc-deferred-scan-sets.qtest` covers the grown containers and the removals, for
list and hash containers.

### Members left behind by a replaced set

A scan that replaces a recursive set releases the members of the old set that it did not reach (`tr_out` in
`RSetHelper::commit()`). Such a member can be garbage: a cycle that was attached to the rest of the set only through
a reference that has since been removed, for example a connection taken out of a manager's pool while the manager's
scan was deferred. Its dereferences found the stale set, and no dereference may follow them, so nothing would ever
recheck it. `commit()` therefore holds each such member that has no real reference and no more references than the
old set counted as internal with a weak reference, and `RSetHelper::recheckOrphans()` rechecks it once the scan's
locks are released, by taking and releasing a temporary reference (taken with a compare-and-swap only while the
object still has references), like a watched node below. An object that the scan finds is no longer in a cycle
(an acyclic component) loses its set in the same way, so `prepareCommit()` handles objects in acyclic components
too, and the other members of their old sets reach `tr_out`.

`examples/test/qlib/HttpClientIo/HttpClientIoRetiredConnection.qtest` covers a connection retired from a pool this way.

A value that the write whose scan this is removed is not rechecked. The write still holds it while it scans - the
compiled tiers keep a removed value as the expression's result, the AST interpreter in the remove helper - and its
release is the dereference that follows: the last one deletes it, and any earlier one finds the old set invalidated
and rescans. A recheck before that release only walked the removed value once more, which cost the compiled tiers an
extra walked object per removal in the `registry-cycle-unregister` shape of `dgc-scan-avoidance`, 5151 objects
instead of 5050. `LValueHelper::removedValue()` records the objects a removal takes out - the value itself, or the
objects in lists and hashes it holds - in each removal path (the AST `LValueRemoveHelper`, the IR interpreter's
`LValuePathUnary`, `qore_rt_lv_path_unary()` and `executeLVHashKeySliceRemove()`), and the write passes them to its
scans, whose `commit()` skips them. `examples/test/qore/misc/dgc-removed-values.qtest` checks that such a value,
including a cycle attached only through the removed edge, is collected by the write's release of it.

Removal bookkeeping uses a bounded-inline identity tracker: two distinct objects fit in the space formerly used
by its vector, with no allocation. Flat containers with at most two distinct objects (or only scalars) use that
same path. A third distinct object or the first nested list/hash lazily creates an open-addressed object membership table
and a hash set of visited container identities. The object table stays at most half full and grows geometrically,
without allocating a separate node for each object. The parent is registered before descending into a child container, so shared
subgraphs are traversed once, while every edge is inspected a bounded number of times. The scan's orphan check
uses the same object membership set instead of searching a vector for every orphan. The tracker borrows identities
from the removed values, which stay referenced and cannot be modified without copying until the scan finishes;
it neither follows object members nor owns references. Debug visit, identity-probe and allocation counters in
`examples/test/qore/misc/dgc-removal-scaling/dgc-removal-scaling.qtest` check the work bound and the flat-container
allocation path without timing thresholds.

### Watched nodes

Releasing an outside reference to a list, hash, closure or reference in a recursive set does not dereference any
member of the set, so nothing would recheck the set. When `RSet::canDelete()` finds such a node with outside
references, it registers a watch for the node with a member of the set. `AbstractQoreNode::deref()` checks for
watches when a reference to a list, hash, closure or reference is released without freeing it; a global count and a
per-bucket count of watched addresses keep this check to two atomic reads when the node is not watched. When a
watched node has no more references than the set holds, the watch is removed and the member is referenced and
dereferenced, which rechecks the set like any other dereference.

The set keeps a weak reference to each of its non-object nodes, so that `canDelete()` can read their reference counts
and a watched node's address is not reused while the watch exists. Invalidating the set removes its watches and weak
references. The watch registration rereads the reference count after registering, so a reference released in between
is not missed.

The watch holds its member with a weak reference (`RObject::tRef()`), and the recheck can collect that member, so
every `RObject` must stay allocated while it has weak references: an object and a closure-bound variable both release
their initial weak reference when their last reference is released, and are deleted by the last `tDeref()`, never
directly.

Because each list and hash is a node of its own, a container shared by N objects is walked once per scan rather than
once for each object that references it, and its references from outside the cycle are never counted as internal.
`examples/test/qore/misc/dgc-graph-components.qtest` covers both.

### Completing collection through shared containers

Deleting one cycle member does not necessarily release an object reference. If that member only held a
shared container, another cycle member can keep the container and all its slots alive. Merely invalidating
the rset and deleting the initiating object would then strand the remaining cycle without a dereference
that could trigger another scan.

For recursive sets with lists, hashes, closures or references, `RSet::canDelete()` retains temporary strong references
to the other members in `RSetDerefHelper` before invalidating a collectable set. The initiating object is torn down normally. The helper then releases every
retained reference outside the r-section and rset locks, giving remaining cycles their own collection
opportunity. Ordinary reference-count checks preserve members retained by a user destructor. Cleanup also
runs when a destructor raises a Qore exception. Graphs with unshared containers retain the ordinary cascading
dereference path. Mandatory reference release cannot be cancelled partway
through. This applies to both objects and closure-bound variables.

### A deletion that invalidates a set

An object deleted while its recursive set is valid - with `delete`, by `obliterateMembers()`, by the teardown of a
Program that deletes the targets of opaque references (`clearOpaqueTargets()`) - and a closure-bound variable whose
last reference is released while its set is valid take themselves out of the set and invalidate it. The other members
keep the invalid set and are rescanned by their next dereference. Releasing the deleted object's members need not make
one: the deleted object can reach the rest of a cycle only through a list or hash that a remaining member holds as
well, and the release only lowers the container's count. A cycle left with references from its own members only would
then never be dereferenced again.

A closure-bound variable is deleted with its set valid when a method of a member of the set releases the variable's
last reference, for example by assigning the member that holds the closure: the scan of that change is deferred while
the member has the real reference of the call (`RSetHelper::deferred()`, from `LValueHelper::~LValueHelper()`), and
the old value, the closure, is released at the end of the assignment, while the set is still valid.

So the deletion takes the other members from the set as it invalidates it, with the set's weak references to them
(`RSetOrphans`). Once the deleted object's members have been released, outside every lock, `RSetOrphans::recheck()`
rechecks each member that still has the invalid set (`RObject::recheckInvalidatedSet()`): with no lock held it skips
one that has been rescanned since (it has another set or none) or that has a real reference (the release of the last
one rescans); then it takes the member's rsection, as a dereference does, and skips one with more references than the
set counted as internal (the release of the outside reference finds the set invalid and rescans); otherwise it takes
and releases a temporary reference, with a compare-and-swap while the object still has references, as
`recheckOrphans()` does. The release finds the set invalid and rescans, and collects the cycle if it is garbage. The
first rescan gives every member of a component a new set, so the others of that component are skipped: the recheck
scans each remaining component once.

Only the deletion of a member of a valid set does any of this, and almost no deletion is one: the deletion tests the
object's set in its rsection (`RObject::removeInvalidateRSetInternIfNotValid()`, inline: a load, and the set's `valid`
flag when there is a set), and an object with no set or with an invalid set is taken out of it as before. A member of
a valid set is deleted by a function of its own, out of line and cold (`qore_object_private::cleanupInValidSet()`,
`ClosureVarValue::deleteInValidSet()`), so that the frame, the code and the tail call of the common deletion are those
it had before. The `RSetOrphans` is a local variable of that function and keeps up to `RSetOrphans::InlineMembers`
members in place; only a larger set allocates room for its members, before any of them is handed over, under the
set's write lock. Without memory for them the weak references are released as before and no recheck is made. A set
that another thread invalidated between the test and the deletion is found invalid under its lock, and nothing is
kept.

The recheck takes only the member's rsection, and the dereference it makes takes the locks of any dereference, never
while another lock is held, so it is ordered against concurrent scans and dereferences like an ordinary dereference.
A member deleted or collected meanwhile stays allocated through the weak reference; with no references left, it is
not referenced again, and a deleted one decides nothing in its dereference. A collection that deletes a member
invalidates its set in `RSet::canDelete()` first, so the deletions of a collection take no members.
`examples/test/qore/misc/dgc-deleted-member-orphans.qtest` covers explicit deletion, sets of 3 to 40 members (in place
and allocated), the deletion of a closure-bound variable from a method of a member, a failed deserialization, the
teardown of a Program, and deletions concurrent with real references, held containers and each other.

### Knowing that a set's counts are current

`rcount` is computed once, when the rset is built, and `RSet::canDelete()` then compares it against the object's
*live* `references` on every deref. A member with `references > rcount` is held from outside the set, and the set
is kept. That verdict is only as good as the counts, and the graph can change after the scan without a new one:

- **An edge removed** between members — a container in the cycle losing its last holder outside the set, an
  object in a different set being collected, a value taken out of a C++ container. The true number of internal
  references is then *lower* than `rcount`, so the true number of outside references is *higher* than the one
  `canDelete()` reads: a verdict of "cannot delete" stays right. When the outside references go, `references`
  falls below `rcount` and `canDelete()` asks for a rescan (`ref_copy < rcount`, or a member with
  `rcount > references`).
- **An edge added** between members without a scan following it. The new reference is not in `rcount`, so it looks
  like one from outside, and "cannot delete" would stand for the life of the process: a plain deref of an object
  whose rset says "cannot delete" never triggers another scan.

Only the second can strand a set, and edges are added in few places. A write through an lvalue, and the C++ member
setters (`qore_object_private::setValueIntern()`, `merge()`), scan the object they wrote. Containers whose values
the scanner reports through private data (Pattern B below) store values with no scan. Each object therefore
carries a mutation generation:

- `RObject::edge_gen` is advanced by `RObject::edgesAdded()` wherever an edge may be added without a scan having
  followed it yet: by the scanning writers just before their scan (`~LValueHelper`, `setValueIntern()`, `merge()`),
  and by `qore_dgc_value_stored()`, which Pattern B containers call when they store a value that needs a scan. It
  marks the holder and every object and closure-bound variable that the value reaches without passing through an
  object, since the new edge can join the holder's component to theirs.
- A scan reads each object's generation before it follows the object's edges (`RSetHelper::startNode()`), and the
  commit records it as `RObject::scan_edge_gen` whether it assigns a new set or confirms the one in place. An edge
  added while the scan runs therefore leaves the two different even if the scan did not see it.
- A reference stored in such a container refers to a variable or object that is only found by evaluating it, so
  it advances `RSet::untracked_edge_epoch` instead; each set records the epoch its scan read, and a set whose
  epoch is behind is not trusted either.

`RSet::edgesUnchangedSinceScan()` is true when every member's generation is the recorded one and the epoch has
not moved. `RSet::keepNeedsRescan()` is what `canDelete()` asks before returning "cannot delete" — for the
triggering object, for a member, and for a list, hash, closure or reference in the set held from outside it: a
set with an edge added since its scan is rescanned first. The rescan records the current generations, so the set
is trusted again after it. A dereference that has rescanned once (and did scan, rather than finding that another
thread just had: `RSetHelper::skipped()`) trusts the set afterwards, so it cannot loop while other threads keep
adding edges; the mark stays for the next dereference.

This replaced a reference-count snapshot (`scan_refs`) that asked for a rescan whenever a member had lost references
since the scan. It could not tell an outside holder letting go — which leaves the counts exact — from an internal
edge that had gone, so every outside holder of a set member that let go rescanned the whole set: ten requests
releasing a shared controller in a 103-object graph walked it ten times, and object destruction in a server was
dominated by those scans. It also only noticed an added edge by chance, when a member happened to lose a reference
afterwards. `examples/test/qore/misc/dgc-scan-avoidance/dgc-scan-avoidance.qtest` has the shapes: outside holders
releasing a set rescan nothing (`release`), a set marked by a TreeMap is rescanned once (`marked`), cycles closed
only by values or references pushed into Queues are collected (`queue-cycle`, `queue-ref`), and threads pushing
members into a set while others release it (`concurrent marks`).

A dereference also saves its triggering reference count as `ref_copy`. Another thread can change the live
count while that dereference waits for a scan. `RSet::canDelete()` does not decide with a snapshot that a newer
reference has superseded: a newer reference that is still held keeps the object alive, and its release finds the set
and decides then. A snapshot superseded by releases is replaced by the current count, as the next section explains.
This applies to object and captured-variable dereferences alike.

### A count superseded by a release that decided nothing

A release does not always decide collection. The lock-free release (`RObject::tryFastDeref()`) and the locking path's
"nothing to do" return (`qore_object_private::customDeref()`, `ClosureVarValue::deref()`) decide nothing when the
object has no recursive set and no scan due. That is right when no cycle runs through the object, and it is how they
see an object whose cycle another dereference is scanning: that dereference took the scan due when it took its count,
and the set is only assigned when the scan commits. A release made during the scan supersedes the count of the
dereference making it; that dereference used to leave the decision to the release that superseded it, which had
decided nothing, so the scan found the cycle and the cycle was never collected. The async I/O controller releases
its references to a result Queue on two callback workers, which stranded a poll operation that keeps its own result
Queue with the result in it.

`RSet::canDelete()` therefore decides with the count as it is now when releases have superseded a dereference's
count (`refs < ref_copy`), and only declines when a reference taken since is still held (`refs > ref_copy`), or none
is left. Nothing on the release paths changes: no lock or atomic operation is added to them.

Two dereferences can then decide for the same object at the same time: the one with the superseded count, and one
whose release in the locking path superseded it. Each decides from the set and the counts as they are, so they reach
the same verdict, and the set lets only one of them collect it (`RSet::canDelete()` invalidates the set under its
write lock); the other finds the set invalidated and rescans, and the object can still be intact when it does:

- An **object** is deleted by the dereference that marks it as being destroyed under its lock (`in_destructor` in
  `qore_object_private::customDeref()`); a second one hands the deletion off
  (`robject_dereference_helper::finalDeref()`).  The dereference that marks the object completes
  (`RObject::derefDone()`) right after the marking, and deletes the object after that.  A handed-off dereference
  waits in `derefDone()` for the dereferences of other threads only when it released the last reference, since it
  then releases the object's base weak reference afterwards; one that decided while references remained releases
  nothing and does not wait.  It used to wait in either case, and when it started waiting before the deleter
  completed, the deleter completed with a waiter left, which `derefDone()` asserts never happens
  (`ref_inprogress || !del`).
- A **closure-bound variable** had no such mark: two dereferences that both decided deleted its value at the same
  time, one waiting in `RObject::derefDone()` for the other's dereference to finish, which then deleted it too
  (an assertion in `derefDone()` in debug builds, a double release of the value in release builds).
  `RObject::claimCollection()` is the mark: the dereference that decides to collect the variable takes it with an
  atomic exchange, on the collect path only, and only the one that takes it deletes the variable. The flag
  (`RObject::collection_claimed`) is in the padding after `needs_is_valid`, so no member of `RObject` or of
  `ClosureVarValue` moves.

`ut_superseded_snapshot_lock_free_release` in the C++ unit tests (`asyncio_unit_tests.qtest`) releases another
holder's reference with no lock while a dereference scans (a debug hook in `customDeref()` before the scan,
`RObject::dbg_before_deref_scan`); `examples/test/qore/misc/dgc-closure-var-collect-race.qtest` holds one
dereference of a closure-bound variable before it decides (`dbg_hold_closure_var_deref()`), lets another one collect
the variable, and counts the dereferences that collect it (`dbg_count_closure_var_collections()`);
`examples/test/qore/misc/dgc-collect-handoff-race.qtest` makes two dereferences decide to collect an object: it holds
the first before it decides (`dbg_hold_deref_decide()`), lets the second decide with the current count and holds it
before its lock (`dbg_hold_deref_collect()`), lets the first decide with its superseded count and holds it after it
has marked the object (`dbg_hold_deref_marked()`), and checks that the second hands the deletion off without waiting
(`dbg_deref_wait_notify()`);
`examples/test/qore/classes/AsyncIoController/asyncio_queue_gc.qtest` is the controller's case.

## When a scan is triggered — and when it may be skipped

`LValueHelper::~LValueHelper` (`lib/Variable.cpp`) runs a scan whenever it holds an lvalue inside an `RObject`
(`robj`, set by `qore_object_private::getLValue` for object members and by `ClosureVarValue::getLValue` for
closure-bound and thread-safe local variables) **and** the lvalue's value needs scanning either before or after
the operation. Note that `obj_chg` is seeded from `before`, so *acquiring* an lvalue whose value already contains
objects triggers a scan even when nothing is assigned — the conservative choice, because objects may have been
removed.

Cost is proportional to the size of the object graph reachable from the lvalue, so a scan on a hot path is
expensive: `RSetHelper::scan()` walks every reachable hash, list, object, closure, and reference.

A closure-bound local variable that only its frame can use (`ClosureVarValue::frameExclusive()`: the frame holds its
only reference, and it is in no recursive set) is not made the scan root: nothing on the heap refers to it, so a
change to its value cannot close a cycle through it, and the write that later stores a reference or a closure to it
scans from the object or container written. See `closure-bound-locals.md`.

`LValueHelper::suppressObjectScan()` skips that scan. It is only correct when the set of objects reachable from
the lvalue is provably unchanged. The one caller of it is complex-reference argument binding in
`QoreTypeSpec::acceptInput` (`lib/QoreTypeInfo.cpp`, `QTS_COMPLEXREF` / `QTS_COMPLEXHARDREF`): binding a
`reference<`*complex-type*`>` argument reads the referenced value and assigns it back to the same lvalue so that
the reference's type restriction is applied (which can fold a container's value type, producing a new node). The
scan is suppressed only when the assignment succeeded *and* the identical node is still in place afterwards —
i.e. nothing was folded, replaced, or removed — so no object can have entered or left the graph.

Do not suppress a scan on the strength of "the value looks the same". Compare node identity, and only after a
successful assignment; suppressing a scan when the graph did change leaves a cycle undetected, i.e. leaked.

### Removing values from a container

`remove` and `delete` of a hash key, object member, list element or slice navigate the `LValueHelper` to the
**container** and take the value out of it, so `before` describes the container, which needs a scan whenever it
holds any object. Without a further rule, removing a key that does not exist, or a scalar, from a hash that also
holds an object scans the whole graph reachable from the object holding the hash. Because the scan holds the
r-section of every object it reaches, and every dereference of those objects waits for it, a large graph turns
this into a process-wide stall.

Every removal path therefore calls `LValueHelper::startContainerRemoval()` right after navigating to the
container: `LValueRemoveHelper::doRemove()` (AST), `LValuePathUnary` in `lib/QoreIRInterpreter.cpp` (IR), and
`qore_rt_lv_path_unary()` in `lib/JITRuntime.cpp` (JIT and AOT, which also covers the shared
`executeLV*Remove()` helpers). It records the container node and, for a list or hash, its scan count. The
destructor skips the scan when `LValueHelper::removalKeptGraph()` shows that the removal cannot have changed the
reachable objects:

- The lvalue still holds the same container node. `ensureUnique()` replaces a shared container with a copy, and
  the copy is a node that no recursive set knows yet, so a copy always scans. The replaced node is held in the
  helper's temporaries until after the check, so its address cannot be reused by then.
- For a list or hash, the scan count is unchanged. Every container removal primitive decrements the count when
  the removed value needs a scan, and only the holder of the lvalue lock can change it, so an unchanged count
  after a pure removal means no scan-relevant value was taken.
- For an object, `qore_object_private::takeMember()` / `takeMembers()` report through
  `LValueHelper::objectRemoved()` whether any removed value needs a scan. An object's scan count cannot be
  used here: other threads can change the object's members through their own lvalues at the same time.

A removal navigates to the container, so the `RObject` that `robj` holds is whatever the path passed through
*before* the container — which is not necessarily the object the value is removed from, and for an object
reached as the value of a hash key or list element (`remove h.x.a`) there is none at all. Without a root there
is no scan, and the object's recursive set keeps counting a reference that no longer exists, which lets a later
dereference collect the set while its objects are still held from outside it.
`qore_object_private::takeMember()` and `takeMembers()` therefore report the object with
`LValueHelper::objectRemoved()`, which makes it the scan root when the path supplies none.

An object's own lock is not taken while the lvalue that leads to the object holds another one (qore#9672): two
threads that change two objects holding each other would wait for each other. If the lvalue holds a lock, the
removal first finishes it (`LValueHelper::finishForCallback()`), which releases the lock and keeps the member
notifications, and then takes the member out of the object with a helper that holds nothing else: the object is the
scan root itself, as nothing on the path to it was changed.

When the path does supply a root, its scan enters the object and repairs the set - unless that scan is deferred
because the root has real references (see "The rrefs deferral"): `remove c.x.peer` in a method of the object holding
`c`, or through a `\var` argument while the frame holds the variable. The deferred scan is made from the root only
when its last real reference is released. Meanwhile the set of `x` still counts the removed reference as internal,
so the dereference of the removed value, or of a member of the set, compares the references left from outside the
set - the hash still holding `x` and its peer - with the stale `rcount`s, finds them equal, and collects objects that
are still referenced. `objectRemoved()` therefore also records any object other than the root that lost a value
needing a scan (holding a weak reference to it), and `~LValueHelper` scans from each of them when
`RSetHelper::deferred()` reports that the root's scan was deferred. An assignment needs no such rule: its root is the
innermost `RObject` on the path, the one whose member changed, and deferring its scan invalidates that object's own
set. `examples/test/qore/misc/dgc-deferred-scan-sets.qtest` covers member and slice removals and a removal that
leaves a smaller cycle.

**The values a write replaced or removed are released only after its scan.** Until that scan has repaired them,
the recursive sets they belonged to still count the edges that pointed at them. Released before it, a removed
value was dereferenced against those counts: in `root.peer.peer = new Leaf()` on a cycle `root <-> peer` whose root
a list (or a local variable) holds, the root's one remaining reference - the list's - equalled its `rcount` of 1,
the peer's reference from the root equalled its own, and both were collected while the list still held them.
`~LValueHelper` releases its temporaries after the scan, and `qore_object_private::setValueIntern()` releases the
old value after its scan. A removed value the scan does not reach only keeps a reference from the helper while the
scan runs, which makes it look held from outside. The `cut-list` and `cut-api` shapes in
`examples/test/qore/misc/dgc-scan-avoidance` cover it.

Removing an object, or a container, closure or reference that needs a scan still scans, because dropping an
edge can make a cycle collectable. `delete` needs no special case: deleting an object removes a value that needs
a scan. Any other removal (`lvh.remove()` of the whole value, or an unexpected container type) keeps the
conservative scan.

`QoreTypeSafeReferenceHelper::removeHashObjKey()`, the public C++ API, applies the same rule. The same helper can
also hand out the value for changes it cannot see (`getUnique()`, and `qore_type_safe_ref_helper_priv_t::get()`)
or change it in other ways (`assign()`, `setObjKey()`, `moveToHashObjKey()`). Each of these calls
`LValueHelper::disableRemovalScanSkip()`, so a helper that was used for anything but removals always scans.

Debug builds count the scans started by lvalue operations per thread (`dbg_get_lvalue_scan_count()`), and
`dbg_ref_remove_key()` / `dbg_ref_set_unique_remove_key()` call the public reference helper API;
`examples/test/qore/misc/dgc-remove-scan/dgc-remove-scan.qtest` uses it to check every removal kind in each
execution mode and from a compiled module, along with cycle collection after removals that skipped the scan.

### Object counts up the lvalue path

`~LValueHelper` writes the change of the target's object count to the container holding it, and the change of each
container's count to the container before it on the path (`ocvec`), then scans from `robj`. It does so from the
values that the containers hold when it runs, also when the operation raised an exception: an operation can raise
after it changed a container (a hash or list merge that stores an element, then refuses the next one), and the change
stays, so the counts above it and the recursive set of the object holding them must follow it (issue #7322).

A weak reference does not count for the container that holds it (`needs_scan()` is false for it), so the change of a
container reached through a weak reference (`ObjCountRec::shared`) is not written to the entry before it, which can
even be the container itself (`c.holder.wk.k = 1`, where `wk` is a weak reference to `c.holder`: issue #7321). A path
that crosses a weak reference can come back to containers that are already on it, and then go down again through the
containers below them (`c.holder.inner.wk.inner.k`, where `wk` is a weak reference to `c.holder`). On a path with a
weak step, `LValueHelper::writeWeakPathChanges()` writes each edge from a holder to a container that it holds strongly
once, and from the bottom up: an edge is written when the edges from the container to the containers it holds on the
path have been written, so that the container's change is final. Each entry compares the count its container had when
the path reached it with the count it has now, and a container has one strong holder, so the edges form a tree. The
edge from the last container to the lvalue's value is not written again: the helper wrote the change of the value to
that container first. A path without a weak step writes its entries from the end, as before. The containers that hold
a container reached through a weak reference strongly but are not on the path do not see a change made through it
(issue #7318).

### A write inside a set that a real reference holds

A write at an object X that has no real reference itself scans from X, which walks X's whole recursive set - in
`root.peer.x = v`, with `root` held by a local variable, every write walks the set of `root` and `peer`. But if a
member P of X's set has real references, every member is live: P reaches all of them. And when the write removed
no edge between members, P still reaches X after it, and so reaches whatever the write added. The write's scan is
therefore handed to P (`RObject::deferScanToPinnedMember()`): P's scan is deferred as if P had been written
(`checkDeferScan()`, which also marks the set stale), and it is made when P's last real reference goes, starting
inside the set and reaching X and the new values. Until then the set is kept, as any stale set is.

- The write qualifies only if it removed nothing that a recursive set can count: every value it replaced or
  removed either needs no scan or is an object in no recursive set, and no value was removed from another object
  (`objectRemoved()`). This is decided in `~LValueHelper` before the removed values are released. A write that
  replaces an edge between members (`root.peer.peer = ...`) is scanned as before: P might no longer reach X.
- P is found under X's r-section, which keeps X's set in place, among the members of the set with real references
  (`RSet::findPinnedMember()`, which caches the last one found - the members of a set never change, and the set
  holds a weak reference to each), and is held with a weak reference while its scan is deferred. `checkDeferScan()`
  checks its real references again under its lock: if the last one has just gone, the write scans as usual.
- A set with an object whose values can change without a scan (Pattern B private data) never hands a write over.

The `member` shape in `examples/test/qore/misc/dgc-scan-avoidance` goes from 300 objects walked to 0, and one scan
of the set when the root is released; `pinned-cut` (a write that cuts the cycle is scanned), `pinned-close` (writes
that close new cycles back to the root, found by the root's scan) and `concurrent pinned writes` cover the rules.

### Closed recursive sets: the region a scan does not enter

A scan costs time linear in the graph reachable from its root, so a short-lived object that merely references a
long-lived one makes every one of its dereferences walk the whole long-lived graph. Nearly all of that work
re-derives a result an earlier scan already committed.

A recursive set is **closed** when every reference held by every node of its component — its objects,
closure-bound variables, lists, hashes, closures and references — points at another node of the same component.
Nothing in a closed set can reach a node outside it, so no cycle through it can include a node that a scan
started elsewhere is examining, and its membership and `rcount`s are already computed. A scan that reaches one
of its objects therefore records the reference as leaving the scanned graph and does not follow it
(`RSetHelper::checkNode(RObject&)`), which is also what keeps the *referring* component from being called
closed itself. `RSetHelper::findClosedComponents()` decides this at commit time and `RObject::setRSet()` records
the set in `rclosed`, which is read without a lock and only ever compared, never dereferenced. The scan always
enters the set it started in (`root_rset`): that set is the one being recalculated.

**The invariant that makes this safe: any change to a node of a closed set takes the set out of the closed
state.** Three rules establish it:

- An assignment through an lvalue runs its scan with `robj` set to the innermost `RObject` on the path, i.e. the
  object or closure-bound variable whose member changed, so the scan enters that object's set. A list or hash
  node of the set is reached only through such an `RObject`: any other holder gives the container a second
  reference, and `ensureUnique()` then copies it rather than changing the set's node.
- A removal's root is not necessarily in the set it changes (see above), so
  `qore_object_private::takeMember()` / `takeMembers()` call `RObject::clearRSetClosed()` whenever they take out
  a value that needs a scan.
- Values in a private data container (Pattern B below) are changed by the container's own methods, which make no
  scan of the object at all, so `RObject::valuesCanChangeWithoutScan()` keeps a set containing such an object
  from ever being marked closed.

Invalidating a set clears the mark for every member (`RSet::invalidateIntern()`), and so does marking it stale
when a scan of a member is deferred (`RObject::markRSetStale()`), so a set that is rescanned, collected, torn down
or changed under a deferred scan is never left marked. Nothing else may mark a set closed: a set whose mark outlives a
change to one of its nodes describes a graph that no longer exists, and the cycles through it are then never
found.

Debug builds count the objects that scans have entered in the current thread
(`dbg_get_scan_object_count()`), which measures what a scan actually walked;
`examples/test/qore/misc/dgc-closed-sets.qtest` uses it along with collection checks for each of the rules
above. They also count the references that scans have followed (`dbg_get_scan_edge_count()`), which is the work of
the scans and grows with the size of the graphs they walk; `examples/test/qore/misc/dgc-graph-components.qtest` and
`examples/test/qore/misc/reference-arg-binding.qtest` use it to check that work without timing it.

### Closed regions: already-scanned subgraphs a scan does not enter

The closed-set rule above only covers a set with no edge leaving it. Real graphs are mostly directed acyclic graphs
of small cycle sets and set-less objects - shared `$ref` schemas referenced from many parents, a schema object in a
2-cycle with its cached data type, generic field and type objects - and storing a reference to one in a new holder
walked the whole graph on every write, although nothing in it refers to the holder. Loading
`AzureOpenAiDataProvider` walked 7.5M objects in 24,000 scans.

A scan that commits has found the strongly connected components of everything reachable from its root. A component
other than the root's cannot reach the root: if it could, it would be in the root's component. The commit
(`RSetHelper::assignRegions()`) records as one **closed region** (`RRegion`) every component that is also *sealed*:

1. it is not the root's component;
2. none of its nodes is open (an object the scan could not enter, Pattern B private data -
   `valuesCanChangeWithoutScan()` - or a closure-bound variable, which its frame can write without a scan:
   `RObject::canBeInRegion()`), and
3. every edge from it leads to a sealed component, to an object of a region the scan skipped because it was current
   (recorded in the region's `deps`, each referenced), or to an object of a closed set the scan skipped (recorded in
   `closed_deps`, each held with a weak reference: a closed set reaches nothing outside it for as long as it is
   closed).

Tarjan's algorithm completes a component after every component it references, so sealing is decided in one pass in
that order. Every object of a sealed component gets the region, with its component number (`RObject::region_word`,
`region_comp`); an object of a component that is not sealed gets none.

**Current.** A region is current while its `invalid` flag is clear, the untracked-edge epoch is the one it recorded,
every object in `closed_deps` is still in a closed set, and every region in `deps` is current. `RSetHelper::
regionCurrent()` decides it lazily the first time a scan reaches an object of the region, with an explicit stack and
a memo for the rest of the scan: the cost is the regions reached, not the objects in them. The flag is set by:

- `RObject::edgesAdded()` - the scanning writers before their scan, and `qore_dgc_value_stored()` for values a
  Pattern B container stores (see "Knowing that a set's counts are current") - an **added** edge ends the region of
  the object that holds it;
- `RObject::setRegion()` when a later commit takes an object out of the region: the region's other objects can
  still reach it, and it no longer tracks its edges.

A **removed** edge never ends currency: it cannot make a node reach a root it could not reach before. An object that
is destroyed releases its reference to the region without ending it.

**Deciding currency once.** Every event that can make a current region stop being current increments the global
count `RRegion::invalidations` after it is made: a region's `invalid` flag set for the first time
(`RRegion::invalidate()`), an object of a closed set losing its `rclosed` flag (`RRegion::closedSetLeft()`, from
`RObject::setRSet()`, `RSet::clearClosed()` and `RSet::invalidateIntern()`), and an untracked edge. `regionCurrent()`
reads the count before it decides anything and stores it in the region's `current_at` when it finds the region
current. A region whose `current_at` is the count read by a later scan, whose flag is clear and whose epoch is current
is current without its `deps` being walked: nothing that could change that has happened since. Without this, a chain
of objects built head first (`n.next = head; head = n;`) adds a region per object, depending on the previous one, and
the scan made when the previous head is released walked the whole chain of regions every time, so building a chain of
n objects took O(n^2) time (20000 objects: 14.8 s; 100000 objects now take about 0.2 s).
`examples/test/qore/misc/dgc-region-chains.qtest` counts the regions walked (`dbg_get_region_walk_count()`, debug
builds) and checks that changes inside such a chain are still seen. The count is a single global atomic, incremented
at most once per region, closed-set change or untracked edge; any event anywhere makes every region be decided by
walking again, which is the cost every scan paid before.

**Skipping.** `RSetHelper::checkNode(RObject&)` does not enter an object whose region is current, unless the object
is in the root's own component of the root's region: the root's region can be current when the scan is a rescan
rather than a write, and the root's component has to be walked to find its cycles. An object of another component was
reached from the root and is not in its component, so it cannot reach the root. The skipped edge makes the referring
component not closed (`ScanNode::refs_skipped`), as a skipped closed set does, but lets it be sealed in turn.

**Locking.** `edgesAdded()` is called without the object's other locks - Pattern B containers call it under their
own - so the region pointer is guarded by bit 0 of `region_word`, a spin lock held for a few instructions with
nothing acquired inside it. `rlck` cannot be used: a commit holds r-sections, and a dereference can hold `rlck` while
waiting for `rref_wait`, which a deferral releases only after taking the object's write lock. The scan holds a
reference to the root's region for the pointer comparison, as a commit in shared mode can replace it meanwhile.

**Races.** An edge added to a sealed object after the scan read its generation (`edge_gen`, Phase 4) may not have
been seen: the commit assigns the region first and then compares each sealed object's generation with the one the
scan read, and marks the region invalid if one moved. `edgesAdded()` advances the generation before it reads the
region, and both use sequentially consistent operations, so one of the two sees the other.

**Lifetime.** A region is referenced by each of its objects and by each region that depends on it. A region only
depends on regions that existed before it, so the references cannot form a cycle, and a chain of them is released
iteratively (`RRegion::deref()`).

`examples/test/qore/misc/dgc-scan-avoidance` has the shapes, in each execution mode and from a compiled module:
`dag-holder` (a tree stored in 100 new holders: 8,600 objects walked in the compiled tiers before, 101 now),
`dag-holder-cyclic` (each node in a 2-cycle: 4,300 before, 102 now), `dag-back-edge` and `dag-dependent-back-edge`
(an edge added deep inside a region, and inside a region another depends on: the cycles are found and collected),
`dag-epoch` (a reference stored in a Queue ends every region), and `concurrent region writes`.
`examples/test/qore/misc/dgc-unchanged-sets.qtest` checks that a scan skips a current region and that a set is still
confirmed in place once the region has ended.

### A scan that finds the set already in place leaves it alone

A scan that cannot skip a recursive set still usually finds exactly the set that is already there. Replacing it
with an identical one is not free: `RSet::invalidateIntern()` releases the weak reference the set holds to every
member and removes the watches of its nodes, a new `RSet` is allocated and every member's weak reference and
each node's watch are taken again, and every object the scan entered is written. The last part is what costs
under load, because it makes every scan a writer of every object it reached.

`RSetHelper::findUnchangedComponents()` compares each component with the set its objects already have: the same
set for every object of the component, the same `rcount` for each of them, the same closed state, and the same
lists, hashes, closures and references with the same internal counts. When they match, `commit()` creates no set
and calls `RObject::confirmRSet()` in place of `setRSet()`: the set, its watches and `rcount` are left alone and
only the scan generation advances, so a scan waiting for the object still sees that its set is current. An
object in a component without a cycle that already has no set is left alone the same way.

`confirmRSet()` does refresh the reference count that `rcount` was computed against, and only when it has moved.
`RSet::canDelete()` compares a member's live reference count with that snapshot to tell a stale verdict from a
genuine reference from outside the set, and a snapshot left behind by an earlier scan makes that test read a
graph that no longer exists.

`prepareCommit()` skips a component that is left in place: the members of a set that is not being replaced do
not have to be locked for an invalidation that will not happen. When *no* component changed, `commit()` has
nothing to invalidate, create or replace, so it confirms and releases each object in one pass instead of the
four it makes when it has sets to assign.

**Only the object a scan started at, and the objects at which other scans are in progress, advance their scan
generation when nothing changed.** `RScanHelper` samples the generation of the scan's own root and of no other
object, so that is the only one a waiting scan reads. A scan that changed something still advances the generation
of every object it entered — that is what stops the scans waiting on those objects from repeating work and making
every scan in flight restart, and such a scan holds the r-section exclusively anyway. Writing the generation of
every object of a shared graph, in every scan that changed nothing, would cost a contended cache line per object
per scan; that write was 21% of an eight-thread read-only scan before it was removed. The objects at which a scan
is in progress (`RObject::scan_awaiting`, a relaxed load of a line the confirmation writes anyway) are the ones
whose scans would otherwise walk the same set again after waiting; see "A scan waits for the scan it collided with
to complete".

Debug builds count the recursive sets that scans have created (`dbg_get_rset_create_count()`), and
`examples/test/qore/misc/dgc-unchanged-sets.qtest` uses it to check that a second scan of an unchanged graph
creates none, that a new cycle still gets one, and that a set left in place is still collected and keeps the
watch of a node held from outside it.

## Scan locking: how the scanner stays deadlock-free and convergent

A scan (`RSetHelper`, `lib/RSet.cpp`) walks an arbitrary object graph and needs the r-section of every object
it reaches, in whatever order the traversal finds them. **It never blocks for a lock another thread could in
turn be waiting on** (it does wait for shared holders, which cannot wait; see below). Every lock a scan takes
is a try-lock:

- `tryRSectionLockNotifyWaitRead()` (`lib/RSection.cpp`) registers an `RNotifier` against the conflicting owner
  and returns `-1` rather than waiting.
- Pattern B private-data scanners (below) use `trylock()` and skip a contended container, making the scan due
  again; see "A container that a scan finds locked".

On a conflict the scan **rolls back** — releasing every r-section it holds — waits, and starts over. It waits until
the scan it collided with has completed, or, when the conflicting owner is not a scan, until that owner releases
the lock (see "A scan waits for the scan it collided with to complete"). Because a waiting scan holds nothing, no
scan can collide with it, and no lock ordering has to be maintained across a graph whose shape is only discovered as
it is walked.

Two fields on `RObject` make the restart loop terminate:

| Field | Role |
|---|---|
| `rscan` | The scan lock: the TID of the thread scanning this object. One scan per object at a time; other threads wait for it. |
| `rcycle` | The scan generation: incremented by `setRSet()` for every object a scan commits, and by `confirmRSet()` for the root of a scan that changed nothing and for every object it entered at which another scan is in progress (`scan_awaiting`). |

`RScanHelper` samples `rcycle` **before** waiting for `rscan`, and the sampled value is compared with the
current one after **both** waits — after acquiring the scan lock, and after waiting for a conflicting
transaction. A changed generation means another thread has already committed a scan that included this object,
so its recursive set is current.

**A scan of an object must run at most once per generation, on both wait paths.** Skipping a superseded scan is
not an optimization. A scan locks the r-section of every object it reaches, so a redundant scan forces every
other scan in flight that reaches any of those objects to abort and restart. When many threads dereference the
same object — every accepted connection releasing a local that holds a shared server object, for example — the
restarts stop converging: every thread sits in `RNotifier::wait()`, no scan finishes, and the work those
threads were doing never resumes. Native stacks then show many threads parked in `RSetHelper::RSetHelper()`
with nothing running, which reads like a deadlock but is the restart loop failing to converge.

### A container that a scan finds locked

A Pattern B container reports its values to a scan under its own lock, and the scan only tries that lock: blocking
could deadlock, as the lock can be held by a thread that waits for something the scan holds (a module's container
can run Qore code under its lock, and a scan on the same thread can try a lock that the thread holds). A scan that finds the lock held cannot read the
values, so it does not see the edges they make, and the dereference that made the scan has already taken the scan
due at the object (`deferred_scan`). Skipping the values used to be all there was to it, on the assumption that a
later scan would read them; but nothing made one due, and a cycle that only the container's values closed was never
found. The async I/O controller pushes a poll operation's result to the operation's own result Queue on its I/O
thread while a callback worker releases the controller's reference to the Queue's object: the worker's
dereference consumed the scan due that the push had made, found the Queue's lock held by the push, committed no
set, and the operation and its Queue were never collected (`asyncio_queue_gc.qtest`, 10 of 1024 runs under load
on Alpine).

A scanner that finds its container's lock held therefore calls `RSetHelper::containerContended()` (a module's
`scanValues()` calls `QorePrivateDataScanner::contended()`), which does three things:

- `RObject::privateScanContended()` makes the scan due again at the object (`deferred_scan`), so that its next
  dereference that finds no real reference scans, and reads the container once its lock has been released;
- the same call marks an edge added (`edgesAdded()`), so that a recursive set the scan records for the object,
  which does not count the container's edges, is not trusted for a verdict of "cannot delete" until a scan has read
  them;
- the scan's commit advances no scan generation (`RSetHelper::contended`): a scan of the object waiting for this
  one would otherwise take its result as current (`RScanHelper::needScan()`) and skip the scan that reads the
  container, after consuming the scan due itself.

The thread that held the lock can release it and dereference the object between the scan's try and its mark: that
dereference would find no scan due, and the mark would come too late for anything to act on it. The dispatcher in
`qore_object_private::scanMembers()` therefore counts the try before any container's lock is tried
(`RObject::private_scan_tries`, `PrivateScanTryHelper`, with a sequentially consistent fence), and a dereference
treats a non-zero count as a scan due (`RObject::tryFastDeref()`, `RObject::deref()`). A dereference made after the
lock has been released finds the count or the mark. The count is a 16-bit atomic in the padding after
`scan_wrote`, so no member of `RObject` or `ClosureVarValue` moves; a thread counts one try at a time, and
`MAX_QORE_THREADS` is below its range (asserted in `lib/RSet.cpp`).

The scan made due is made by a later dereference of the object, so a thread that operates on a container whose
values can close a cycle holds a reference to the container's object for the duration, as every Qore method call
does and as the C++ API's callers that pass the object do; its release is that dereference.

`ut_contended_queue_scan()` in the C++ unit tests (`asyncio_unit_tests.qtest`) holds a push with the queue's lock
(`qore_dbg_queue_push_locked_hook`) while another thread's dereference scans; `ut_contended_queue_scan_window()`
also holds the scan between finding the lock held and making the scan due (`RObject::dbg_scan_contended`) while
the pushing thread releases the last reference from outside the cycle, and checks that its dereference has a
decision to make (`RObject::dbg_deref_decides`).

### Every abandoned pass registers the notification its retry waits on

The restart loop in `RSetHelper::RSetHelper()` is deliberately unbounded: a scan that loses a race has to keep
trying until it wins. What makes it terminate is not a retry limit but the wait before each retry: for the scan
the pass collided with to complete, or `RNotifier::wait()`, which blocks until the owner of the lock the pass
could not take releases it. Every path that abandons a pass therefore goes through
`tryRSectionLockNotifyWaitRead()` or `tryRSectionLockSharedNotifyWaitRead()`, which record the scan holding the
lock or register that notification before returning `-1`: `RSetHelper::getNode()` when it cannot enter an object's
r-section, and `RSetHelper::removeInvalidate()` when it cannot lock a member of a set it has to replace.

**A pass must never ask to be retried without registering a notification or recording the scan it collided
with.** Such a retry has nothing to wait for, so `notifier.wait()` returns at once and the loop becomes a busy spin: the graph is walked from scratch,
abandoned at the same point, and walked again, at 100% CPU, forever. Nothing is written and no lock is held,
so from outside the process this is indistinguishable from a slow compile or a long-running script — a single
`qcc` invocation in this state consumed seven hours of CPU before it was noticed. `RSetHelper::retry_notified`
records that the notification was registered — it is not read back from the notifier, because the owner may
release the lock and clear the notification before the constructor looks at it — and the constructor asserts
it on every retry, so a new abandon path that forgets the notification fails immediately in a debug build
instead of hanging.

### A scan waits for the scan it collided with to complete

A scan that cannot take an r-section that **another scan** holds waits until that scan has completed — committed,
or found its work done by another — not until it releases the r-section. A scan releases every r-section it holds
at each rollback too, so a scan that waited for the release woke whenever the scan it collided with gave up a pass,
restarted beside it, and collided with it or with a third scan again. Scans of one large recursive set from
different roots kept doing that without end: no scan completed, `RScanHelper::needScan()` never found a
generation that had moved, and every thread doing the work that made the scans sat in `RSetHelper::RSetHelper()`.
A server process whose HTTP server connections, listeners and logger formed one set stopped answering requests
this way (issue #5561). 32 threads changing and scanning one set of 2,000 objects from their own members restarted
872 times per scan and took 150 s; with the scans waiting for each other to complete, they restarted 8 times per
scan, mostly for dereferences deciding verdicts, and took 7 s.

How it works:

- A scan has a sequence number (`RSetHelper::scan_id`), and an r-section it takes exclusively records it
  (`qore_rsection_priv::rs_scan`) until the scan releases it. An r-section held for anything else — a dereference
  deciding a verdict (`upgradeReadToRSection()`), or one held by a thread before its scan started, including the
  r-section granted on the thread's own write lock — records none.
- A pass that collides with a recorded scan (`setConflictIntern()`) registers no notification: it records the
  scan in `RNotifier::owner_scan`, rolls back and waits in `wait_scan_complete()` (`lib/RSet.cpp`) until the
  scan's thread runs another scan or none (`ScanSlot::scan`, one slot per TID like the hazard slots).
- A collision with anything else, including a write lock or an r-section waited for by a dereference
  (`rsection_waiting`), waits for the release, as before.

**The scans that wait for a scan stop waiting while it waits for a release.** The holder of a lock that is not a
scan's can be a thread waiting for this scan — a thread that held a write lock or an r-section before its own scan
started, and whose scan collided with this one — so a scan waiting for a release sets `ScanSlot::release_waiting`,
and the scans waiting for it start over, exactly as when every wait was for a release.

**A wait that would close a cycle is not made.** Two scans can each find an r-section the other holds before either
has rolled back; each would then wait for the other to complete. Every wait for a scan is registered in the slots
under one lock, and `wait_scan_complete()` first follows the scans that the scan it would wait for is waiting for:
if they lead back to the waiting scan, it starts over at once. The scans of the cycle are all waiting and hold
nothing, so it cannot collide with them.

**Why this cannot deadlock.** A waiting scan holds no r-section, so no scan collides with it; it holds its root's
scan lock (`RObject::rscan`) only while it waits for another scan (see "A scan that waits holds no lock"). A wait
for a scan is only registered for a scan that held an r-section at that
moment, so was running a pass; the waits form chains, no chain closes on itself, and each ends in a running scan,
which completes, waits for another running scan, or waits for a release — which ends the waits of the scans waiting
for it. Every wait that involves a lock other than a scan's is a wait for a release, as it always was. A scan
releases the scans waiting for it as soon as it has committed, before `waitHazards()`, which waits for other
threads' lock-free releases.

**A scan that waited takes the result of the scan it waited for when that result covers it.** A scan that
changes a set advances the generation of every object it entered, so the scans in progress at those objects find
their sets current (`needScan()`). A scan that changes nothing used to advance only its own root's generation (see
"A scan that finds the set already in place"), so the scans of other roots of the same set walked it again after
waiting. It now also advances the generation of every object it entered at which a scan is in progress:
`RObject::scan_awaiting` counts the scans started at an object, from before they sample its generation until they
complete. That is correct because the scan entered the object and followed every edge reachable from it, or found
it in a current region, and committed after the scan in progress sampled the generation: an edge changed before the
sample was changed before the committing scan entered the object, or the change would have waited for its
r-section. A commit that skipped a container it found locked advances no generation, as before.

Regression coverage: `examples/test/qore/misc/dgc-scan-collisions.qtest` makes three scans of one set collide
deterministically (`dbg_hold_scan()` holds a scan with its root locked, `dbg_rset_scan()` starts a scan from a
chosen member) and checks that a scan keeps waiting while the scan it collided with rolls back to wait for a third,
that both then take the third scan's result, and that 16 threads scanning one set from their own members complete;
`ut_dgc_scan_wait_cycle()` in the C++ unit tests checks that a wait that would close a cycle is not made and that a
wait for a scan waiting for a release ends.

### A scan that collides with a lock of a vanished thread fails

In a child process created with `fork()`, a copied object can have its r-section or write lock held by a thread of
the parent that does not exist in the child; nothing ever releases it, and that thread's scan never completes. A scan
that collided with it waited for ever, or retried at once at every collision when the child had reset the scan slot
of the vanished scan (issue #8345). The child never gives those TIDs to its own threads, so a holder recorded with one
is always a vanished thread (`qore_tid_vanished()`), and `setConflictIntern()` records that
(`RNotifier::owner_vanished`) instead of a notification or a scan to wait for. The scan then rolls back and fails
(`RSetHelper::failed()`): it commits nothing and neither waits nor retries, which is the one exception to the rule
above that every abandoned pass waits. A dereference whose scan failed decides nothing, as does one that finds the
r-section of its object held by a vanished thread (`upgradeReadToRSection()` returns false) or its write lock (the
read lock is not taken), and `RSet::canDelete()`
keeps a set with a member locked by one; the graph is not collectable in the child. The checks are only made where the
lock is found held. See design/fork-handlers.md, "What the child repairs", for the state of vanished threads that is
still not handled.

The counts that vanished threads leave in a copied object are dropped instead (issue #8349): the scans that held its
r-section in shared mode, the threads waiting for its r-section or its scan lock, with the waiters of the conditions
they wait on, and the scan lock itself. A shared scan only reads the graph, so the child can go on as if it had
completed; the graph is collectable in the child unless a vanished thread left an exclusive hold, a dereference in
progress or a read lock of its own in it. Each lock records the fork
generation in which a thread of the process last counted itself in it, and a thread counts itself only after making
that stamp current, so a stamp from an earlier generation means that every holder and waiter counted is a vanished
thread (`qore_rsection_priv::repairForkIntern()`, `RObject::repairForkIntern()`). See design/fork-handlers.md,
"Counts of vanished threads".

### A scan that waits holds no lock

A scan holds its root's scan lock (`RObject::rscan`, taken by `RScanHelper`) for as long as it runs, so that scans
of the same root run one at a time and a scan that waited for the lock can use the result of the scan that held it.
It used to keep the scan lock while it waited for a lock held by something other than a scan as well, and that wait
could close on itself: a thread that holds an object's write lock or r-section and starts a scan of the root waits
for the scan lock, while the scan holding the scan lock reaches that object and waits for the thread to release it.
Neither completes.

A scan waiting for a release therefore gives up its scan lock for the wait (`RScanReleaseHelper`), and takes it again
before it checks the generation, so a scan of the same root made meanwhile is used (`needScan()`); it keeps the scan
lock only while it waits for another scan to complete, which holds no lock it could need. The rule is the same as
for r-sections: whatever a waiting scan holds is something no thread it waits for can need.

Reaching this takes a thread that starts a scan while it holds a lock on an object the scan reaches - code that
releases a reference under an object's write lock, which Qore code does not do (see "A scan may be re-entered under
a write lock the calling thread already holds"): no scan of the DGC, closure, thread, HTTP, WebSocket or async I/O
tests entered an object through a lock its thread held before the scan. The case "a scan waiting for a lock gives up
its scan lock" in `dgc-scan-collisions.qtest` makes it deterministically with `dbg_rset_scan_locked()`, which scans
while holding another object's write lock, and never returns with the scan lock kept.

### Scans that change nothing share the r-section

A scan is a reader of the graph: it needs the objects it walks to hold still, not to have them to itself. Only
a scan that has to assign a recursive set needs the r-section exclusively, and after the previous section most
scans assign none.

`tryRSectionLockSharedNotifyWaitRead()` takes the r-section alongside other scans while still excluding
writers and exclusive holders, so threads scanning the same unchanged graph proceed at the same time instead of
aborting one another. When `findUnchangedComponents()` reports a component the scan would have to change, the
pass has recorded nothing: the scan rolls back and starts over with `exclusive` set, which is the protocol
exactly as it was before.

**Which mode a scan starts in is a prediction, because guessing wrong costs a second walk of the graph.**
`RObject::scan_wrote` records whether the last scan rooted at that object had to assign a set, and the next
scan started there uses it: an object whose graph has settled keeps finding the same sets, and an object that
is having a cycle built around it keeps changing them. It is true to begin with, because the first scan of a
new object nearly always assigns a set — which is exactly the case where starting shared would walk everything
twice.

Two rules keep the writing pass from being starved:

- An exclusive acquisition **waits** when the only conflict is shared holders, instead of registering a
  notification. That wait always ends: shared holders are scans, a scan never blocks (it releases every lock it
  holds before waiting on its notifier) and never takes an `RSet` write lock, so it cannot be waiting for
  anything the waiting scan holds. A conflict with a writer or with another exclusive holder still rolls back
  and waits on the notifier, because those can hold locks that the scan would have to wait for.
  The release that frees the r-section (the last shared holder leaving, or an exclusive holder) wakes **every**
  waiter (`qore_rsection_priv::wakeRSectionWaitersIntern()`), not one: a woken waiter can find the write lock or
  the r-section taken by another thread before it checks again, and then rolls back and returns, so a single
  wakeup would end with it and leave the other waiters asleep on a free r-section, with `rsection_waiting` keeping
  every later scan out (qore#7717). Each woken waiter checks its condition again and waits again if it still
  cannot proceed; the wakeup is made only when `rsection_waiting` is set, so an uncontended release is unchanged.
- While any thread waits for the r-section (`rsection_waiting`), `tryRSectionLockSharedNotifyWaitRead()` admits
  no new scan. Without this, a stream of read-only scans could keep both a writing scan and
  `qore_object_private::customDeref()` out of the r-section indefinitely, and collection would stop.

`RObject::scan_edge_gen` is atomic because two scans in shared mode can confirm the same set at once, and the
assertions that a scan holds the r-section of the object it is walking accept either mode
(`RSectionLock::checkRSectionHeld()`).

`examples/test/qore/misc/concurrent-cycle-scans.qtest` runs read-only scans beside scans that change the graph;
starvation there shows up as a test case that never returns.

### A dereference that has nothing to decide takes no lock

Almost every dereference of an object has no collection decision to make. The object is in no recursive set,
so there is no set to consult and nothing to collect, and the dereference returns having done nothing. That
outcome is the overwhelmingly common one: the reference a method call frame holds on `self` is released this
way on every call.

`qore_object_private::customDeref()` used to reach that outcome through the **exclusive** r-section. It took
the read lock, upgraded to the r-section with `QoreSafeRSectionReadLocker::acquireRSection()`, read `rset` and
`rcount`, and returned. The ordering was inverted: the lock was taken in order to read the state that decides
whether the lock was needed. Because `upgradeReadToRSection()` waits while `rs_tid != -1 || rs_shared`, every
thread calling *any* method on an object shared between threads serialized on that object — whatever the
object holds, whatever the method does and whether or not a scan was ever needed. Throughput on a shared
object peaked at four threads and went negative beyond it, while the same workload on a static method scaled.
This is the singleton, manager, registry and cached-table shape. `ClosureVarValue::deref()` had the same
shape for a variable captured by more than one closure, and took the r-section exclusively from the start.

Both now decide on a plain atomic load of `rset`:

- `RObject::rset` is `std::atomic<RSet*>`. It is still written only under the r-section held exclusively, by
  `setRSet()` and `removeInvalidateRSetIntern()`.
- **A null `rset` implies `rcount == 0`.** `setRSet()` is the only function that assigns a non-zero `rcount`,
  and it is passed 0 whenever the set is null (asserted there); `removeInvalidateRSetIntern()` clears both. Each
  publishes `rset` last, with release ordering, so a dereference that reads the pointer with acquire ordering
  never pairs it with the other value's previous state.
- A dereference that reaches the decision has already established `ref_copy != 0`, so `rcount != ref_copy`
  follows from a null set and the comparison never has to be made. The only other input is the deferred-scan
  flag, which `RObject::deref()` captured under `rlck` before any of this.

So a null set plus no deferred scan means "nothing to do", and that is read with no lock at all. Anything
else takes the read lock and the exclusive r-section exactly as before, and reads the state again there.

### Releasing the reference without `rlck`

Deciding that there is nothing to do is only half of it: releasing the reference used to take the object's `rlck`
mutex three times per method call (`QoreObject::customRef()`, then `RObject::deref()` and `RObject::derefDone()`),
plus two atomic operations on the weak reference count for the guard at the top of `customDeref()`. On a shared
object that mutex is one more lock every calling thread contends for. `RObject::tryFastDeref()` now does the whole
dereference with no lock:

- It decides **before** releasing the reference: no recursive set (`rset`), and no deferred scan due - a deferred scan
  is only made by a dereference that finds no real reference left, so `deferred_scan` matters only while `rrefs` is
  zero. Those are exactly the cases in which the locking path does nothing.
- It then releases the reference with one atomic decrement. If other references remain it returns, and it never
  touches the object again, so it does not register as a dereference in progress (`ref_inprogress`): the only reason
  to register is to make a deleting thread wait for a dereference that still uses the object.
- If it released the **last** reference, the thread becomes the deleter: `robject_dereference_helper`'s released-last
  constructor registers it under `rlck`, and the deletion waits for other threads' dereferences in progress as
  before. Those registered in the same critical section in which they released their references, before this one
  reached zero, so taking `rlck` orders it after them.
- A **real** reference is taken from `rrefs` there only while other real references remain (a compare-and-swap that
  never takes `rrefs` to zero). The last real reference goes through `rlck`, because it has to wait for rset
  invalidations in progress (`rref_wait`) and may have to make the deferred scan. `derefRealIntern()` decrements
  with a compare-and-swap too, so a concurrent lock-free decrement cannot make it the one that reaches zero without
  having waited.
- The real reference and the reference are two counts, released one after the other, so the other real references
  can all be released between the two: another thread's dereference finds no other real reference left, takes the
  last one in the locking path, and releases its reference there while this one has released only its real
  reference. The lock-free release of the reference is then the last one, and the thread becomes the deleter as for
  a weak reference. Two method calls on a shared object that return at the same time do this; the lock-free path
  used to assume it never released the last reference, so the object was never deleted (an assertion in debug
  builds).
- Taking a reference (`customRef()`, `realRef()`, `startCall()`, `ClosureVarValue::ref()`) is a plain atomic
  increment. Marking an object held in a local variable as a real reference (`setRealReference()`, which every
  method call does for `self`) is one too, and unmarking it (`unsetRealReference()`) follows the rule above: a
  compare-and-swap while other real references remain, `rlck` and `derefRealIntern()` for the last one. `qore_dgc_node_dereferenced()`, which takes a reference only if the member still has one, does it as a
  compare-and-swap now that references can reach zero without `rlck`.
- The weak-reference guard in `customDeref()` is only taken on the locking path, which is where scans can cascade
  back into the object.

Taking and releasing the reference that a method call holds on a shared object in no cycle therefore costs one
atomic increment and one atomic decrement of its reference count (two of each for a real reference) and a few plain
loads.

A release that skips the decision this way can supersede the count of a dereference that is scanning the object,
whose scan has not committed the set yet: the r-section does not order the two. That dereference decides with the
current count after its scan instead of leaving the decision to the release; see "A count superseded by a release
that decided nothing". The error in the other direction cannot happen: a stale *non-null* read only costs one
unnecessary upgrade, and the slow path re-reads everything under the r-section. The fast path may only ever decline
to skip, never skip wrongly.

Debug builds count the r-section acquisitions made by dereferences per thread
(`dbg_get_deref_rsection_count()`);
`examples/test/qore/misc/dgc-deref-fast-path.qtest` asserts that method calls on a shared object outside a
cycle take none, that an object inside one still does, and that cycles built around an object and through a
captured variable are still collected.


### A lock-free release and a scan that commits a set: hazard slots

`RObject::tryFastDeref()` decides before it releases: it reads `rset` (null), then releases the reference with one
atomic decrement. A scan made by another thread can commit a recursive set for the object between the two, and the
dereference that made the scan can read the object's count in `RSet::canDelete()` before the decrement lands:

1. thread A releases a reference to member X of what is about to be a cycle, reads `rset` as null and is
   descheduled before its decrement;
2. thread B releases its reference to another member Q; the scan due at Q finds the cycle and commits a set for Q
   and X; `canDelete()` reads X's count, which still includes A's reference, finds X held from outside the set and
   keeps it;
3. A's decrement lands: X now has only the reference from inside the set, but A decided nothing, and no other
   dereference follows, so the cycle was never collected.

"A count superseded by a release that decided nothing" covers the dereferencing object's own count, not the counts
of the other members of the set it decides for. Closing this window has to cost the lock-free release more than its
decrement, as nothing that a scan does can tell a release that is still to land from a reference that is held. Each
thread therefore has a **hazard slot** in which its lock-free releases are published, and a scan that commits a set
waits for the releases that its slots show in progress:

- **Publication.** The release writes the object's address to the thread's slot (after advancing the slot's
  generation, see below), issues a sequentially consistent fence, and only then reads `rset`; after its decrement it
  clears the slot. The commit publishes the sets and the scan issues a fence of its own before it reads the slots
  (`RSetHelper::waitHazards()`), so for each release either the release reads the new set and takes the locking path,
  or the scan reads the release in its slot. A release that read a set takes the locking path as before.
- **The scan's wait.** A commit records each object that it put in a set when the object had none (`newly_set`);
  only those can have a lock-free release in progress that read no set. After its commit, and before any verdict is
  made with their counts, the scan reads every registered slot, and for one that shows one of those objects it waits
  on a condition variable until the slot is cleared, or until its generation moves. It marks the slot with
  `HAZARD_WAITER` (a compare-and-swap, under the lock of the waits) before it waits, and the releasing thread's clear
  reports the mark and notifies the waits under the same lock, so the notification comes after the scan waits.
- **The clear is an exchange.** A release that read its slot, found no mark and then stored 0 would overwrite a mark
  made in between, and the scan that made it would wait for ever: the clear has to report the mark it replaces in
  the same atomic operation. A lock-free release therefore costs a fence and an exchange on its own slot more than
  its decrement; neither touches the object's cache line, so releases of a shared object do not contend more than
  before. Measured on x86_64 (release build, a reference taken and released in a loop): 9.9 ns before, 18.4 ns with
  the slot on one thread; 27.4 ns and 29.1 ns with 8 threads releasing references to one object. A weak reference
  held across the release, the other sound way to close the window, costs as much on one thread and 75 ns with 8
  threads, as its two atomic operations are on the shared object's line.
- **The generation.** The release advances its slot's generation before it publishes; the scan reads the object and
  then the generation, and waits only for the publication it saw. A thread that keeps releasing references to the
  object with no lock (each of which now reads the set and takes the locking path) cannot keep the scan waiting.
- **Liveness.** The releasing thread holds no lock between its publication and its clear, and runs nothing there
  that can block it or end it: the loads, the decrement and the exchange, with no cancellation point (Qore's thread
  cancellation and `thread_exit` act at statement boundaries; the `pthread_cancel()` made at process exit is deferred).
  A thread cannot end with its slot set, and a descheduled thread only delays the scan until it runs again. The scan
  holds the scan lock of the object that it started at while it waits, and the r-sections of the graph have been
  released by the commit.
- **Registration.** The slots are a static array with one slot per TID, as many as the thread list has entries
  (`MAX_QORE_THREADS`), each alone in its cache line (64 bytes; 128 on aarch64), so a page is only touched once a TID
  in it has been used. `ThreadEntry::activate()` registers the thread's slot when it creates the thread's Qore data, on
  the thread itself (background threads, the main thread, foreign threads and the signal thread), and
  `QoreThreadList::deleteData()` and its variants unregister it before deleting the data. A scan reads the slots up to
  the highest TID that has registered one: about 0.4 ns per slot per commit that put objects in a set.
- **fork().** The lock and condition of the waits (`HazardWait`, `"hazard_wait"`) have a fork handler, and its child
  handler clears the slots of the threads that do not exist in the child, as the scan completion wait's handler
  resets their scan slots (see design/fork-handlers.md, "What the child repairs"). A release that another thread had
  published never ends in the child: a scan of the child would wait for it for ever, and a thread of the child that
  gets its TID would find the slot in use. The reference that it did not drop stays counted in the copy of the object.
- **Threads with no slot.** A native thread that is not registered with Qore, and a thread whose Qore data is being
  deleted, have no slot; their releases take the locking path, which decides under `rlck` after the decrement and needs
  no slot. `ut_unregistered_thread_release()` checks that a native thread's releases take the locking path, that a
  registered thread's take the lock-free path, and that both, made at the same time on one object, release every
  reference once.

`ut_fast_release_during_member_scan()` in the C++ unit tests (`asyncio_unit_tests.qtest`) holds the lock-free
release of X between its decision and its decrement (`RObject::dbg_before_fast_release`) while this thread's
dereference of Q commits the set; the scan's wait (`RObject::dbg_hazard_wait`) lets the held release continue, and
the two-Queue cycle is collected. Both hooks are only in debug builds.

### A dereference keeps its object allocated until it returns

`RObject::derefDone()` makes a deleting dereference wait for the dereferences of other threads, but not for the
ones its own thread has in progress further up the stack (`deref_inprogress_own()` in `lib/RSet.cpp`): a
dereference re-entered on the same thread cannot finish until the inner one returns, so waiting for it would never
end. A dereference therefore cannot rely on its registration to keep the object allocated. Once it has released its
own reference, the only thing keeping the object alive is somebody else's reference, and on the same thread that
reference can go away underneath it:

- the scan it starts holds references on the graph it walks and releases them when it ends
  (`RSetHelper::releaseHeld()`), and releasing them can dereference this very object;
- another thread can release the object's other references meanwhile, so that the release on this thread is the
  last one, the object is deleted, its last weak reference goes away and its memory is freed while the outer
  dereference still goes on to take its r-section.

Both dereferences of an `RObject` therefore hold a weak reference on their own object for their whole duration:
`qore_object_private::customDeref()` and `ClosureVarValue::deref()`. A weak reference keeps the object allocated,
not alive, so this changes nothing about when it is deleted or when its value is released. The closure-bound
variable's dereference was missing it: a closure that captured a variable and ran on a handler thread released the
variable's other reference while the frame's release of its own was rescanning, and the frame took the r-section of a
freed variable (AOT-compiled `HttpServerAsyncIo` on arm64 macOS; `ut_closure_var_deref_rescan_reentry()` in
`lib/ql_debug.cpp` reproduces it deterministically with a debug hook).

In debug builds `RObject::tDeref()` asserts that it never frees an object with a dereference in progress on the same
thread (`qore_robject_deref_inprogress_on_this_thread()`), so a dereference path without the guard fails at the free
rather than at a later use of the freed memory.

### A constructor that throws can leave a cycle (#9100)

The construction owns one reference. On failure, `qore_object_private::obliterate()` marks the object as
incomplete before releasing that reference through the ordinary dereference path. A decrement alone misses the
collection decision when the only references left are from the cycle. Clearing the members immediately would
instead break a graph that the constructor published and another owner still holds. One case does that: an object that
restricts the member changes of borrowers and whose members cannot be prepared for it is deleted at once
(`finishMemberRulesAfterFailure()`, see `sandbox-provenance.md`).

The decision to skip destructors belongs to the incomplete object. Its eventual deletion in `doDeleteIntern()`
skips the entire destructor chain, including base classes, and releases native data and members as usual. The
flag is atomic because another thread can own the published object and perform the deletion. Completed peers
run their own destructors when collected. The same rule applies if an owner explicitly deletes a member of the
cycle after the failure. An exception while releasing arguments after successful construction leaves the
object complete and eligible for normal destruction.

A copy is released in the same way until all `copy()` methods have ended (`qore_class_private::execCopyImpl()`): its
members are those of the source until then, so its destructors would release what belongs to the source.
The copy is marked (`beginCopyMethods()`) before the first `copy()` method, as that method can give it to other code that
deletes it while the methods run, and the mark is taken away when the last one has ended (`endCopyMethods()`).
`evalCopy()` returns whether the method ran to its end, as `evalConstructor()` does, so an exception in the release of
its parameter leaves the copy complete.

### The deletion's reference is taken while the object is marked

An object holds one base weak reference while it has references; once the object is being destroyed, the
dereference that takes the count to zero releases it (`robject_dereference_helper::finalDeref()` with no references
left). The deletion holds a reference of its own while the destructor runs,
and the release of that reference is normally the one that takes the count to zero.

A dereference that collects an object with its recursive set decides while references remain: all of them are held
by other members of the set. Another thread can still release them, by reaching a member through a weak reference
(which a scan does not count) and clearing the member's reference. The deletion's reference used to be taken in
`qore_object_private::doDeleteIntern()`, after the object had been marked as being destroyed and after the deciding
dereference had completed. A release in between took the count to zero, found the object being destroyed and
released the base weak reference; the deletion then raised the count from zero without a weak reference, and its own
release released the base weak reference a second time. The object's memory was freed while other weak references
to it were held. A crash of `RestClientIoResend.qtest` in the CI has this signature: the async I/O controller
released an HTTP/2 client poll operation's private data last, and the release of its self reference
(`SocketPollOperationBase::self`) used the poll operation's object, which a cycle collection had freed. A release
made while the deciding dereference was still in progress waited for it,
and the deletion failed the assertion "ref_inprogress || !del" in `RObject::derefDone()` instead.

The deciding dereference now takes the deletion's reference in the critical section that marks the object
(`qore_object_private::takeDeleteReference()`), so every release made after the marking finds the reference, and
`doDeleteIntern()` takes none for a deletion that a dereference decided (`deleteNow()`). When the deciding
dereference released the last reference itself, its release is the deletion's and no weak reference is taken. When
references remained and were released before the marking, the dereference that took the count to zero releases the
base weak reference; the deletion's reference, taken when the count is zero, then takes a weak reference of its own,
as any reference taken when the count is zero does (`qore_object_private::customRefIntern()`).

Debug builds count the weak references that dereferences to zero may release
(`qore_object_private::dbg_zero_count_weak_refs`: the base weak reference, plus one for each reference taken when the
count was zero) and assert that none releases one beyond them (`dbgReleaseZeroCountWeakRef()`).

A dereference that releases the last reference before the object is marked, and takes the object's lock after the
marking, hands the deletion off and waits in `RObject::derefDone()` for the deciding dereference to complete before
it releases the base weak reference (`wait_only`). The deciding dereference can then complete while it waits; this is
safe, as the deletion holds its own reference with its own weak reference, and the assertion in `derefDone()` only
rejects a deleting dereference that completes while another deleting dereference waits for it
(`RObject::dbg_del_waiting` in debug builds).

`examples/test/qore/misc/dgc-collect-weak-release-race.qtest` releases the last reference through a weak reference
while the collector is held after it has marked the object (`dbg_hold_deref_marked()`), after its dereference has
completed (`dbg_hold_deref_delete()`), and before it marks the object, holding the release before it takes the
object's lock (`dbg_hold_deref_collect()` and `dbg_hold_deref_last()`).

### A value of the set referenced after the decision keeps the set

Between the decision to collect a set (`RSet::canDelete()`) and the collection (the marking of the object whose
dereference decided, or the taking of a closure-bound variable's value), another thread can take a reference to any
value of the set through a weak reference, which a scan does not count. The dereference that decided checks its own
count before it collects (`qore_object_private::takeCollectDeleteReference()`, `RObject::abandonCollectionIfReferenced()`:
the count plus the releases of the locking path since the decision, `RObject::locked_releases`, is above the decided
count exactly when a reference has been taken since; `collect_pending` keeps the releases in that path). A reference
to another member, or to a list, hash, closure or reference of the set, kept nothing: the collection went ahead, and
an object of the set read that way found the others deleted (`OBJECT-ALREADY-DELETED`), a closure read that way read
`NOTHING` for the variable it captured (qore#7556).

`canDelete()` therefore records the other members and the nodes when it decides, under the set's write lock and
while the set is valid (`RSetDerefHelper::recordDecision()`): each member's count with its `locked_releases`, read
under its `rlck`, with its `collect_pending` raised (every member's `rset` is the set then, so no release since the
count was read can have taken the lock-free path), and a weak reference that keeps it allocated; each node's count,
which is the number of its references from the set, with a weak reference. The members retained for the collection
(when the set has nodes) are retained after that, and the retention is added to their recorded counts. A count that
has changed since the decision read it makes `canDelete()` ask for a rescan. Before the collection, the dereference
checks the record with its own lock held (`RSetDerefHelper::referencedSinceDecision()`): a member whose count plus
its releases since is above the recorded count, or a node whose count is above the recorded one, has been referenced
since; the collection is then abandoned and the dereference decides again. A reference still held makes that
decision fail, and its release decides later. When the set has nodes, the other members are still retained by the
abandoning dereference when it decides again, so that decision fails at them; their releases at the end of the
dereference (`~RSetDerefHelper()`) decide then, and the one that finds a node held from outside the set watches it,
so that the node's release decides. The cost is proportional to the size of the set, on the collection path only.

Lock order: the deciding dereference's rsection, then the set's `rwl`, then each member's `rlck` in turn (the order
of the retention); at the check, the initiator's `rml`, then each member's `rlck` in turn, then the initiator's
`rlck`. `rlck` is a leaf: nothing takes another lock while holding it.

The check is the point at which the collection is made: a reference to any value of the set other than the
initiator taken after it (the initiator refuses one once it is marked) finds the set collected, as a value read after
the collection does. A reference to a node taken while a reference to it from the set is released (both through weak
references, with no reference to a member taken) leaves the node's count unchanged, and is not seen.

`examples/test/qore/operators/weak-read-collected-set-member.qtest` holds the deciding dereference
(`dbg_hold_deref_collect()`, `dbg_hold_closure_var_collect()`) and reads another object of the set, or a closure of
it, through a weak reference meanwhile; `weak-call-destroyed-object.qtest` reads a closure once the variable's value
has been taken (`dbg_hold_closure_var_collected()`).

### A scan may be re-entered under a write lock the calling thread already holds

The rollback-and-wait protocol is deadlock-free only while every lock a scan waits on belongs to *another*
thread. One case breaks that: code holding an object's `rml` **write lock** that then runs Qore code which
dereferences an object in the same recursive set. An lvalue operation deleting an object member does exactly
this — the deleted object's destructor releases a reference back into the container's cycle — so the scan
reaches the container, finds its write lock taken and would register a notification against a lock that only
the waiting thread itself can release.

The write lock is strictly stronger than the r-section: it excludes every reader, every writer and every other
r-section holder, so a thread holding it already has the exclusive access the r-section grants.
`tryRSectionLockNotifyWaitRead()` therefore treats `write_tid == q_gettid()` exactly as it treats
`rs_tid == q_gettid()` and grants the r-section directly — the equivalence `checkRSectionExclusive()` already
states. `rSectionUnlock()` suppresses its notification while that write lock is still held, since waiters
cannot acquire the r-section until `qore_var_rwlock_priv::unlock()` releases the write lock and notifies them
itself.

Callers must still not run Qore code under an lvalue lock. `~LValueHelper()` releases its locks *before*
discarding its own temporaries, and `LValueHelper::saveTemp()` exists so that a removed value's dereference —
and any destructor that dereference runs — happens after the locks are gone. Every lvalue path that deletes a
value defers the delete the same way: running a destructor under the lock also deadlocks a plain `rdlock()`
taken by that destructor, which no r-section rule can rescue.

Regression coverage: `examples/test/qore/misc/concurrent-cycle-scans.qtest`,
`examples/test/qore/misc/lvalue-delete-cycle-scan.qtest`, and `ut_dgc_scan_generation()` in
`lib/ql_debug.cpp` for the generation invariant itself.

## Rules for C++ module authors

The platform guarantee holds only if C++ code cooperates. There are two correct patterns.

### Pattern A — "internal_members": store QoreObject refs as DGC-visible members

**Use this when:** your C++ private data holds a pointer to another `QoreObject` (or to another object's private data), and the relationship is one-to-one (single slot, not a collection).

The reference must live in a `private:internal` member of the owning `QoreObject` so that:

1. The scanner sees it and can compute `rcount` correctly.
2. No Qore code can touch it (the member is `private:internal`, external mutation is impossible).
3. Destruction during cycle collection happens in the normal Qore teardown path.

The canonical example is `Qore::StreamReader` (`lib/QC_StreamReader.qpp`):

```cpp
qclass StreamReader [arg=StreamReader* sr; ns=Qore; internal_members=InputStream is];

StreamReader::constructor(Qore::InputStream[InputStream] is, *string encoding) {
    SimpleRefHolder<StreamReader> reader(new StreamReader(xsink, is.release(), ...));
    if (*xsink) return;
    self->setPrivate(CID_STREAMREADER, reader.release());
    qore_object_private* o = qore_object_private::get(*self);
    const qore_class_private* cls = qore_class_private::get(*QC_STREAMREADER);
    o->setValueIntern(cls, "is", static_cast<QoreObject*>(obj_is->refSelf()), xsink);
}
```

What to notice:

- `internal_members=InputStream is` declares a slot the scanner will walk, scoped to this class's `cdmap` entry.
- The C++ priv (`StreamReader* sr`) stores a raw `InputStream*` obtained via `is.release()` — it does *not* own a ref. That ref is held exclusively by the `is` internal member on the parent `QoreObject`.
- `obj_is` is the original `QoreObject` wrapping the `InputStream` (auto-generated by QPP from the `Qore::InputStream[InputStream] is` parameter). `refSelf()` produces the strong ref that's then handed to `setValueIntern`.

When the owning `StreamReader` object is destroyed (cycle or otherwise), its `cdmap[StreamReader]["is"]` slot derefs the wrapped `QoreObject`, which derefs the `InputStream` priv. No manual cleanup; no cycle leak.

**This technique must be used anywhere a C++ data structure maintains a reference to a `QoreObject` or to that object's private data and is itself private data of another `QoreObject`.** That is the scope of this rule — it is not optional. Raw pointers without a corresponding DGC-visible ref are tolerable *only* when the C++ code never retains them past a single synchronous call.

### Pattern B — custom scanner: visit C++ containers of `QoreValue`

**Use this when:** your C++ private data holds an internal collection of values (list, map, queue) that can contain `QoreObject` refs, and it would be impractical to shadow the whole collection in an internal member.

Implement `scanMembers` on the private class; the object scanner dispatches to it.

See `qore_queue_private::scanMembers()` in `lib/QoreQueue.cpp`:

```cpp
bool qore_queue_private::scanMembers(RObject& obj, RSetHelper& rsh) {
    if (l.trylock()) {               // non-blocking: skip if contended, and make the scan due again
        rsh.containerContended(obj);
        return false;
    }
    AutoLocker al(l, true);

    QoreQueueNode* w = head;
    while (w) {
        if (w->node.hasNode() && obj.scanCheck(rsh, w->node.getInternalNode())) {
            return true;    // found a cycle edge
        }
        w = w->next;
    }
    return false;
}
```

`TreeMapData::scanMembers` (in `lib/QC_TreeMap.qpp`) follows the same shape.

A scanner only reports the values; the scan follows them after the scanner has released its lock, when the container
can have changed. `qore_object_private::scanMembers()` therefore reports private data values with
`RSetHeldEdgeHelper` in effect: the scan keeps each reported object with a weak reference, as it checks objects when
it reaches them, and each other node with a strong reference, which also keeps a list or hash from being changed in
place. Each value is held once, also when the scan restarts after a lock conflict, and the references are released
when `RSetHelper` is destroyed: after the scan's locks and after the scan lock of the object that the scan started
at, as releasing the last reference to a container can run destructors that scan that object again.

The dispatcher in `qore_object_private::scanMembers()` in `lib/QoreObject.cpp` enumerates every known container class and calls its scanner:

```cpp
if (scan_private_data) {
    ReferenceHolder<Queue> q(reinterpret_cast<Queue*>(getScanPrivateData(CID_QUEUE)), &xsink);
    if (*q && qore_queue_private::get(**q)->scanMembers(*this, rsh)) return true;
    ReferenceHolder<TreeMapData> tm(static_cast<TreeMapData*>(getScanPrivateData(CID_TREEMAP)), &xsink);
    if (*tm && tm->scanMembers(*this, rsh)) return true;
}
```

**When you introduce a new C++ container class in libqore that can hold `QoreValue` and be stored as private data, you must add a `scanMembers` method and register it in this dispatcher**, and the enclosing object must set `scan_private_data = true` (or override `needsScan` to return true when appropriate). A module cannot add itself to the dispatcher; it uses the public API below.

**Every time such a container stores a value that needs a scan (`needs_scan()`), it must call
`qore_dgc_value_stored(holder, value)`** with the object whose private data it is. No scan follows the store, so
the recursive sets the new edge changes do not count it, and without the mark a verdict of "cannot delete" made
with those counts can stand for the life of the process; see "Knowing that a set's counts are current". Call it
after the value is in the container and while the value is still referenced: `Queue::push()` calls it under the
queue's lock, since another thread can take the value as soon as the lock is released. **Giving a value up - releasing
it or handing it out to the caller - must call `RObject::edgesRemoved()` on the holder under the container's lock**;
see "Values handed out by a container" below. `TreeMapData::put()`, `qore_queue_private::push()` / `insert()`,
`Http2ClientPollOperationBase::registerStreamQueue()` and `qore_program_private::scanValuesChangedIntern()` (a
Program's thread initialization code and thread entry and exit handlers, reported by its Program object; see
`program-thread-entry-handlers.md`) are the current callers.

**Look the private data up with `getScanPrivateData()`, never with a raising lookup such as `getReferencedPrivateData(key, xsink)`.** Most scanned objects do not have the data being probed for, so a raising lookup creates and discards an exception for nearly every object. Creating an exception captures the call stack, and call stack capture calls external language stack location helpers: the Python helper acquires the GIL. The scan holds r-sections at that point, so a thread that holds the GIL and waits for one of those objects (for example a Python thread whose Qore thread initialization dereferences an object) deadlocks with the scan. Nothing in a scan may raise an exception or call into user or foreign-language code.

Failing to do this produces exactly the symptom that motivated this document: a cycle with an "invisible" edge through a C++ container; DGC sees `rcount < references` on some member, calls `canDelete` → returns 0, and the cycle leaks forever.

### Pattern B for modules: `AbstractScannablePrivateData`

A module's private data reports its values through the public API in `include/qore/AbstractPrivateData.h` and
`include/qore/QoreObject.h` (built-in `libqore` classes such as `LazySharedValue` and `LazySharedMap` also use this
API directly instead of adding bespoke probes to `qore_object_private::scanMembers()`):

- The private data class derives from `AbstractScannablePrivateData` and implements
  `scanValues(QorePrivateDataScanner&)`, which calls `QorePrivateDataScanner::scan()` for each value it holds (the
  scanner wraps `RObject::scanCheck()` and skips opaque values as `scanMembersIntern()` does).
  `AbstractScannablePrivateData::needsScan()` is `needs_scan()`.
- Registration is opt-in per class ID: the private data calls `QoreObject::addPrivateDataScan(cid)` when it starts
  holding a value that needs a scan and `removePrivateDataScan(cid)` when it stops, under its own lock, as Queue
  changes `scan_private_data`. The object keeps the registered class IDs in `qore_object_private::private_data_scans`,
  allocated by the first registration and changed under `rlck`; each registration also counts in
  `scan_private_data`.
- The dispatcher (`qore_object_private::scanRegisteredPrivateData()`, called last in the private data branch of
  `scanMembers()`, inside the same `RSetHeldEdgeHelper`) copies the class IDs under `rlck`, then looks each one up
  with `getScanPrivateData()` and calls `scanValues()` without `rlck`, as scanning a value can need it.
- `QoreObject::privateDataValueStored(value)` is `qore_dgc_value_stored()` and
  `QoreObject::privateDataValuesRemoved()` is `RObject::edgesRemoved()`, with the same rules as for libqore's
  containers: mark a stored value after it is stored and while it is still referenced, mark a value given up before
  it can be released or handed out with the container's reference, both under the container's lock.
- `_QORE_HAS_SCANNABLE_PRIVATE_DATA` is defined when the API is available.

The rules for `scanValues()` are the scanner rules: it tries the container's lock, and if the lock is held it calls
`QorePrivateDataScanner::contended()` and returns false (see "A container that a scan finds locked"), it raises no
exception and calls no Qore or foreign-language code, and it releases no reference. A container
lock that is held while the module releases values or runs Qore code can be tried by a scan on the same thread, so
the lock that `scanValues()` tries should only be held while the container itself is changed, with the values it
gives up released after the lock. libqore's `TreeMap` and `Queue` follow the same rule (`TreeMapData::put()` and
`TreeMapData::destructor()`; `Queue::clear()`, `Queue::setError()` and the queue's destruction take the nodes under
the lock and release them after it with `qore_queue_private::NodeListRelease`). `TreeMap`'s scanner tries a
`QoreRWLock`, which asserts when its own writer tries it, and `TreeMap::put()` replacing a value that the map held
twice in a cycle released it under the lock, so the dereference's rescan on the same thread aborted debug builds; a
destructor of a released value that used its own `TreeMap` or `Queue` blocked forever on the lock.

**The virtual is on a subclass, not on `AbstractPrivateData`.** A new virtual function on `AbstractPrivateData`
would move the vtable slots of every public subclass that has virtual functions of its own (`InputStream::read()`,
the output streams, `AbstractPollableIoObjectBase`, ...), so a module built against the earlier header would call
the wrong function, and the module API version does not stop such a module from loading. The registration by
class ID means the dispatcher only calls `scanValues()` on private data that a module built with this API has
registered.

**Each value is reported by one object.** The scanner counts each report as a reference: a value that two objects
report but that is referenced once has an `rcount` above its references, so `RSet::canDelete()` sees no
reference from outside the set, and deletes the value while it is still held. A C++ container shared between the
private data of several objects (copy on write, for example) must therefore have one reporter, or each holder must
have its own references to the values, in a copy of the container. A Qore list or hash shared by reference
counting is not such a container: each holder has its own reference to the node, so each can report it.

The dataframe module shares a column between DataFrames (`select()`, `withColumn()`, `join()`, a GroupedDataFrame
and its DataFrame). A column with values that need a scan is reported by the one DataFrame or GroupedDataFrame that
claimed it (`ColumnData::claimScan()`), and another one that becomes the private data of an object gets its own
copy of the column, which references each value again; columns without such values stay shared. A DataFrame's
`scanValues()` tries a separate leaf lock, which is only held while its list of columns changes, never while values
are released or Qore code runs. `dgcSharedColumnTest` in `modules/dataframe/test/dataframe.qtest` holds a value of
a shared column from outside while the DataFrames sharing it are released; with both DataFrames reporting the
column, the value is deleted while it is held.

### Values handed out by a container

A Pattern B container gives a value up in one of two ways. It can release it (`Queue::clear()`, a `TreeMap::put()`
that replaces a value, the HTTP/2 and delegating poll operations' cleanup): the value loses the reference that the
holder's recursive set counted as internal, its count drops below the set's `rcount`, and `RSet::canDelete()` reads
that as a stale set and rescans. Or it can hand the value to the caller with the container's own reference
(`Queue::get()` / `pop()`, `TreeMap::take()`, and the same through the C++ API): the count does not change, but the
reference is now held from outside the set. The set's counts still look exact, so without a further rule a
dereference that finds every other reference internal collects the set while the caller still holds the value. With
a queue `q` holding a value `v` whose member refers back to `q`, `v2 = q.get(); remove q;` deleted `q` while `v2.q`
still referred to it. The same hand-out also races the scan itself: a scan reports the container's values under the
container's lock and follows them after releasing it, so another thread can take a value and release it before the
scan commits, and the scan then records an `rcount` above the value's references.

Each object therefore carries a removal generation besides its edge generation:

- `RObject::edgesRemoved()` advances `RObject::remove_gen`; a container calls it on the holder under its lock for
  every value it gives up that needs a scan, before the value can be released: a value that the container releases
  after its lock needs the mark as much as one handed out, for the scan race above.
- A scan reads each object's removal generation before it follows the object's edges (`RSetHelper::startNode()`), and
  the commit records it as `scan_remove_gen` whether it assigns a new set or confirms the one in place.
- `RSet::canDelete()` collects a set only when `RSet::removalsUnchangedSinceScan()` is true; otherwise it asks for
  a rescan, which records the current generations. Unlike an added edge, a value handed out is never trusted after
  a rescan: a verdict of "cannot delete" made with stale counts only delays a collection, but one of "can delete"
  deletes objects that are still in use.
- The debug check that a committed set has no `rcount` above an object's references allows the excess only when a
  member has given up a value since the scan: the count is read first, and the mark is made before the value can
  be released, so a released value is always seen with its mark.
- The scan makes the set even when a node already has fewer references than it counted as internal before the
  commit (`RSetHelper::countInternalReferences()`), as long as a member of the component has given up a value since
  the scan read its removal generation; the value released can be one with no reference left, being deleted. The
  set is never collected with those counts, and the release rescans it. Making no set instead left the container
  and the values it still holds, which are still a cycle, in no set, so they were not collected until a later write
  scanned them; `releasedDuringScanTest` in `dgc-handed-out-values` holds a scan with `dbg_hold_scan_walked()`
  while a TreeMap releases a value the scan read. An excess that no removal explains is a defect of the scan: debug
  builds assert, and release builds make no set for the component.

A queue reports its values only while it counts values pushed through its object (`qore_queue_private::scan_count`)
and keeps that object (`scan_holder`, with a weak reference) for as long, so a value taken through the C++ API,
which has the queue and not its object, still marks it. `examples/test/qore/misc/dgc-handed-out-values` covers the
hand-outs, single-threaded and with scans running concurrently with them.

### Raw pointers across cycles: acceptable cases

Holding a raw `QoreObject*` or `AbstractPrivateData*` without a ref is safe when:

- The pointer is obtained and released within one synchronous call (no storage across return).
- The pointer is guarded by an external lifetime invariant (e.g., "the manager's pool holds the ref; I'm inside a method called from the pool").
- The pointer is paired with a DGC-visible `QoreObject` ref stored elsewhere (Pattern A): the raw pointer is just a fast-access cache of the already-refcounted private data. This is how `Http2ClientPollOperationPriv::connection_priv` is documented (`include/qore/intern/QC_Http2ClientPollOperationBase.h:362-368`): `connection_priv` is raw; the strong ref lives in the `connection` internal member so DGC can walk it.

If you rely on Pattern A's invariant, verify that the internal-member slot is actually populated by the QPP constructor. A raw pointer *without* a corresponding `setValueIntern` call is the shape of a cycle leak.

An object can also be deleted while it is still constructed or copied, as a constructor or a `copy()` method of a class
inherited before can give it to other code.  `qore_object_private::setPrivate()` therefore takes the object's lock, and
private data that is given to an object already marked deleted stays in the object's list until the last reference is
released (`customDerefSlow()`), and no reader finds it, as each one looks at the status first.  An object that is deleted
right after `setPrivate()` can release the private data at once, so a constructor connects the private data to the object
before the call (scan counts, a pointer to the object), or keeps a reference of its own for what it does afterwards.
References handed over to members (Pattern A) are released with the members if the object is deleted before the call: the
constructor holds references of its own until the call has returned, and `setPrivate()` tells the private data of a
deleted object at once (`AbstractDestructorPrivateData::objectReleased()`), so that it takes its references back while
they still exist. `qore_program_private::setScanHolder()` looks again whether the object still has the Program.
`setPrivateUnlocked()` is only for an object that no other code has yet, such as the one that the `QoreObject`
constructor with private data makes.

The object can be deleted while a method of the class still runs in another thread, which holds a reference to the private data only.  The private data therefore takes over the references of the raw pointers when the object is deleted: in the class's `destructor()`, and in `AbstractDestructorPrivateData::objectReleased()` (`include/qore/AbstractPrivateData.h`), which the core calls in its place for an object whose destructor is not run (its constructor or its `copy()` failed, it could not be deserialized, or the call of its destructor was refused).  The same interface serves private data that holds what only the destructor releases, such as a reference to its own object, and private data that other threads wait on.

The classes that threads wait on (`Counter`, `Semaphore`, `WaitGroup`, `Mutex`, `RWLock`, `Gate`, `Queue`, `Channel` and `FutureImpl`) wake the waiting threads there as their `destructor()` does, so each waiting call ends with the exception that it raises when the object is deleted; a second call of either finds the work done.  `Counter`, `SmartMutex`, `RWLock`, `Queue` and `QoreFuture` are types of the public API and keep their layout: the objects made by the library use a derived type (`QoreObjectPrivateData<T>`, `QoreObjectQueue` and `qore_future_private::ObjectFuture`).  An object that a module makes itself with one of the public types has no such type; its destructor does the work, as before.

The classes that hold something from their constructor on give it back there: `AutoLock`, `AutoReadLock`, `AutoWriteLock` and `AutoSemaphore` (a lock only in the thread that holds it), `ThreadCapabilityScope` and `SqlMutationDeclaration`.  `Promise` rejects its future if it has no value; the objects of the class use a type of their own (`QoreObjectPromise`), as modules create `QorePromise`.  `AbstractThreadResource` is removed from the resources of its thread without a call of `cleanup()`, as no method of the object can be called any more.  `Datasource` and `DatasourcePool` roll an open transaction back and raise the exception for it.

`ThreadPool` stops its threads there (`ThreadPool::objectEnded()`), as releasing its private data alone would wait for them: without an end in a task of the pool, which would wait for itself, and in a child process created with `fork()`, which has no threads of the pool.  In a task, the manager thread stops the pool; in a child process, the pool is kept.

A poll operation that an async I/O controller continues is canceled when its object is deleted, as the controller holds references to the object and to the operation, and an operation without a timeout would wait on.  `SocketPollOperationBase` is a type of the public API and has no such interface, so the core does this itself for an object whose destructor is not run (`KeyList::releaseWithoutDestructor()` in `lib/QoreObject.cpp`): for each C++ operation it releases the socket and the goal kept with it (`qore_poll_op_release_members()`) and reports the deletion to the controller (`qore_socket_poll_op_object_deleted()`), and for an operation implemented in Qore it does the latter by the object (`qore_poll_op_qore_object_deleted()`).  Only the entry that owns the private data is used, never the alias that a virtual base class has: an alias can be left of an operation that the destructor of another class released.  The work is done before the reference of the entry is released, with no lock held.  `EventNotifier` closes its descriptor and `Http1Connection` its connection in `objectReleased()`.

The private data of `Socket` and `HTTPClient` are public types too: the core closes them in the same function, by the class ID of the entry that owns them (`qore_socket_object_ended()`, which the destructor of `Socket` calls as well, and `qore_http_client_object_ops::cleanup()`), so a thread that uses the socket ends with the exception that it gets when the object is deleted, and the alias of a server's connection socket gives up its reference to that socket.  `FtpClient` disconnects in `objectReleased()`.

## Deleting long chains

Deleting an object releases the objects and closures it references, and deleting a closure-bound variable releases
its value, so deleting those would recurse for each link in a chain of objects and closures. `RObject::deleteOrDefer()`
deletes objects and closure-bound variables recursively up to a combined nesting depth of 16 in a thread and defers
deeper deletions to a loop with an explicit stack; each `RObject` makes its deletion in `deleteNow()`: an object runs
its destructor and releases its data, and a closure-bound variable releases its value. The loop deletes the objects
and variables deferred while deleting one before the remaining ones deferred earlier, so destructors run in the same
depth-first order as with recursion, and the members retained by a collected recursive set are released after the
deferred deletion. A deferred object stays allocated while its destructor is in progress; a closure-bound variable
holds a weak reference from its dereference until its deletion is made (the initial weak reference when its last
reference was released, or one taken for the deletion when it is collected with its recursive set). A deletion that
starts beyond the stack limit counts as 16 levels (`ObjectDeleteDepthHelper`), so all deletions that it causes are
deferred: the call of a builtin destructor makes no stack check, and the deletions run beyond the
limit, at that of a thread in the stack guard. The deletion loop is per thread, so no lock is involved. A queue that
is empty when the loop takes a deletion from it receives the deletions deferred by that one, so a chain uses one queue
however long it is.

Only the release of data is deferred. What the code of a destructor releases, with `delete`, `remove`, an assignment or
the end of a block, is deleted before the code goes on, however deep the deletion is nested: while the code of a
destructor written in Qore runs, the thread has no deletion loop (`RObject::DestructorCodeHelper` in
`UserDestructorVariant::evalDestructor()`), so a deletion that the code makes is made at once, and one nested too deeply
in the data that it releases starts a loop of its own, which ends before the deletion returns. The destructor of a
builtin class releases data. Some also call code that can be written in Qore, and the helper exists for that call too; a
new destructor that calls such code needs it as well, and so does one of an external module, which cannot use the helper
unless the call goes through a function of the library that has it. The stack check bounds only the call of code, so
what the place itself owns (the object with the method, a callback, its argument) is released after the helper has
ended, unless it can be the last reference only after the code has run, which has checked the stack then. A place whose
data can hold the next link of a chain releases it under a helper made with `data_at_limit`, which leaves the deletion
loop in place where the stack limit is reached, so that the data is released without a recursion; the call of code
inside it has a plain helper of its own, as code can run there too, on the part of the stack kept for destructors (the
`del` code of the modules in a compiled script has none: their Program is that of the script, which no other object
holds). The present ones, and the other places that a deletion reaches on such a way, are:

- `AbstractConnectionPool` (`destroyResource()`), also while the exception that the method raised is released, which can
  hold the next pool;
- `AbstractThreadResource` (`cleanup()`) and `SqlMutationDeclaration` (`popMutationDeclaration()`);
- `Datasource`, `DatasourcePool` and `SQLStatement`, whose open transaction is rolled back, by the call of the mutation
  observer (`SqlMutationContext::dispatchOwn()`);
- `Program`, whose exit hooks run and whose variables and constants are deleted while its code can still run
  (`qore_program_private::waitForTerminationAndClear()`, for each way in which a Program loses its last reference); its
  data can hold the next Program, and no stack check is made for that recursion, so there the helper leaves the
  deletion loop in place where the stack limit is reached, and an object that a variable of such a Program holds may be
  deleted only after the Program's code can no longer run; an exit hook has a helper of its own for its call, and is
  released outside it, as it can hold the next Program; one for which no stack is left is not run, and its
  `STACK-LIMIT-EXCEEDED` is reported;
- the cleanup of thread resources, also those of a Program that is deleted (`ThreadResourceList::purge()`);
  the call has the helper, and the resource, or the callback with its argument, is released outside it;
- the entry into the Program of a destructor's class, and its end: the thread entry and exit handlers of the Program
  with the value that the entry handler returns, its thread initialization code, and the `onAttach()` and `onDetach()`
  callbacks of a debugger;
- a message that a builtin destructor logs with a logger object (`QoreLoggerBridge`), also while an exception that the
  logger raised is released;
- a class that writes to an output stream in its destructor, such as `AvroFileWriter` (`OutputStreamWrapper`);
- `AsyncIoController`, for operations that no I/O thread takes any more or that a destructor cancels on its own thread
  (`AsyncIoControllerPriv::stop()`, with `data_at_limit`, as the operations are released there, and
  `AsyncIoControllerPriv::callAbort()`; `abort()`).

A recursion through the code of destructors is therefore a recursion on the thread's stack, and the stack check made
when a destructor or such a method is called bounds it: a destructor that deletes a new object of its own class raises
`STACK-LIMIT-EXCEEDED` (`examples/test/qore/misc/destructor-recursion/destructor-recursion.qtest`), and a chain of data
of any length is deleted, destructors included, also when code releases it. Pools linked by the exceptions of
`destroyResource()` are releases of exceptions within each other, whose hard limit ends them
(`QORE_EXCEPTION_RELEASE_HARD_MAX`; `design/cooperative-cancellation.md`) if the stack does not end first.

## `rrefs` / `realRef()`: when to use it

`realRef()`/`realDeref()` bump `rrefs` and declare that a ref is provably not part of any cycle. Use it when a ref is held by runtime machinery that cannot be part of a Qore object graph:

- A background thread owning an object for its method call (`lib/thread.cpp:895`).
- Method-dispatch helpers pinning `self` for the duration of a call (`QoreObjectRealRefHelper` in `include/qore/QoreObject.h:838`).
- Variable moves in the runtime (`lib/Variable.cpp:63`).

While `rrefs > 0`, DGC will not scan the object. Leaking a `realRef()` without a matching `realDeref()` permanently disables cycle detection for that object and any cycle it participates in. Use `QoreObjectRealRefHelper` (RAII) in preference to raw pairs of calls wherever possible.

Do not use `realRef()` for references stored in C++ state that outlives a single call. Those refs belong in internal members (Pattern A) or must be made visible via a custom scanner (Pattern B).

## Opaque references: a strong reference the scanner does not follow

The `@=` operator (the **opaque reference assignment operator**, gated by
`QoreParseOptions::ALLOW_OPAQUE_REFERENCES` / `%allow-opaque-references`) stores a reference that is
**owned** like an ordinary one but that a scan does not follow. It exists because a scan rooted at a
hub walks the hub's whole container graph: registering one connection in a 2,000-entry registry walked
6,005 objects and cost 162 ops/s on one thread. Holding the registry's entries with `:=` did not fix
that — it stayed linear, because the entry hashes are themselves graph nodes — and `:=` would also
make the holder's own entries collectable while it still uses them.

The two primitives are opposite trades:

| | `:=` (weak) | `@=` (opaque) |
|---|---|---|
| owns the target | no | **yes** |
| scanner follows it | no | no |
| failure mode when misused | the target is collected while still in use (dangling) | the cycle is never collected (leak) |

`@=` is therefore strictly safer than `:=` — a mistake leaks rather than dangles — but the leak is
**unrecoverable by cycle detection**. Use it only where the assigned value can be shown not to
reference its holder back.

### Representation

An opaque reference is stored inline in the `QoreValue` NaN-boxed encoding under the 12-bit tag family
`0xFFD` (`TAG12_OPAQUE`), with the kind — object, hash or list — in bits 48-51 and the target pointer
in bits 0-47. It costs no allocation, unlike the `WeakReferenceNode` wrapper that `:=` uses, and it is
carved out of the double range by one extra comparison in `QoreValue::isFloat()`, exactly as inline
short strings are.

The representation is **transparent to every consumer except the collector**: `getType()`,
`getTypeName()`, `getInternalNode()` and `isPointer()` all report the target, so ordinary code,
serialization, pseudo-methods and binary modules treat an opaque reference exactly like a normal one
and need no changes. Only four places look at the tag, and they are the four that decide whether the
collector follows an edge:

- `needs_scan(const QoreValue&)` — `lib/AbstractQoreNode.cpp`
- the list and hash traversals in `RSetHelper::startNode()` — `lib/RSet.cpp`
- `qore_object_private::scanMembersIntern()` — `lib/QoreObject.cpp`

This is the whole reason the traversal sites take a `QoreValue` rather than a raw `AbstractQoreNode*`:
the tag is still in hand where the decision is made. **A new traversal site must check `isOpaque()`,
or it will follow opaque edges and silently undo the feature** — silently, because following the edge
is not incorrect, merely slow, so nothing fails.

### Weak references to what lies behind an opaque reference

The scan count of a list or a hash counts what a scan follows, so it does not cover what the container holds through
an opaque reference. For the collector this is the point of the operator. The walks that look for the lists and hashes
that weak references designate, so that code that reads a value without a lock gets a copy of them
(`qore_weak_graph_designated()` and `qore_weak_detach_value()` in `lib/AbstractQoreNode.cpp`), leave out a container
with a scan count of zero, and would miss a target behind an opaque reference.

`qore_weak_behind_opaque` (`include/qore/intern/QoreLibIntern.h`) is therefore set, once for the process, before a list
or a hash that is or was the target of a weak reference comes to lie behind an opaque reference; from then on these
walks leave nothing out. There are three ways to it:

- an opaque reference is made to a value that is or holds such a container (`QoreValue::makeOpaqueHash()`,
  `QoreValue::makeOpaqueList()`, also for a copy that keeps the kind of the reference)
- a weak reference is made from an lvalue whose path crosses or ends at an opaque reference
  (`LValueHelper::pinWeakSource()`, `qore_ir_unique_container()`)
- an operation on such an lvalue stores a value that holds one (`LValueHelper::noteBehindOpaque()`, and the push in
  native code)

The value is searched only if a weak reference to a list or a hash was made in the process and the flag is not set, and
with the scan counts, as nothing behind an opaque reference can be such a target before the flag is set. An operation
on an lvalue looks at no more than 1000 entries (`LValueHelper::BehindOpaqueEntries`) and sets the flag if there are
more, so that filling a large registry of objects entry by entry takes no quadratic time; the flag is then set without
need, which costs time in the walks but is always safe. This makes a push to a list behind an opaque reference about
3 % slower, and up to 10 % if the process has a weak reference to a list or a hash; no shorter search was found that
sees every stored value.

A variable does not hold an opaque reference to its value: `QoreLValue` stores the target as an ordinary value, also
when `@=` assigns the variable, so the stores to an element of a local variable in the IR interpreter and in native
code need no note. Only a local that the IR interpreter keeps in its own storage can hold a value that it read through
an opaque reference as it was held; a push is then the one operation that changes it there
(`qore_rt_list_push_impl()`), and it notes the value.

Once the flag is set, the walks also enter parts of a value that they left out before, so a value that holds a target
and a part nested so deeply that the stack limit is reached raises the exception for the stack limit.

The flag is not set by the first opaque reference to a list or a hash. `HttpServerAsyncIo` holds the information on
each connection (`connections{uh} @= ...`) in a hash behind an opaque reference, so every process with an HTTP server
would lose the short walks, although none of these hashes is the target of a weak reference.

`examples/test/qore/misc/weak-behind-opaque/weak-behind-opaque.qtest` covers each way in every execution mode and in a
qcc executable. **New code that stores into a list or a hash without `LValueHelper` must call
`qore_weak_note_behind_opaque()` if the container can be held through an opaque reference.**

### Ownership and Program tracking

`QoreValue`'s reference-counting paths treat an opaque reference exactly like a pointer value, which
`isPointer()` returning true for it gives for free. The one addition is that every strong reference
held through an opaque value is registered with the target's owning `QoreProgram`
(`qore_program_private::registerOpaqueTarget()`), balanced in `ref()`, `discard()` and
`takeNodeIntern()`. Registration counts **references, not assignments**: each copy takes its own
reference, so each copy must take its own registration, or the first release would untrack a target
other copies still hold.

Moving an owned value out of a value holder transfers its tag and registration. Returning an owned
copy of a borrowed opaque value acquires another registration. A transfer to a raw node pointer ends
only the registration for the reference being transferred. For example, a native caller taking a
raw list from a `ValueHolder` uses `releaseAs<QoreListNode>()`.

A value read through an opaque reference keeps its opaque representation, and with it one registration,
until it is stored somewhere that converts it, so **every release of a value that can be opaque must end
its registration with its reference**: through `QoreValue::discard()` or `takeNode()`, never by
dereferencing the node it holds directly. IR storage that marks the object it holds with a real reference
(the IR interpreter's slots of object locals and IR-only locals of no type, and their native caches)
releases its value with `qore_release_real_reference_value()` for this reason: it released objects with
`QoreObject::realDeref()` alone, so a target read into such a local stayed registered after its last
reference was released, and the teardown of its Program read it after it had been freed. A library with
debugging checks the rule where it is broken: a hash, list or object freed while it is still registered
aborts (`qore_debug_check_freed_node_not_opaque_target()`).

A **change through an opaque reference** to a hash or a list that is shared copies it (copy-on-write) like a
change through an ordinary reference, and the copy is held through an opaque reference
(`qore_value_copy_on_write()`, `qore_value_with_copy()`, used by `LValueHelper::ensureUnique()` and by a push
in native code): a change in place keeps the reference opaque, so a copy does too, and whether the collector
follows the edge never depends on whether the container was shared. The copy takes a registration of its own,
with the Program of the registration it replaces (the Program making the change if there is none), so the
teardown that breaks a cycle through the reference is the same whether or not the change copied the container,
also when another Program's code makes the change; the value replaced is released as it was held. An lvalue path
that makes a list or a hash of a value held through an opaque reference (`h.a[0] = 1` for an object, `h.il.x = 1`
for a list) releases the value it replaces as it was held too (`LValueHelper::saveCurrentValue()`). A coercion that
copies a value read through an opaque reference for an assignment (`hash<auto!>`, `list<auto!>` and the other
container type conversions) gives an ordinary value, as any value read through an opaque reference is
assigned with `=` as an ordinary reference, and releases the value it replaces as it was held.

`examples/test/qore/misc/dgc-opaque-object-local-release.qtest` covers the locals of every kind, assignments
with `:=` and `@=`, copy-on-write and coercions in every execution mode and in a qcc executable.

`qore_program_private::clearOpaqueTargets()` then deletes every still-registered target during
`waitForTerminationAndClear()`, next to `clearSavedObjects()` and for the same reason: deleting a
target releases its members and breaks the cycle the collector could not see, and it has to happen
while the Program is still valid (`ptid == tid`, data not yet cleared) because the destructors it runs
are user code. This is what bounds the leak an opaque reference can cause to the lifetime of the
Program that created it instead of the lifetime of the process.

Every copy and every release of an opaque value updates its target's entry, from whichever thread makes it, so
the registry is striped: `qore_program_private_base::opaque_shards` holds 64 shards, each with its own lock and
map, and a target's entry always lives in the shard selected by a hash of its address, so all updates of one
target's count are made under one lock. Each shard lock is a **leaf lock**: nothing else may be acquired while it
is held — another shard's lock included — and no user code runs under it. `clearOpaqueTargets()` takes the
Program's entries out of each shard in turn, one lock at a time, and deletes nothing until it has released the
last one. `examples/test/qore/misc/dgc-opaque-registry-concurrency.qtest` copies and releases opaque values from
eight threads, including while the owning Program is torn down.

### Rules

4. An opaque reference is invisible to the scanner. A cycle running through one cannot be collected by
   cycle detection; it is broken only by the holder releasing it, or by Program teardown.
5. `@=` is only correct where the programmer can show the target does not reference the holder back,
   or where the leak is bounded and intended.
6. `QoreParseOptions::ALLOW_OPAQUE_REFERENCES` is a positive option (`QoreParseOptions::POSITIVE_OPTIONS`): a
   Program whose parse options are locked cannot give it to itself — not with the directive,
   `setParseOptions()` or the Program constructor — and only receives it from the Program that creates it. The
   legacy integer mask `PO_POSITIVE_OPTIONS` cannot hold an extended option, so code enforcing the rule must use
   the full-width mask; `examples/test/qore/classes/Program/positive-options.qtest` checks every positive option.
   A module's Program is not locked, so a module may enable the option for its own code.

## Debugging a suspected cycle leak

1. **Count survivors.** Instrument `qore_object_private` ctor/dtor with an atexit dump. For each surviving object, also print `references`, `rrefs`, whether `rset` is non-null, and `rcount`. (See `lib/QoreObject.cpp` around the `qo_register`/`qo_unregister` hooks used during the H2-connection-manager leak investigation.)
2. **Find the blocking member.** For any rset whose objects aren't collecting, look for a member where `references > rcount`. That's the object holding an "external" (DGC-invisible) ref.
3. **Trace the ref.** Grep the C++ code that interacts with the leaked class for `->ref()` / `->deref()` pairs. A ref taken on a `QoreObject*` stored as a raw pointer with no corresponding internal-member slot is the bug.
4. **Fix at the C++ layer.** Either move the ref into a `private:internal` member (Pattern A) or provide a `scanMembers` (Pattern B). Never push cycle-breaking responsibility into `.qc` / `.qm` code — that violates the platform guarantee.

## Diagnosing scan contention

Under load, threads parked in `RSetHelper::RSetHelper()` say only that scans are waiting. Two diagnostics say for
which objects, how much of the graph they walk and whom they wait for.

**Scan accounting** (`QORE_SCAN_STATS=<path>`, read once at startup, so it is enabled for the whole process or not
at all; when off, a scan costs one branch on a constant and a node one more). Each scan is accounted by the name of
its root — an object's class name, or `<closure-variable>` for all closure-bound variables, as the collector does
not keep the names of variables — in a fixed table of 1,024 rows claimed
without a lock (the last row, `<other>`, collects every root that does not fit). A scan accumulates its counts
locally and adds them with relaxed atomic operations when it ends, so accounting adds no lock and no shared write
per node. The columns: scans that ran; scans deferred because the root had real references; scans skipped because
another thread had just scanned the root; passes abandoned on a lock conflict (`restarts`); passes restarted to
take the r-sections exclusively; graph nodes entered (objects, closure-bound variables and containers); total time,
time blocked waiting for another thread, and the longest single scan; and the nodes of each committed graph that
are not in a sealed component (`unsealed`: the root's component and every component that cannot be recorded in a
closed region, counted by `assignRegions()`). The nodes entered depend on which closed regions were current, and so
on the order of the scans made by other threads, and include abandoned and restarted passes; the unsealed nodes are
fixed by the graph, so a test that checks how a scan's work grows with a part of the graph compares them
(`examples/test/qlib/HttpServer/scan-size/HttpServerScanSize.qtest`). The table is written to `<path>.<pid>` at
exit — every process of a cluster inherits the variable, and each writes its own file — and read at any time with
`get_scan_stats()`. Root names are copied when a row is claimed and never freed, because a class name is freed with
its Program while the table lives as long as the process.

**Scan waits** are always recorded, because they are only written where a scan already blocks: when a pass
abandons on a lock held by another thread, `setNotificationIntern()` records that thread on the notifier, the scan
records the name of the object it could not lock (copied then, since the object can be freed while the scan waits),
and the constructor registers the wait in a small registry for as long as it lasts. `get_scan_waits()` returns the
waiting threads with their scan root, the object each waits for and the thread holding it, whether the thread waits
for that thread's scan to complete or for the lock's release, how many passes the scan has given up and how many
nodes the last one had entered — a scan that keeps restarting over a large graph is visible without
`QORE_SCAN_STATS`; a debugger attached to a
process calls `qore_dump_scan_waits()` (exported C function, no debug information needed), which only tries the
registry lock, so it cannot hang a process stopped while another thread updates the registry.

Debug builds add `dbg_hold_object_lock()` and `dbg_scan_wait_notify()`, which make a wait deterministic for
`examples/test/qore/misc/dgc-scan-accounting/dgc-scan-accounting.qtest`.

## Allocation failures (OOM) during cycle collection

`qore_object_private::customDeref()`, `ClosureVarValue::deref()`, and the DGC helpers they call (`RSetHelper`,
`RSetDerefHelper::recordDecision()`, `RSet::canDelete()`, `qore_dgc_watch_node()`, `RObject::deleteOrDefer()`, and
`RRegion::deref()`) can run from `noexcept` destructor paths (such as `~CodeContextHelperBase()`), so `std::bad_alloc`
must never escape them (`qore#9057`):

- **Allocation-free region teardown:** `RRegion::deref()` is `noexcept` and threads regions whose refcount reaches zero
  through an intrusive `deref_next` singly linked list, avoiding any heap allocation during rollback or destruction.
- **Strong exception safety on held edges:** when `RSetHelper::checkNode()` holds a value read from a private-data
  container (`RSetHeldEdgeHelper`), it appends to `held_nodes`/`held_objects` (amortized geometric growth) and rolls
  back with `pop_back()` if `held.insert()` throws, before calling `ref()`/`tRef()`. Every entry in `held` therefore
  corresponds to an actually held reference across rollback and retry (`assert(held.size() == held_nodes.size() +
  held_objects.size())`).
- **Transient vs. persistent OOM and the intrusive retry list:** the allocation-free intrusive retry list
  (`dgc_retry_head`, protected by `node_watch_lock`, holding a `tRef`) handles OOM across three DGC paths:
  - `RSetHelper::RSetHelper()` retries once immediately (`oom_attempt == 0`) on transient OOM so the last external
    release collects an unreachable cycle without needing another dereference. Under persistent OOM (two consecutive
    allocation failures), the object is marked `deferred_scan = true` and enqueued onto `dgc_retry_head`.
  - `RSet::canDelete()` / `RSetDerefHelper::recordDecision()` retries once immediately (`oom_attempt == 0`) on
    transient OOM; under persistent OOM, `RSet::canDelete()` leaves the valid set in place and enqueues the initiator
    onto `dgc_retry_head` without setting `deferred_scan`.
  - `qore_dgc_watch_node()` enqueues the set's representative onto `dgc_retry_head` on the first allocation failure,
    without an immediate retry and without setting `deferred_scan`.
  In all three cases, collection then occurs on the next `QoreObject::customDeref()`, `ClosureVarValue::deref()`,
  non-final watchable-container release (`qore_dgc_node_dereferenced()`), or `qore_cleanup()` once memory is available
  again.
- **Why `qore_dgc_node_dereferenced()` drains on non-final container releases:** if `qore_dgc_watch_node()` fails to
  register a container-mediated cycle's external container under persistent OOM, the last external release of that cycle
  can be a non-final deref (e.g. refcount `2 -> 1`) of a hash, list, or closure with no `QoreObject::customDeref()`
  running. Draining the retry list when `qore_dgc_retry_count > 0` ensures such cycles are collected at that release (or
  at `qore_cleanup()`); `node_watch_lock` is released before `releaseCycleReference()`, and a thread-local reentrancy
  guard (`draining_dgc_retry`) prevents nested drains.
- **Deferred deletion fallback:** when `RObject::deleteOrDefer()` cannot allocate a deferred-delete queue entry, it
  reuses the current queue or falls back to direct deletion instead of throwing.

`examples/test/qore/misc/alloc-failure/custom-deref-alloc-failure.qtest` covers each of these paths with
`dbg_fail_allocation(..., -11)`.

## Related files

- `include/qore/intern/RSet.h` — `RObject`, `RSet`, field declarations, `edge_gen`, `rclosed`, `rset` and
  its `rcount` invariant, the container-edge and per-container counting memos.
- `include/qore/intern/RSection.h` — r-section lock semantics.
- `lib/RSet.cpp` — `canDelete`, `deref`, `checkDeferScan`, invalidation, and the scanner proper
  (`RSetHelper::scan()`: the component search, and `countInternalReferences()`: `rcount` assignment).
- `lib/QoreObject.cpp` — `scanMembers`, `scanMembersIntern`, `customDeref`, the dispatcher that calls private-data scanners.
- `lib/QoreQueue.cpp` — `qore_queue_private::scanMembers` (Pattern B reference implementation).
- `lib/QC_TreeMap.qpp` — TreeMap custom scanner (Pattern B).
- `include/qore/AbstractPrivateData.h` — `AbstractScannablePrivateData` and `QorePrivateDataScanner`, Pattern B for
  modules; `QoreObject::addPrivateDataScan()` and the marks are in `include/qore/QoreObject.h`.
- `modules/dataframe/src/DataFrame.cpp`, `GroupedDataFrame.cpp` — Pattern B in a module, with one reporter for
  each shared column.
- `lib/QC_StreamReader.qpp` — `internal_members` + `setValueIntern` (Pattern A reference implementation).
- `include/qore/QoreObject.h` — `realRef`/`realDeref`, `QoreObjectRealRefHelper`.
- `lib/Variable.cpp`, `lib/thread.cpp`, `lib/FunctionCallNode.cpp` — `realRef` call sites showing legitimate uses.
- `lib/Variable.cpp` — `LValueHelper::~LValueHelper` (scan trigger), `ClosureVarValue::getLValue` (`robj` for
  closure-bound and thread-safe locals).
- `lib/QoreTypeInfo.cpp` — `QoreTypeSpec::acceptInput`, the only `suppressObjectScan()` caller.
- `lib/Variable.cpp` — `LValueHelper::startContainerRemoval()` / `removalKeptGraph()`, the removal scan rule.
- `examples/test/qore/misc/dgc-remove-scan/dgc-remove-scan.qtest` — scan counts and cycle collection for
  `remove` and `delete` in every engine.
- `examples/test/qore/misc/reference-arg-binding.qtest` — cycle-collection and scan-cost regression tests for
  reference argument binding.
- `examples/test/qore/misc/shared-container-cycles.qtest` — cycles reached through a container
  shared with an object outside the recursive set.
- `examples/test/qore/misc/dgc-graph-components.qtest` — cycles held through lists, objects, closures and queues
  from outside, long cycles and chains in a thread with a small stack, and the scan time of shared containers.
- `examples/test/qore/misc/shared-container-dense-cycles.qtest` — dense graphs sharing one container.
- `examples/test/qore/misc/dgc-closed-sets.qtest` — closed recursive sets: the scan cost, the three rules that
  keep the mark accurate, and collection through and around them.
- `examples/test/qore/misc/dgc-unchanged-sets.qtest` — a scan that finds the set already in place leaves it,
  its watches and its counts alone.
- `examples/test/qore/misc/dgc-deferred-scan-sets.qtest` — a container grown one entry at a time while its
  holder has real references: every deferred scan discards the set recorded for the holder.
- `examples/test/qore/misc/dgc-deref-fast-path.qtest` — dereferences outside a recursive set take no
  r-section, dereferences inside one still do, and cycles formed around shared values are still collected.
- `examples/test/qore/misc/dgc-scan-avoidance/dgc-scan-avoidance.qtest` — the scans made by member writes to a
  recursive set held in each common way (plain local, method call, closure-bound local, non-root member, list,
  registry, opaque registry, long-lived holder), per execution mode and from a compiled module, each paired with
  its collection. The checks are included in the worker's main program, because code in a module loaded from
  source does not take the execution mode given on the command line.
