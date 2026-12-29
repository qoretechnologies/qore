# Handler threads of one HTTP/2 or HTTP/3 connection

The limit of the open streams (100) does not limit the handler threads of a connection: a stream ends when the client
resets it, but its handler runs on. Three rules bound what one connection can take. The user documentation is in the
HttpServerAsyncIo module (`httpserverasyncio_connection_threads`).

## Places

`Priv::HttpConnectionPlaces` (`qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc`) counts the requests of each
connection that have a handler. A request takes a `Priv::HttpRequestPlace` when it is dispatched and gives it back when
its task ends (or later, see "Bodies that a thread reads"), on every way out: the return or an exception of the
handler, a canceled thread (`release()` runs under `defer_thread_cancel()`), a submission or a preparation that fails,
a dispatch context that cannot be saved, a deleted target, and a task that the pool cancels. `HttpRequestPlaceState`
makes a second release do nothing.

- **Key.** An HTTP/2 connection has the unique hash of its socket, an HTTP/3 connection that of the listener with the
  session ID. The place holds the socket object, so no other connection can get the key while a handler of this one
  runs; session IDs are never reused.
- **Waiting.** A request without a place waits, and gets a free place in the order of arrival. It is not refused, and
  nothing is sent. The queue has no bound of its own: a request leaves it, with its body, when its stream ends, so it
  holds at most the open streams of the connection.
- **WebSocket messages.** The messages of a WebSocket stream run on the handler pool, too
  (`HttpAsyncSocketIoController::submitStreamMessages()`), one task at a time for each stream
  (`WebSocketStreamProcessor::notifyIo()`). The task takes a place with `takeForMessages()`, also above the limit: a
  message that waited for a place could hold up the close of its stream, and its stream already needed a place for its
  request. A client can so have at most the limit plus one thread for each WebSocket that it had open when the limit was
  reached. `releaseIntern()` hands a place to a request that waits only when no more than the limit are taken. There is
  one exception: if only messages have places, one request starts in any case (`canStart()`), as WebSockets whose
  clients always send would stop the requests of the connection otherwise. An extended CONNECT request does not: its
  WebSocket could take one more place each time, and nothing would limit the threads. A message that waits for a thread
  of the pool is no idle time (`hasUnreadFrames()` in `WebSocketStreamProcessor::handleHeartbeatTimer()`). The end of a
  WebSocket (`connectionClosed()`) is not counted.
- **Turns of a WebSocket.** A thread processes the frames of a stream for 100 ms at most (`TurnTime`), and a message
  that runs then to its end. If frames wait after that, `WebSocketStreamProcessor::handOver()` submits the rest of the
  work again, behind what waits for the pool: a client that sends without a pause would keep the thread for good, and a
  few such WebSockets all threads of `max_handler_threads`. The claim on the stream (`processing`) goes to the new
  task, so no other thread reads a frame in between and the order stays. The new task takes its place before the old
  one is released, so the number is one too high for a moment. If the pool takes no task, the thread goes on and tries
  again after a second (`TurnRetryTime`). HTTP/1.1 WebSockets, whose frames run on the pool as well but take no place,
  have the same turns in `HttpWebSocketPollOperation::endTurn()`.
- **Heartbeat messages of event streams.** The callback that makes the message of a heartbeat
  (`AbstractSseConnection::setHeartbeatMessageCallback()`, and so an override of
  `ServerSentEventHandler::getHeartbeatMessage()`) is handler code and runs on the handler pool, too. With HTTP/2 and
  HTTP/3 it needs a free place of the connection (`take()`), and does not wait for one: a client can open more event
  streams than the limit, whose requests have ended. The controller gives each stream that it serves a
  `Priv::SseHeartbeatRunner`; the setter is final and the class not public, so a handler cannot choose another thread.
  One call runs at a time for a stream. If it has not ended after half of the interval (1 s at most), the timer or the
  poll operation sends the fixed message, and again for each heartbeat until it ends; a call that no thread has taken
  by then makes none (`Priv::SseHeartbeatCall`, which the task owns, as the stream can end first). A
  `ServerSentEventHandler` that does not override the method sets no callback, so its heartbeats need no thread. The
  callback is not checked as code that is given to a thread (`check_thread_callable()`): the server chooses the
  thread, and the callback runs with the restrictions of the Program that it comes from, as before.
- **One thread at a time.** A place that becomes free, a reset, a stop and a new persistent session can all come while
  a request is prepared for the wait (`HttpConnectionPlaces::setUp()`). The request is `busy` then: another thread only
  changes its state, and the thread that prepares it starts or ends it afterwards. Otherwise the handler could have
  registered its own listener for the stream already, which the late `watch()` would replace. All code that marks a
  request busy runs with the cancellation deferred until the request is set up. A later request can start while an
  earlier one that has got its place is still being prepared. The client can end the stream then, too: the start asks
  the session about the stream again. A stop does not wait for such a request: its client can see the end of the
  connection instead of the refusal.
- **Start.** `HttpRequestPlace::begin()` decides under `defer_thread_cancel()` whether the request is dispatched,
  ended or given to a session, so that a cancellation is not taken for the end of the stream. If the dispatch raises
  an exception, `abandon()` refuses the stream. The answer that `onHttpRequest()` or a preparation has returned
  (`handleHttp2MultiplexedResult()`, `handleHttp3MultiplexedResult()`) and the error answers of the dispatch methods
  and of the handler tasks are sent under `defer_thread_cancel()` as well, as are the steps between the return and the
  answer (`persistentRequestReturned()`, the resume of the connection's reads) and the release of the stream's record.
  So the client of a request that has its place gets this answer also if the thread is canceled; a body that a thread
  of its own produces is not ended by the cancellation either. Nothing in these steps waits for the client. The end of
  a stream that is reported there runs code of the target in this thread only if no thread can be started
  (`onPersistentRequestEnd()`), which must return promptly then. The client does not get the answer of a thread that
  is canceled before the request has its place, while the I/O controller's callback handles its arrival, or of a
  canceled thread on an HTTP/1.x connection, whose answer the thread sends itself: that connection is closed. A
  handler that raises an exception after it has begun the answer on the stream itself leaves the stream as it is: no
  error answer can follow, and the stream is not reset.
- **Bodies that a thread reads.** The I/O thread does not read a body whose class can block or runs Qore code: a
  `StreamResponseProducer` reads it on a thread of its own, and that thread gives the place back
  (`HttpRequestPlace::body_thread`) when the body has been read. Only the place waits for it. The record of the stream
  is released when the handler has returned, as for any other answer: this stops the client from sending the rest of a
  request body that nobody reads, and gives the credit of the HTTP/3 connection for it back. If it waited for the
  answer, a few slow answers could stop the uploads of the whole connection, and a stop would wait for a read whose
  client has left. The thread is not one of the handler pool: it does not count against `max_handler_threads`, and
  nothing ends a read that blocks. If no thread can be started, the stream is reset, and the place is given back as for
  any other answer. An answer with a `response_delay` has no place any more when it is sent; it is not counted if its
  body has a class whose `isIoThreadSafe()` is overridden to return True, but which the library reads on a thread all
  the same.
- **After the I/O controller has stopped.** A start that the I/O controller discards with its timers leaves the entry
  of the connection in the tables of the places and of the collected bodies. The key is never used again, so no limit
  is wrong; the entry goes with the HTTP controller. The tables cannot be cleared at the stop, as a thread that reads a
  body can still give its place back then.
- **Leaving.** The request has the listener of its stream while it waits (`HttpWaitingStream::watch()`); a request
  with a collected body leaves that to the body, which has the listener already (`HttpDeferredBody::setPlace()`).
  `leave()` and the start change the state under one lock, so a request either starts or leaves.
- **Starting.** The thread that gives a place back only submits a timer callback of the I/O controller, in the call
  context in which the waiting request arrived. The request therefore does not run with the sandbox or the thread data
  of the handler that returned. A session that runs in a sandbox can come to start a request too (a place becomes free
  while it goes through the waiting ones), but its thread cannot enter the context of the request. It then hands the
  request over to a task with a trusted build call (`startInTask()`): the task has no sandbox and enters the context of
  the request itself; nothing of the session is run or kept. A request that cannot be started is refused.
- **Persistent queues.** A request for a dedicated thread never waits: that thread can be waiting for it, and it has a
  place itself. The queue is checked at the arrival, again when the request is among the waiting ones, when a queue is
  registered (`sessionStarted()`) and at the start. A request that the session's filter declines keeps its position; an
  error in the filter counts as a refusal. The filter must return at once: a cancellation of the thread does not end
  it.
- **Flow control.** The data of a waiting HTTP/3 request gives its credit of the connection back on arrival
  (`QuicSession::creditWaitingStream()`), as HTTP/2 always does; the stream's own window still limits it. Otherwise the
  bodies that wait could stop the body that a running handler reads.
- **Stop.** A drain starts waiting requests until its deadline. After that, and in a stop without a drain, a request
  that waits is reset with `REFUSED_STREAM` or `H3_REQUEST_REJECTED`: it was not processed, and the client can send it
  again.

No code is called and no other lock is taken while the lock of the places is held.

## HTTP/3 streams

An HTTP/3 server gives the client the credit for a new request stream when the stream has closed *and* the dispatch of
its request has ended (`QuicSession::dispatched_requests_`, `cleanupStream()`). The credit can be given by another
thread than the I/O thread; it is given under the session's lock, and the I/O thread is woken, as the connection can be
silent. A stream that never gets a dispatch gives its credit back when it closes.

A request that is handed over as a whole (`quic_headers_only` off, or a stream that was reset before its header section
was complete) has no such record: its credit is given back at the close, and only the places limit its handlers.

nghttp2 has no equivalent for HTTP/2, where a reset stream stops counting at once; the places are the limit there.

## Records of ended streams

What a session or a poll operation remembers of a stream ends with the stream's dispatch, so a client that opens and
ends streams on one connection adds nothing:

- `peer_reset_streams` of a session keeps a reset by the client while the request's handler runs. The dispatch of every
  request ends with `cleanupQuicStream()` or `cleanupHttp2Stream()`, which removes it. An HTTP/3 stream can stay open
  after that, until the client acknowledges the server's own reset: the record is then removed when the stream closes,
  so there are at most as many as the client can have open streams.
- The poll operations record a reset only for a stream that has a listener. Everybody else asks the session, and a
  listener that is registered after the reset learns of it from the session, also if the stream has closed since.
- The close record of a WebSocket (`Http2WebSocketCloseRecords`, `ws_close_records_`) is removed when the stream has
  closed and its dispatch has returned; the stream context has a reference of its own by then.
- A tunnel (extended CONNECT) is served after its dispatch. HTTP/2 keeps a reset of it for the next send, which reports
  it, but only the last 100 of them (`Http2Session::MaxTunnelResets`): a send on an older one reports
  `HTTP2-STREAM-CLOSED` instead of `HTTP2-STREAM-RESET`. The record of an HTTP/2 tunnel stays also if its stream
  closed before its dispatch returned. HTTP/3 removes the record when the tunnel is released and its stream has closed.
- Code that takes requests from a persistent queue ends their streams itself, also of those that are left in the queue.

## Not done here

The limit is one for each connection. There is no fair share of `max_handler_threads` between connections.
