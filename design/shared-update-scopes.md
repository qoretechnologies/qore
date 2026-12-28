# Update scopes of shared objects (qore#8245)

A shared object (`SandboxManager::shareObject()`, the mark that a publication sets with
`SandboxManager::freezePublishedObjects()`) cannot be changed by restricted code, also not through the methods of its
own class.  A class whose shared objects keep state that they build on first use, also in a call for restricted code,
changes them in an update scope: `SandboxManager::updateSharedObject(obj, closure)` in Qore and
`qore_update_shared_object(obj, update, arg, xsink)` in C++ (`include/qore/QoreSharedObject.h`).  The scope is the one
sanctioned way past the freeze: the marks are never cleared.

Only a shared object gets a scope (qore#8934).  A registered object (the mark of a process-wide registration) that is
not shared gets none: code that a sandbox governs changes it with the checks of a registered object, which allow plain
data and refuse an object that no registration accepted, and code under an isolation domain cannot change it at all.

User documentation: the API documentation of `SandboxManager::updateSharedObject()` (`lib/QC_SandboxManager.qpp`) and
of `qore_update_shared_object()`, and `@ref sandbox_shared_objects` / `@ref sandbox_registered_objects` in
`doxygen/lang/222_sandboxing.dox.tmpl`.

## What the core enforces

`qore_object_private::checkOpenSharedUpdateScope()`, `runSharedUpdate()` and `runSharedUpdateNative()`
(`lib/QoreObject.cpp`):
- the object is shared: a registered object that is not shared gets no scope (qore#8934), as the class code that
  writes in a scope tests the shared mark only; code that a sandbox governs changes such an object with the checks
  of a registered object (`qore_registered_caller_decision()`), which refuse it to store an object that no
  registration accepted
- the update may share objects (`qore_caller_may_share_objects()`) only in the scope of a shared object (qore#8934)
- the code that opens the scope is not restricted, and no restricted code was entered since the innermost open scope
  of the thread opened (a scope is not opened by code that restricted code called in a scope)
- a Qore update is a closure that a method of a class of the object created in the code of the calling Program, whose
  Program is not restricted; it runs in one scope only
- a change of the object in the scope is exempt from the shared and registered rules only while no restricted code
  (for the registered rule: no code that a sandbox governs) has been entered since the scope opened, and only for the
  code of the scope's Program and that of the classes that the object inherits; a thread that the scope starts does
  not inherit it; code that was entered counts while it runs, so the object's own code goes on after it returned

The class of an object can be declared in another Program than its base class: an application derives an appender from
one of the `Logger` module, and the code of the base class runs in the module's Program.  That code is the object's own
code as well (`qore_object_private::runsInheritedClassCode()`): a method of a class of the object's hierarchy that runs
for the object itself, in the Program that declared the class, neither of them restricted (qore#9880).  A method of
another object, or a function of the module that the method calls, does not count.

A builtin method that changes what a shared object holds outside its members (a file, a stream, a client), or hands
it out, is called both by the object's callers and by the object's own code in a scope (an appender of a published
logger that processes an event of restricted code calls `LoggerAppenderFile::processEventImpl()` and `getFile()`).
It checks its caller with `qore_check_shared_object_update()` in C++ or `SandboxManager::checkSharedObjectUpdate()` in
Qore (`qore_object_private::checkSharedUpdateChange()`): restricted code is refused as by
`qore_check_shared_object_change()`, except in a scope for the object under the same conditions as a member write
there (`qore_object_private::inOwnUpdateScope()`).  `qore_check_shared_object_change()` and
`SandboxManager::checkSharedObjectChange()` have no such exemption: they are for the changes that the object's own
code never makes for a caller.

## The rule that the core does not enforce

What the update writes is not checked: **an update computes the new state from the object itself (its members and
the objects of its own graph, such as the schema objects of a document) and from the object's own bookkeeping, never
from data that a caller gives** (an argument, an object or code of the caller, a global that a caller can change).
An update that stored a caller's value would carry it into an object that every Program of the process reads, past
the value check of the registration and the freeze of the publication.  Where a method must serve data that a caller
gives (a type built from the caller's schema object, a response copy of the caller's type, the defaults of a caller's
REST client), the result is kept for the caller (the per-Program cache, `SandboxManager::setProgramCacheValue()`), not
in the shared object.

## The audit rule as a check

`examples/test/runner/shared-update-scopes.txt` lists every call site of an update scope in `include`, `lib`,
`modules/*/src` and `qlib` with the class of what it writes; `examples/test/runner/test_shared_update_scopes.py`
(run with the other runner checks, `examples/test/docker_test/test-cmake.sh`) scans the sources and fails for a call
site that the list does not have, for an entry that the scan no longer finds, and for a call that it cannot attribute
to a definition.  A site is the definition around the call (`Class::method`), and `Class::method#<n>` for the n-th call
in it, so that a site that is added, or moved to another definition, needs a line.  The classes:

|!Class|!What the scope writes|!Reason
|`api`|the implementation of the API in the core|not needed
|`helper`|nothing itself: it opens a scope with code that its caller gives, and its callers are the sites; it must be private to its module (a Qore function that is not `public`, a `private:internal` method, a C++ function that is not exported), which the check verifies|needed
|`self-derived`|values computed only from the object itself, such as a type or a compiled regular expression that it builds on first use|not needed
|`derived-state`|the object's own bookkeeping: a constant, a flag, a counter, the state of an operation of the object (a build in progress, its undo records), a removal of what it cached|not needed
|`trusted-state`|values computed from the object and from process-wide state that only code that no sandbox governs changes|needed
|`caller-input`|a value that depends on an argument of the caller|needed: why it cannot carry a caller's data into the object
|`caller-code`|the scope runs code that its caller gives|needed: why that code cannot change the object

A reviewer of a new or changed scope checks the closure's captured variables against the class: every variable that
an update reads must come from the object (or from the object's own bookkeeping); an argument of a public method is
caller data unless the method confirms that it belongs to the object (a shared object accepts only shared objects of
its own graph, for example).  The same review applies to a scope that a module outside this repository opens, which
the check does not scan.

The check matches calls by name in code without comments and string literals (the reader of
`test_process_wide_registry_inventory.py`): a call through a call reference, `call_function()` or reflection is not
seen.  A helper of Qore code is matched in the files of its module (the `.qm` file, or the directory of a separated
module); a helper method only in the definitions of its class.  The tests of `examples/test` are not scanned: their
scopes test the core's checks.
