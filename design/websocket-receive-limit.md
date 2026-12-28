# WebSocket receive limit of a server connection

A WebSocket server connection takes its client's data only as fast as its code takes the messages.  What the server
holds for one connection while the code is busy is bounded on every protocol; the client's further sending, and the
PING and close frames behind its data, wait until messages are taken.

## HTTP/1.1

`HttpWebSocketPollOperationBase` stops decoding and reading when 256 KiB of received data waits for the connection's
code, and goes on when less than half of it waits; each waiting frame counts with its data and 1280 bytes, so that
empty messages are bounded too (its hash, with its keys and values, and its queue entry take about 1040 bytes in a debug build;
`dbg_ws_message_cost()` measures it, and a test checks that the cost covers it).  See `design/tls-duplex-polling.md` for the
stop and wake protocol and the TLS details.

## HTTP/2 and HTTP/3

The server's frame state (`WebSocketStreamFrameState`) of a stream has a consume hook
(`HttpStreamConsumeHook<Session, StreamId>`), as a client's streaming response has since issue #5820:

- The stream credit of the data is deferred when it arrives (`deferred_stream_credit[_]` of the session) and granted
  when the code takes the message made from it (the queue's `QueueItemConsumeHook` reports the item's data to the
  stream's hook).  A message is recorded with the data up to its end only: the frames after it that wait in the
  decoder are recorded with the messages made from them, so that their credit is not granted while they still wait.
  A control frame between the fragments of a message is recorded with its own bytes only; the fragments' stay with
  the message in progress.  Data that makes no message (data after a close) is credited at once.
- The connection credit is granted when the data arrives, as before: the streams of a connection do not stall each
  other.
- Data that arrives before the frame state is registered (while the request waits for a handler thread, for
  example) is buffered with its stream credit deferred, so the stream window bounds it.  HTTP/3: the registration
  feeds it through the hook (or a raw `Queue` registration takes it as withheld credit, and a read of the tunnel
  without a registration, `Socket::readQuicConnectStreamData()`, grants it).  HTTP/2: the deferral starts with the
  request of a WebSocket stream (its `:protocol` header); the registration feeds the buffered data through the hook,
  after the part that was credited when it arrived, if any (`Http2Session::setStreamCreditByHook()` returns its
  size).
- A message larger than the window would never complete, so the data of a message in progress is credited in advance
  (`progress()`), and the advance is taken back from the data consumed later.  The advances of all streams of a
  connection are bounded by its `HttpStreamAdvanceBudget`: twice the largest message limit that its streams have had
  (`noteLimit()`; it never shrinks), so at least twice the default 16 MiB, the limit of a stream before its handler sets
  its own.  The budget bounds the sum of the advances: a smaller limit that a handler sets still holds for each of
  its messages, as the frame state refuses a larger one, so each stream advances no more than its own limit.  The
  oldest
  message in progress of the connection always advances, up to its message limit (the frame state refuses a larger
  one), also above the budget, so it can always complete; the others wait.  When the oldest completes, or its stream
  ends (`QoreConsumeHook::endStream()`, from the frame state's destructor), the next oldest takes its place and the
  waiting messages ask again (`retryAdvance()`).  The budget allocates nothing after a stream's hook was made: it is
  called from code that must not throw (the hook's `consumed()`, `closeItem()`, `endStream()` and destructor), so
  `addClient()` reserves room for each stream's message in progress, and the waiting streams, counted, are asked again
  one at a time.
- The credit bounds bytes, not messages: a client could send its whole window as empty messages, each of which takes
  a queue entry and a value of about 1040 bytes.  The frame state therefore stops decoding while window/1280 messages
  wait in its queue (`setMessageBound()`, `WebSocketStreamFrameState::WaitingMessageCost`; 204 on HTTP/3 with its
  256 KiB stream window, 819 on HTTP/2 with 1 MiB), and goes on when fewer than half of them wait, so that the I/O
  thread is not woken for each message taken.  The undecoded data stays in the decoder, where the window bounds it,
  and its credit is not granted.  `Queue::armRoomBelow()` checks the count and asks for a room notice under the
  queue's lock, so a message taken meanwhile is not missed; the room listener wakes the I/O thread, which feeds the
  frame state again (HTTP/3: `resumeConnectStreamFrameStates()` in the server's poll cycle; HTTP/2:
  `drainStreamQueues()`).
- When the client ends the stream (END_STREAM, FIN) while decoding waits, the frame state stays registered: the
  frames that wait are decoded as the code takes messages, with the bound on their number, and the end follows the
  last of them (`pushCloseSentinel(true)`, `isEnded()`).  When the stream is reset, or its connection ends, the frames
  that wait are dropped, and their data counts as consumed.

So one connection holds at most streams × window + 2 × the message limit + one message of data (HTTP/2: 100 × 1 MiB
+ 48 MiB; HTTP/3: 100 × 256 KiB + 48 MiB), and streams × window/1280 waiting messages of about 1 KiB each, about as
much again.  The streams here are those whose handlers still run: the messages of a stream that the client resets
while its handler is busy stay in its queue until the handler takes them or returns, and the client can open new
streams meanwhile.  The limit on the handler threads of one connection (the listener option
`max_connection_handler_threads`, 128 by default) bounds those streams.

### Locks and wake-ups

A grant wakes the socket's I/O thread (`qore_http_stream_wake_socket()`), which takes the controller's locks; the
session never wakes with its own locks held.  `HttpStreamWakeDeferral` defers the wake-ups of grants made on a thread
that holds them; the wake-ups are made when the outermost deferral ends, after the locks.  A deferral of the HTTP/3
server's poll cycle names its socket: the I/O thread writes what that socket's sessions have to send at the end of
its cycle, so only that socket's wake-ups are dropped (a value released in the cycle can belong to a queue of
another connection, whose wake-up is made).  The QUIC callbacks that grant credit with the session's lock held (the
receive, end-of-stream and stream-close callbacks) defer as well; inside a poll cycle, the cycle's deferral is the
outer one, and if a callback's is the outermost, it cannot wake with the lock held and drops the wake-ups.
The budget's mutex is a leaf; it calls its clients (`retryAdvance()`) only after releasing it, and a hook calls the
budget only without its own mutex, except `request()`, which calls no client.  A frame state is released after
`connect_data_mutex_` (HTTP/3 `deregisterConnectStreamFrameState()`), as its hook's grants take `mtx_`, the lock
taken first.

### Heartbeat

While frames wait for the code, the client can send nothing on the stream, also no answer to a PING:
`AbstractStreamContext::hasUnreadFrames()` is true then, and the heartbeat of `WebSocketStreamProcessor` counts it as
activity, so a busy connection is closed neither for missed PINGs nor for its idle timeout.

### Open

A connection whose code never takes its messages (a deleted handler, or one that hangs) and that has no heartbeat keeps
its stream, and on HTTP/1.1 its descriptor, while the operation waits: this belongs to the handling of deleted
handlers, which is not part of the receive limit.
