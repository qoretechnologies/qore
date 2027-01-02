# Privileged class members reachable by subclasses

A class that holds privileges (a connection and its credentials, an HTTP server's listeners, a REST client, a
database table) can be inherited by restricted (sandboxed) code.  The subclass's own code is parsed with its
Program's restrictions, but it reaches every member and method variant of the class that is not `private:internal`,
and so the class's helpers that act without a domain check of their own (qore#7046).

The protection is not a language rule against inheritance but the declarations of the classes:

- a helper of the class, and state that only the class uses, is `private:internal`, which no subclass reaches, in
  any execution mode or in compiled code;
- a member or method that subclasses are meant to use or override (a hook such as `getImpl()`) stays `private`
  (`private:hierarchy`), and its use is part of the class's contract with its subclasses.

## The guard

`examples/test/qlib/PrivilegedClassMembers/privileged-class-members.qtest` lists, through the reflection module, the
members and method variants of the privileged classes that only their class hierarchy reaches (`private`, which is
`private:hierarchy`), and compares them with `privileged-class-members.txt` beside it.  Public members are not
listed: any code reaches them, and a new public API is a decision of its own.

A change that adds such a member to a privileged class fails the test until it is decided: declare the member
`private:internal`, or add its line to the list when subclasses need it.  A member that is removed, or made
`private:internal` or public, fails it until its line is removed.  `QORE_PRIVILEGED_MEMBERS_UPDATE=1` rewrites the list
from the classes.

The classes are `Classes` in the test: `ConnectionProvider::AbstractConnection`, `HttpServer::HttpServer`,
`RestClient::RestClient` and `SqlUtil::AbstractTable`.  Only the members declared in each class are listed; a parent
class of one of them is guarded when it is in `Classes` too.

## The classes today

- `AbstractConnection`: what subclasses reach is meant for them, either hooks with a default implementation
  (`getImpl()`, `pingImpl()`, `checkLentAsyncTarget()`, `hasCreatorBoundClients()`, ...) or final checks and
  utilities that connection classes call (`checkLentTarget()`, `checkLentNetworkTarget()`, `getLentTargetSource()`,
  `getSafeUrl()`, ...).  Calling a check gives no privilege; its state is `private:internal`.
- `HttpServer`: its listener routing, Alt-Svc and stop state, handler lists and log mask, and its internal helper
  methods, which no subclass in the standard modules, the binary module repositories or the embedding application uses, are
  `private:internal` (qore#7046); what subclasses still reach is listed.
- `RestClient` and `AbstractTable` are listed as they are; their extension points are wide, and a review of each
  member can make more of them `private:internal`.  The helpers of `AbstractTable` that give its description objects without the check of the caller
  (`describeIntern()`, `getIndexesIntern()`, ...) are `private:internal`; the drivers reach them through final
  `*ForLibrary()` accessors, which check a caller that is not library code as `describe()` does (qore#9135).
