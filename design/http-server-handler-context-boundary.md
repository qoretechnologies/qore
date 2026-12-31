# HttpServer handler context boundary: server frames and their marker

**Status:** implemented (`qlib/HttpServerUtil.qm`, `qlib/HttpServer.qm`, `qlib/WebSocketHandler.qm`,
`qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc`; check: `examples/test/runner/test_server_frame_marker_sites.py`;
tests: `examples/test/qlib/HttpServer/HttpServerFrameMarker.qtest`,
`examples/test/qlib/HttpServer/HttpServerFrameMarkerSkip.qtest`)

The HTTP server modules run a handler's code on threads that the handler does not own: the server's I/O threads, the
controller's handler pool, a persistent session's thread.  A handler that needs a context for its code (for example the
context of the application that owns the handler) sets it up in `saveThreadLocalData()` and tears it down in
`restoreThreadLocalData()`, which the server calls around the handler's code: a **server frame**.  The marker of
qore#9079 lets the handler tell such a frame from a call of these public methods by any other code, so that it can set
up a context that only the server's frames may get.

## Frames

The server enters a frame with

```qore
*hash<auto> tld_save;
ServerFrameMarker tld_marker = ServerFrameMarker::enter(handler, \tld_save);
on_exit handler.restoreThreadLocalData(tld_marker, tld_save);
```

`enter()` creates the marker, calls `handler.saveThreadLocalData(marker)` and deactivates the marker when the save
returns; when the save throws, the exception is passed on and no restore is due.  The frames:

| Source | Method | Frame |
|---|---|---|
| `HttpServer.qm` | `HttpServer::dispatchHandlerRequest()` | the handler's `handleRequest()` |
| `HttpServer.qm` | `HttpServer::handleRoutedRequest()` | `sendReply()`, which runs WebSocket `registered()`/`startImpl()` and SSE setup |
| `HttpServer.qm` | `ResponseAfterSendNotifier::call()` | the `after_send` callback |
| `HttpServer.qm` | `UpgradeHandoffGuard::fire()` | `upgradeAbandoned()`, when it is not called in the request's frame |
| `WebSocketHandler.qm` | `WebSocketStreamProcessor::processFrames()` | HTTP/2 and HTTP/3 WebSocket messages |
| `WebSocketHandler.qm` | `WebSocketStreamProcessor::callGotRawMessageControl()` | HTTP/2 and HTTP/3 WebSocket control frames |
| `WebSocketHandler.qm` | `WebSocketHandler::endAsyncConnection()` | the end of a WebSocket connection |
| `HttpServerAsyncIo/HttpWebSocketPollOperation.qc` | `HttpWebSocketPollOperation::processServerFrame()` | HTTP/1.1 WebSocket messages on the handler pool |
| `HttpServerAsyncIo/HttpWebSocketPollOperation.qc` | `HttpWebSocketPollOperation::callGotRawMessageControl()` | HTTP/1.1 WebSocket control frames on the handler pool |

A handler's code also runs without a frame in a few places: `canHandleInline()` and `handleInlineRequest()` (inline
requests, answered on the callback dispatcher), `handleExpectHeader()` and the start of a socket handler, which run
before the request's frame.

### Frames that run no code of the handler (qore#9323)

The frames of a request (the request and the reply) and of a WebSocket message (`HttpServer::handleRequest()`,
`WebSocketStreamProcessor::processFrames()`, `HttpWebSocketPollOperation::processServerFrame()`) are entered only if
`ServerFrameMarker::needsFrame(handler)` is `True`: a handler whose class hierarchy declares neither
`saveThreadLocalData()` nor `restoreThreadLocalData()` besides `AbstractHttpRequestHandler` gets the four defaults,
which do nothing, so a frame would run none of its code and is skipped (with the marker, `enter()`'s caller check and
the two calls, it was most of the cost of a WebSocket message's dispatch).  The other frames (`after_send`,
`upgradeAbandoned()`, the end of a WebSocket connection) are entered for every handler, at most once per request or
connection.

```qore
*hash<auto> tld_save;
*ServerFrameMarker tld_marker;
if (tld_frame) {
    tld_marker = ServerFrameMarker::enter(handler, \tld_save);
}
on_exit if (tld_marker) {
    handler.restoreThreadLocalData(tld_marker, tld_save);
}
```

`needsFrame()` decides from the declarations of the classes of the handler's hierarchy (reflection:
`Class::getClass()`, `getClassHierarchy()`, `getMethods()`), never from code that the handler's class can override:
every class of the hierarchy that declares a method of either name, of any variant, normal or static, counts, also a
parent of the handler's class, a class inherited besides `AbstractHttpRequestHandler` (whose method the language can
call instead of the base class's) and a class with the base class's name; the base class is always in the hierarchy
(the handler's type) and declares both, so the result is `False` only if no other class declares one.  It fails closed
(`True`) if the hierarchy cannot be read, and without the `reflection` module.  The decision is kept by class ID
(class IDs are never reused) in a `private:internal` static member of `ServerFrameMarker`: a static member of a class
of a trusted module, which a sandboxed Program's code cannot write (also not with reflection) and restricted code
cannot reach.  The server keeps it where the frames read it: in the handler's `HandlerInfo` (`tld_frame`, decided
when the handler is set, as `handler_socket_view` is), which `HttpServer::handleRequest()` copies to a local for the
request and the reply when the request is routed (`True` until then), so a request pays no reflection; in a
`private:internal` member of the stream processor (decided when it is created) and in the poll operation's
`frame_target`, next to the `server` flag (decided by `setConnection()` from the handler that it sets, whoever calls
it); a WebSocket message pays no reflection either.  The marker condition of a frame that is entered is unchanged
(for the stream processor: the server started the stream and the frame was read from the context that `startImpl()`
created for it, compared by identity).  A handler of a class that only implements the methods (not an
`AbstractHttpRequestHandler`) is called by name as before.

A handler cannot get a frame skipped while its code runs at the save or the restore: a skipped frame calls neither
method, and the decision depends only on the declarations of the committed classes of its hierarchy, which do not
change; a copy of a handler (`copy()`) is of the same class.  The flags are kept in objects of the server modules
(`HandlerInfo`, the stream processor, the poll operation) and in the static cache of `ServerFrameMarker`, none of which
the handler's code is given; a flag that was wrong would still not run the handler's code without a frame (`False`
skips its save and restore) nor weaken a frame (`True` enters a frame with the marker check as before).

The server calls only the overloads with the marker, `saveThreadLocalData(ServerFrameMarker)` and
`restoreThreadLocalData(ServerFrameMarker, *hash<auto>)`; their defaults call the methods without it.  They are
overloads, not an optional parameter: an existing override of the method without arguments is a variant of its own in
Qore, so a parameter added to the old method would make the server bypass existing overrides.

## The marker

`ServerFrameMarker` (final, `private:internal` constructor, copy method and members) holds the thread that created it,
the handler that the frame was entered for (a weak reference), whether its frame is being entered and whether it was
claimed.  `ServerFrameMarker::isServerFrame(marker, handler)` (also `HttpServer::isServerFrame()`) returns `True` only
for that handler, only on that thread, only while the handler's data is being saved, and only once; a marker that is
kept and checked later, checked on another thread, checked for another handler, checked a second time or given to the
restore does not pass.  The handler binding stops a handler from passing the marker of its own frame to the save of
another handler (whose check would otherwise claim it); a handler therefore checks the marker first in its save,
before any other code runs.  The default `copy()` would give an object with the same state that stays valid, so
`copy()` is `private:internal` (and throws if the class ever called it).  It is one small object per frame.

## Trust rule: code identity

A marker can pass only if the immediate caller of `enter()` (`SandboxManager::getImmediateCaller()`) is library code
of one of `ServerFrameMarker::ServerModules` (HttpServer, WebSocketHandler, HttpServerAsyncIo: the modules that
enter frames around a handler's code; ServerSentEventHandler has none and is not listed):
the code of a module of that name loaded from a trusted module directory (the directories of `QORE_MODULE_DIR` and the
standard module directories; not one that a script adds with `%prepend-module-path`).  For any other caller `enter()`
still calls the save, with a marker that never passes, so that a server whose modules are loaded from another
directory serves its handlers as before; it only cannot give them a frame that they can verify:

| Caller | Why its marker never passes |
|---|---|
| a module of a server module's name loaded from another directory | it is not library code |
| code that is not a module's (the host's too) | it is not a server module's |
| a call reference to `enter()`, also one that trusted code created | a call reference runs its target: the code that calls it is the immediate caller |
| an override of a method of a server class | the override is the code of its class's Program |

The guarantee holds against restricted code and against code that a sandbox isolates as a tenant only:

| Code that forges a kept marker by reflection | Result | Rule |
|---|---|---|
| its Program restricts a functional domain, or a restricting sandbox governs it | `REFLECTION-ACCESS-ERROR` | reflection's member access (`QoreReflectionCaller`, `lib/QoreReflection.cpp`) |
| otherwise (not restricted), a trusted (governed) sandbox at `QSEL_TENANT_ISOLATION` (the default) governs it | `SANDBOX-OBJECT-ACCESS-ERROR` | the owner rules: no sandbox owns a marker that the server creates, as `enter()`, a static method of library code, creates it outside any governed call |
| no sandbox governs it and it is not restricted, or only a trusted sandbox at `QSEL_CODE_SAFETY` governs it | the forged marker passes | trusted code, as elsewhere in Qore |

The rows are checked in this order: restricted code gets the first error whatever the enforcement level of its sandbox
(reflection's member access is checked before the owner rules).  A marker that host code creates by calling `enter()`
itself inside `SandboxManager::callGoverned()` is owned by the governed sandbox, as every object that such a call
creates; the server modules never do that.  Such trusted code can set the `private:internal` state (`active`, `claimed`, `tid`) of a marker that it keeps, which
then passes `isServerFrame()`; a passing marker is no proof against plugin code in the same process that runs that
way.  `HttpServerFrameMarker.qtest` ("reflection on a marker") checks every row.

`HttpWebSocketPollOperation` is a public class whose `setConnection()` attaches a connection and a handler, so code
that has a socket could have the server module's code run frames around a connection of its own.  The server reaches
it only through `HttpWebSocketPollOperationHandle` (`HttpServerUtil`), whose constructor is public: the handle records
whether a server module created it, checks that its own immediate caller is a server module (as above) and passes
the result, with the grant's verdict, on (`server_verified`), which the poll operation counts only when its immediate
caller is `HttpServerUtil` library code; `processServerFrame()` passes that to `enter()` (`live`).  So the frames of a
connection that other code sets up never pass: neither directly, nor through a handle that it creates for its own
poll operation, nor through the server's handle (which a handler finds in the context of its start), nor with a flag
that it passes.  That the handle was created by a server module is defence in depth: the grant's handle identity
already requires the server's handle.

The server modules' own code can still be made to attach a connection: `start()`, `WebSocketHandler::startImpl()` and
`WebSocketHandler::startAsyncWebSocketForRequest()` are public, take the context (with the poll operation's handle or an
HTTP/2 or HTTP/3 stream queue) from their caller, and call each other, so no check of the immediate caller of one of
them tells whether the server started the connection.  The server says so explicitly instead: right before it calls
`start()` or `startAsyncWebSocketForRequest()`, `HttpServer` calls `grantServerStart()` with the socket, the poll
operation's handle and the context (with its `header-info` hash: the stream queue and the server's callbacks) that it
passes, and `revokeServerStart()` when the call returns.  The grant is per handler and thread (`private:internal`),
only `HttpServer` code can give or remove it (`SERVER-START-ERROR` for any other caller), and only `HttpServer` library
code (loaded from a trusted module directory) records one: an `HttpServer` loaded from another directory starts its
connections as before, and they are not verified.  `WebSocketHandler::startImpl()` takes the grant once, before its
own setup runs (so code that the start calls, such as `getConnectionImpl()` or `registered()`, finds no grant to
reuse; a subclass that takes it earlier, in an override of `start()`, only makes its own connection unverified).  The
connection is the server's only if its socket and handle are the grant's objects and its context equals the grant's
with `===` (a deep comparison with exact types, in which the closures and objects, such as the stream queue, the
callbacks that receive the stream processor (`register_stream_listener`), the processing of its messages
(`ws_submit_messages`) and the end of the connection (`ws_submit`), compare by identity, so a changed id, peer, user or
callback fails it); that result goes explicitly to the handle's
`setConnection()` (counted only from server-module code, and only for a handle that a server module created), to the
stream processor (a class that the module does not export, kept in a `private:internal` member of the connection) and
to the end of the connection.  The stream processor reads the frames of HTTP/2 and HTTP/3 from the stream context
that the connection's `getStreamContext()` returns, as before (`WebSocketConnection::setStreamContext()` is public API,
and code such as a test can give the connection a context of its own), but the marker of a frame passes only if the
frame was read from the context that `startImpl()` created for the server's stream and gave the processor, kept in a
`private:internal` member and compared by identity: a connection subclass or other code can supply frames through
another context, which are processed as before, but never frames that pass (the items that a handler's own code puts
in the stream queue of the server's context are another case, described below with the data of a frame).  A context
that other code passes to
`start()`, `startImpl()` or `startAsyncWebSocketForRequest()`, a handle, stream queue or callback that a handler swaps
into its own context, or a start that runs inside another start, gives frames and an end that never pass.  The poll
operation keeps the connection, its handler and the flag in `private:internal` members and enters the frame in a
`private:internal` method, so no subclass can pair a connection of its own with a frame that passes.  Each frame of the
poll operation reads the connection, the handler and its flag as one value, so a `setConnection()` that runs meanwhile
cannot pair a handler with another connection or another connection's flag.

The marker attests **code identity**, not provenance: that the server's code entered the frame around a handler's code,
not whom that code serves.  It cannot attest provenance, because the server's own frames for a handler that restricted
or sandboxed code created (for example an object of a subclass of a trusted handler class that tenant code created)
are attributed to that code by Qore's caller rules.  Measured at the frames with such a handler (all but that of an
abandoned upgrade):

| Frame | `frame` / `trusted_frame` | `restricted` |
|---|---|---|
| request, reply | 2 / 1 | False |
| HTTP/2 WebSocket messages | 2 / 2 | False |
| WebSocket end, HTTP/1.1 WebSocket messages (handler pool) | 2 and 1 / none | True |

The work for the handler (methods of its objects, the tasks and callbacks created for them) is the tenant's in Qore's
terms.  A tenant calling a closure that a module created gives 3 / 3 (directly) or 2 / 2 (from a pool task) with
`restricted` False, the same as the HTTP/2 frames, so no rule over the immediate caller, `trusted_frame`, `restricted`
or `isCallerRestricted()` can refuse a server-module closure called by tenant code without refusing the server's own
frames for a tenant's handler; `isImmediateCallerModule()` refuses restricted callers and therefore those frames too.
For the same reason a frame of a server that other code created and gave a handler to is a server frame around that
handler's code.

Nor does the marker attest the data of a frame: it tells a handler that the server's code runs its code for a
message, not that the peer sent the message.  A handler gets the stream queue of an HTTP/2 or HTTP/3 WebSocket
connection in the start context (in `getConnectionImpl()`, for example), and items that its own code puts in that queue
are read as frames of its connection, in frames whose markers pass; the same code could call its own methods with any
data anyway.  A handler checks the data of a message as data from the peer.

A closure of a server module is server code wherever it runs, and its frame would be a real server frame; the server
modules therefore never call `enter()` in a closure, and `test_server_frame_marker_sites.py` enforces it over the Qore
source in qlib:

- the calls of `enter()` are pinned to the 9 calls in the 9 frame methods above, with their number of calls; a call
  anywhere else, in a closure, or a call reference to `enter()` fails
- the handler's bracket is pinned too, so that no server code runs a handler's code around a save without a marker: in
  the server modules' sources and `qlib/HttpServerUtil.qm`, `saveThreadLocalData()` is called only by `enter()` and by
  the default `saveThreadLocalData(ServerFrameMarker)`, and `restoreThreadLocalData()` only with the frame's marker
  (`tld_marker`) in a frame method, once for each of its calls of `enter()`, and by the default
  `restoreThreadLocalData(ServerFrameMarker, *hash<auto>)`; a call reference to either, or a call in a closure, fails;
  a call by name (the method's name as a string literal, as `call_object_method()` takes) is allowed only in
  `HttpWebSocketPollOperation::processServerFrame()` and `HttpWebSocketPollOperation::callGotRawMessageControl()`,
  once in each for each method, for a handler of another class (one that only implements the methods), which is called
  without a marker as before
- the WebSocket frame methods are `private:internal` and `HttpServer::handleRequest()` is private (a subclass of
  `HttpServer` is a server that other code creates), so other code reaches them only through a closure that calls one
  or a call reference to one; those in the server modules' sources are pinned (`ALLOWED_REFERENCES`: the listener's private request
  method, the `after_send` call run in a new thread, a WebSocket stream pass and a frame run synchronously as work of
  the module cleanup, and the end of a WebSocket connection kept by the connection's poll operation or stream
  processor or given to the context's submit callback, whose marker passes only for the granted connection), and a
  new one fails
- a string that names `ServerFrameMarker` fails (a dynamic reference, as `call_static_method()` takes); in the server
  modules' sources a dynamic call of a static method (`call_static_method()`, `call_static_method_args()`,
  `Program::callStaticMethod()`) and a class lookup by a name that is not a string literal (`Class::forName()`) fail
  too, as a name built at run time is not visible to the check; only `SandboxManager::createTrustedBuildCall()` and
  `SandboxManager::createSystemThreadCall()` can be called with their names as string literals
- comments, string contents and regular expression literals are skipped; a closure's header may contain hash
  literals (parameter defaults)

`qlib/HttpServerUtil.qm`, which defines the class, is scanned like the other sources: it is not a server module, but
calls within one Program are not frames, so an `enter()` in its code that a server module calls would have that module
as its immediate caller.  The check is a guard against mistakes in the server modules, not against code that is not theirs:
the run-time rule holds whatever other code does.

## Tests

`HttpServerFrameMarker.qtest` runs the frames of the request, the reply, `after_send`, HTTP/1.1 and HTTP/2 WebSocket
messages and the WebSocket end for handlers of an unrestricted and of a sandboxed, restricted Program and checks the
marker at each: it passes once for its handler, not for another handler, not on another thread, not in the restore,
not after its frame, it cannot be copied, and each save has one restore with its marker.  A marker that the save keeps
without checking it does not pass in the restore or after the request; a handler that gives the marker of its frame to
another handler's save does not make it pass there and still passes it itself; a save that throws has no restore; a
handler that overrides only the methods without the marker is still called.  The markers of `enter()` never pass for
the host's code, an unrestricted and a restricted Program's code, a call reference (called by the host, an unrestricted
and a restricted Program), an override of a server class's method and a server module's name loaded from an untrusted
directory in a child process (the same module from a trusted directory passes), nor for a module that is not a server
module loaded from a trusted directory; a server whose modules a child process loads with `%prepend-module-path`
serves requests and WebSocket connections, with markers that never pass; a start context that the handler changes in
its own start, also outside its header information, gives frames and an end that never pass; the frames read from a
stream context that a connection subclass returns from `getStreamContext()` are processed but never pass; the
HTTP/1.1 WebSocket frames of a
poll operation that test code set up do not pass; `new ServerFrameMarker()` does not parse outside the class.  The
test needs the repository's `qlib` in `QORE_MODULE_DIR` (as `run_tests.sh` sets it), so that the server modules are
library code.

`HttpServerFrameMarkerSkip.qtest` checks `needsFrame()` for classes that declare the methods (with and without the
marker, the restore only, a parent's, a mixin's before and after the base class and with `private:internal` access, a
`private:internal` method, another variant, a static method, a class with the base class's name) and that do not, also of an unrestricted and of a sandboxed, restricted Program and
for two classes of the same name in two Programs; with any build of the library it checks that the save and the
restore of a handler that declares the methods run in each frame of a request and of a WebSocket message (HTTP/1.1 and
HTTP/2) and that its marker passes; with a debug build of the library it also sets the test hook of `enter()`
(`ServerFrameMarker::dbgSetEnterHook()`) and checks that the server enters no such frame for a handler that declares
neither method, and enters each of them for one that does.
