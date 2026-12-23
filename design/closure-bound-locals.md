# Closure-bound local variables

A local variable that is passed by reference (`\var`) or captured by a closure is *closure-bound*: its value does not
live in the frame but in a heap-allocated `ClosureVarValue` (`include/qore/intern/LocalVar.h`), so that the reference
or the closure can use it after the expression that took it, and from other threads. A local variable used in a
`background` expression is not: the background operator takes its value when the thread starts (AST:
`copy_value_and_resolve_lvar_refs()`; IR, JIT and AOT: the operands of the instruction starting the thread, see
`background-helpers.md`), so it stays an ordinary frame local (`store.local` and `load.local` in `--ir-dump`), and a
closure in the expression captures only what that closure itself uses. The parser decides this for the variable as a whole
(`ParseReferenceNode::parseInit()` and the closure parser call `VarRefNode::setThreadSafe()`), so the variable is
closure-bound in every execution of the function, whether or not the reference or closure is ever shared.

A `ClosureVarValue` is an `RObject`: it has a read-write lock (`rml`), and a write that changes the objects its value
reaches starts a recursive-reference scan rooted at the variable (`LValueHelper::~LValueHelper()`, see `dgc.md`).
That scan walks the whole graph reachable from the value, taking the r-section of every object in it, so a variable
that holds a shared object - a table, a listener, a connection - contends with every other thread using that graph.

## Who can reach a closure-bound variable

- The frame that created it, through its entry on the thread's closure-variable stack
  (`ThreadClosureVariableStack::instantiate()`). The entry holds a reference until the variable goes out of scope.
- A reference to it: `ClosureVarValue::getReference()` returns a `VarRefImmediateNode` that holds a reference.
- A closure that captured it: the closure's environment holds a reference. A closure captures the variables it
  uses, including those used only by closures nested in it (`thread_get_closure_vars_for_vlist()`); that is also
  true of a closure run with `background` (`QoreClosureParseNode::evalBackground()`). Background closures used to
  capture the thread's whole closure-variable stack, so a thread kept every closure-bound variable of the frame that
  started it, and of all its callers, until it ended;
  `examples/test/qore/closures/background-capture/background-capture.qtest` checks that they are released when
  those frames return, in each execution mode and from a compiled module.
- The closure-variable stack of a thread that runs such a closure (`CVecInstantiator`): each entry holds a
  reference.
- The collector, through an edge (the reference or closure above, when it is stored in the heap), or through the
  recursive set the variable was a member of (`qore_dgc_node_dereferenced()` takes a temporary reference to a set
  member it finds through a watch, and a dereference with a set can rescan it).

Everything but the frame and the collector holds a reference of its own. New references are made only by the frame's
own thread: `\var` and closure capture are evaluated in the frame, and every other holder copies one it already has.

## A call has its own locals

While a closure runs, its captured variables are *in effect*: `closure_rt_env` is the closure, and a lookup
finds a captured variable there. `qore_rt_instantiate_local()` (native code) does not instantiate a local that it finds
there, as the closure's own body must use the variable that it captured. The locals of a function or method are the same
`LocalVar` objects in every call, so a method that is entered again from a closure that it created would take the
captured variable of the call that created the closure for its own local, and both calls would write the same variable
(#9887). Every call of code that is not a closure therefore takes the captured variables out of effect for the call and
puts them into effect again when it ends, also with an exception:

- `UserVariantBase::eval()` and `evalWithoutHelper()`: calls through the call path, also those that builtin code makes
  (`memberGate()`, `methodGate()`, iterators, `sort()`, calls by name) and destructors.
- `CodeContextHelper` for the body of user code: constructors, also of base classes, and copy methods, which run
  without `eval()`. `UserClosureVariant::evalClosure()` puts the closure's variables into effect after it.
- `ThreadCallFrameHelper` in the fast method calls of `lib/JITRuntime.cpp`: a call of a method of the current object,
  a call through an object and a call of a static method.
- `ThreadSafeLocalVarRuntimeEnvironmentHelper` with no closure in the fast function calls there, and
  `QoreClosureEnvGuard` for the native entries of methods.

The IR interpreter runs a method inline without this only if no local of its body is visible to other code
(`QoreIRFunction::ast_visible_body_locals`), which a captured local is. Code that `background` starts has no
captured variables in effect. A new way to enter user code must do the same;
`examples/test/qore/closures/method-own-locals.qtest` has a row for each.

## A variable that only its frame can use takes no lock and makes no scan

`ClosureVarValue::frameExclusive()` is true when:

- the reference count is one,
- that reference is the frame's (`frame_owned`, set when the entry that created the variable is pushed and cleared
  before that entry releases its reference - `ThreadClosureVariableStack::releaseEntry()`), and
- the variable is in no recursive set (a scan deferred while the frame holds it does not count; see below).

Then no other thread can reach the variable and nothing on the heap refers to it. It is read and written like a
plain local variable:

- `eval()`, `getLValue()`, `remove()`, `getReference()`, `getLValueId()`, `clearValue()`, `getHeldReference()` and
  `evalWeakBorrowed()`, and the IR interpreter's integer increment (`incrementClosureVarIntFast()`), take `rml` only
  when the variable is not frame-exclusive (`QoreSafeVarRWReadLocker` and `QoreSafeVarRWWriteLocker` take an
  optional-lock argument for this).
- `getLValue()` does not make the variable the scan root (`LValueHelper::setClosure()`). A cycle through the
  variable needs an edge into it, and every such edge holds a reference, so while the count is one no change to the
  value can close one. The write that later creates the edge - storing `\var` or a closure in an object or container -
  scans from the object or container it writes, and that scan finds the cycle; `ClosureBoundLocalChecks` checks this
  for each way of making the edge.

Why the frame flag is needed: after the frame has returned, a closure or a stored reference can hold the variable's
only reference while several threads use it through that closure or reference. The count alone would call that
exclusive.

Why the check cannot go stale while the frame uses the variable:

- The count cannot rise from one while the frame is in the middle of an operation on the variable: only the frame's
  thread makes new references, and an lvalue operation evaluates no code of the frame while it holds the variable.
- The count is read with acquire ordering, and every reference is released with release ordering (the lock-free
  release in `RObject::tryFastDeref()` and the locked one in `RObject::deref()` alike). When the frame reads one, every
  access that the holders of the released references made - under the lock - happened before, and so did the frame's
  own flag being cleared, which is stored before its release.
- The recursive-set exclusion covers the collector: with no set, a temporary reference taken through a watch is
  released by the lock-free path, which does not read the value; a deferred scan is left to the frame's own release
  while the frame holds its real reference.

Accesses that other code makes without the variable's methods still lock (`finalize()`, which program teardown runs
after all threads have left, and the interpreter's closure-environment fast paths in `lib/QoreIRInterpreter.cpp`).
Taking the lock is always correct; only skipping it needs the proof above.

## While the frame holds the variable, a scan started at it is deferred

A write that is not frame-exclusive still makes the variable the scan root: a write through a `\var` argument (the
reference holds a second reference to the variable), and a write while a closure that captured the variable exists.
Such a scan walks the whole graph reachable from the value. A variable that holds a context hash with shared objects
in it, written through `\ctx` by the helpers of a loop, then walks the shared graph several times per iteration and
contends with every thread using that graph for the r-section of each of its objects.

None of those scans can find anything to collect while the frame holds the variable. The frame's reference is not an
edge of the object graph, so no recursive set can account for it: every set through the variable sees
`references > rcount` and `RSet::canDelete()` keeps it. A plain local variable in the same position makes no scan at
all.

The frame's reference is therefore a *real* reference (`RObject::rrefs`, see `dgc.md`, "The rrefs deferral"):

- `ThreadClosureVariableStack::instantiate()` sets `rrefs` to one along with `frame_owned`, before any other code can
  see the variable.
- `ThreadClosureVariableStack::releaseEntry()` releases it with `ClosureVarValue::deref(xsink, true)`, a real
  dereference. The last real reference is always released under `rlck` (`RObject::tryFastDeref()` declines it), so
  the release waits for any recursive-set invalidation in progress.
- While `rrefs` is non-zero, `RObject::checkDeferScan()` defers every scan started at the variable, whichever thread
  makes the write, and invalidates any recursive set that a scan started elsewhere recorded for it, as it does for an
  object. A dereference by another holder takes no deferred scan either: `RObject::deref()` only hands it to the
  dereference that finds no real reference left.
- The frame's release takes the deferred scan. If other references remain - a closure or a stored reference kept the
  variable - `ClosureVarValue::deref()` makes it once, even when the variable is in no recursive set yet, and then
  decides collection with the set it found. A cycle made through the variable while the frame held it, such as a
  closure stored in the variable's own value, is collected then. If no other reference remains, the variable is
  deleted and the scan is not needed.

A scan started at an object still enters the variable when it reaches it through an edge, as it enters an object with
real references; that is how a write storing `\var` or a closure in an object or container finds the cycle it makes.

A deferred scan does not end frame exclusivity. While `frame_owned` is set, `rrefs` is one, and `RObject::deref()`
hands a deferred scan only to the dereference that releases the last real reference, so no other dereference reads
the value for it. Once the frame again holds the only reference, its accesses skip the lock as before, and the scan
still waits for the frame's release.

## While the frame holds the variable, the object it holds has a real reference

The deferral above covers scans rooted at the variable. A write to the object the variable holds - `root.x = v`
through a closure, a `\var` argument or the frame itself - starts its scan at that object, and before this change the
object had no real reference from the variable: `check_lvalue_object_in_out()` marks the object held by a local
variable, and a closure-bound variable (`QoreLValue::is_closure`) skipped it, because after the frame has returned the
variable's reference to its value can be part of a cycle. Each such write therefore walked the whole graph reachable
from the object, where the same write to a plain local variable's object is deferred to its release.

While the frame holds the variable that reasoning does not apply: the frame's real reference to the variable already
means that nothing reached through the variable can be collected, so the variable's reference to its value is not a
graph edge any scan could complete a set through. The frame therefore *lends* the variable's value the real reference
a plain local variable gives:

- `ThreadClosureVariableStack::instantiate()` calls `ClosureVarValue::lendFrameReference()` along with setting
  `rrefs`, before any other code can see the variable. `QoreLValue::lendRealReference()` sets `closure_lent` and marks
  the object held now.
- While `closure_lent` is set, `QoreLValue::tracksRealRefs()` is true, and every assignment, removal and release of
  the value marks and unmarks it as it does for a plain local variable, whichever thread makes the change (a closure
  called by another thread, a `\var` argument, `remove` or `delete`).
- A value moved out of the variable keeps its mark: `QoreLValue::assignSetTakeInitial()`, which `remove` and `delete`
  use to take the value into the helper's own lvalue, copies `closure_lent` along with `is_closure`, so the helper
  removes the mark when it releases the value. Without that the object kept a real reference forever and its cycle
  was never collected.
- `ThreadClosureVariableStack::releaseEntry()` calls `ClosureVarValue::revokeFrameReference()` before it clears
  `frame_owned`. `QoreLValue::revokeRealReference()` clears `closure_lent` under the variable's write lock and
  returns the object held, referenced; its mark is removed (`qore_object_private::unsetRealReference()`) after the
  lock is released, because removing an object's last real reference can wait for an invalidation of its recursive
  set, and that can need the variable's lock. The dereference that follows takes the scan the writes deferred: when
  a closure still holds the variable, it finds the cycle kept through it; when nothing does, the frame's own release
  then collects it.
- The release can run code (a destructor), which uses the stack as any code does. `releaseEntry()` therefore works on a
  copy of the entry, in each of its three forms (a variable, a frame boundary with variables left above it, the whole
  stack): nothing that refers to a place of the stack is used across a release.

A closure that outlives the frame, or an exception that unwinds it, ends the lending the same way: the release is the
frame's, whatever made it leave. The writes made while the frame held the variable walked nothing; the one scan they
deferred is made then.

## What is not done: avoiding the heap variable

A referenced local could be kept in the frame when the parser can prove that no reference to it ever leaves the
thread or outlives the frame. That proof is not available where it would matter: a reference passed as an argument
goes to a callee chosen at run time (virtual methods, closures, call references), and a builtin that takes `auto` can
store it (`Queue::push(\var)`), so the reference can reach another thread or the heap in ways the parser cannot see.
The variable therefore stays closure-bound, and the check above makes it cost what a plain local costs while nothing
else holds it.

## Regression coverage

- `examples/test/qore/closures/method-own-locals.qtest`: each kind of code entered again from a closure that it created
  keeps its own locals, and the closure its captured variables; in each execution mode, executables and a module.
  `examples/test/qlib/DataProvider/PipelineOutputCallbackOwnLocals.qtest` does so with nested data pipelines.
- `examples/test/qore/vars/closure-bound-locals/closure-bound-locals.qtest`: scan counts (debug builds) for a
  variable used only by its frame, written through a reference, captured by a closure and released again; the objects
  those scans entered, which is none while the frame holds the variable and one walk of the graph when the frame
  releases a variable that a closure kept; cycles made through such a variable after skipped scans, while the frame
  held it (directly and through a reference argument) and after the frame returned are collected; closures whose frame has returned called by
  several threads; in this program, each execution mode and a compiled module.
- `examples/test/qore/misc/dgc-scan-avoidance/dgc-scan-avoidance.qtest`: writes to the object a closure-bound
  variable holds walk nothing while the frame holds it - made by the frame, through a `\var` argument, and by several
  threads through a closure - and the cycle is collected when it is released; a closure that outlives the frame, an
  exception that unwinds it, another thread replacing the value, and `remove` of the variable while the frame holds
  it; in each execution mode and a compiled module.
- `examples/test/qore/closures/closure-stack-entry-release/closure-stack-entry-release.qtest` (debug builds): the
  release of a variable whose object's destructor uses closure-bound variables, frames, more than a block of the stack
  and more blocks than it keeps, for each form of the release (`dbg_hold_closure_var_release()`,
  `dbg_closure_stack_release()`); in each execution mode, on the IR tier and in a compiled program.
- ThreadSanitizer, with a module-free driver doing the same across threads, reports no race.
