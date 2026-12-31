# HttpServer log callback: a value of the application with each message about a request

**Status:** implemented (`qlib/HttpServerAsyncIo/HttpRequestLogContext.qc`,
`qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc`, `qlib/HttpServerAsyncIo/HttpConnectionPollOperationBase.qc`,
`qlib/HttpServer.qm`, `qlib/HttpServerUtil.qm`, `lib/QoreSocket.cpp`)

The async I/O controller writes messages about a request after its handler has returned, on other threads: about a
response that is still being sent, the end of an SSE stream or of a WebSocket connection.  An application that tags its
log messages by thread cannot tell which request such a message is about.  `HttpServer::setLogCallback()` gives the
controller's messages to a callback, each with a value that the application set for the request.

## Where the value lives

In an `HttpRequestLogContext` object for each request, in the request's context (`cx."log-context"`).  Every later
state and closure of the request holds the context or the object, so there is no table to clean up.  The value is
never kept in:

- the thread: messages come from handler threads, callback workers and the thread of a stop;
- the connection's entry of HTTP/2 and HTTP/3, which belongs to all streams;
- the context of a later request of a kept-alive HTTP/1.1 connection, which gets an object of its own.  The entry of
  an idle connection can still hold the last object; the state of its operation says that messages are not about it.

The object is made only if a callback is set when the request arrives, so a handler tests for it.

`setValue()` works once, at any time, also after the handler has returned (the user of a stream can be known only
later).  The value is plain data without an object or code at any depth: the last reference to it can be released on any
thread, and no destructor of the application may run there.

## Which messages have a value

Messages about a request go through `logRequest()` with the request's object; all others go through `logIntern()` and
have no value (`NOTHING`): listeners, accepts, TLS, idle connections, HTTP/2 and HTTP/3 connections as a whole, start
and stop.  Messages before the application has set the value have none either.  The value is never guessed from the
thread or the connection.

An HTTP/1.1 operation can send a response and then read the next request.  Its `getState()` tells whether an error
belongs to the response (`send-error`) or came after it (`error`), and whether the response being sent is that of a
fast route to a later request (`sending-fast`).

`HttpServerLogContext.qtest` checks the source as well: each call of a log method must be known as one with or without
a request, so a new message without that decision fails the test.

## The callback

- It gets the messages instead of the logger.  Its level decides which messages are made; without one the logger's
  level does; with neither, all are made.
- It runs in the thread that logs.  It must not block, call the server, or wait for a thread that does: some messages
  about listeners and closed sessions are written under a lock of the controller.
- An exception that it raises is dropped, as one of a logger is.
- It gets the controller's messages only, not those of `HttpServer` itself and its listeners.

## Sandboxed code

- Setting the callback and the value takes `SandboxManager::checkObjectOwnedByCaller()`.
- The handler of restricted code does not get the object (`withholdServerValues()`), and a `log-context` key that code
  puts into the context itself is dropped (`ServerContextKeys`). The server keeps the object for the messages up to the
  end of a WebSocket of such a handler.
- An authenticator called for a handler of restricted code acts for that code, so it cannot set the value either;
  a thread that the application started before (not one that the authenticator starts) can.
- No method gives the value to code other than the controller.
