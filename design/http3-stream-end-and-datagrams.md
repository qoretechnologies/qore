# The End of an HTTP/3 Server Stream and the Datagrams of a QUIC Connection

How `QuicSession` (`lib/QuicSession.cpp`) releases what is registered for a stream, and how it limits the received
datagrams that have not been read. The API is `Socket::registerQuicConnectStreamQueue()`,
`registerQuicConnectStreamFrameState()`, `registerQuicDatagramQueue()`, `readQuicDatagram()`, `cancelQuicStream()`,
`resetQuicStream()` and `cleanupQuicStream()`.

## The end of a tunnel on a server

ngtcp2 closes a cancelled stream only once the client has ended its side and acknowledged the reset, which a client
need not do. Nothing of a tunnel (an extended CONNECT stream) therefore waits for the close of the stream:

- `cancelStream()` and `resetStream()` end its consumers at once (`endServerTunnelLocked()`): each registered Queue and
  frame state gets the data that waits for room, then the end, and its registration is released.
- `cancelled_server_tunnels_` notes the stream until it has closed and its dispatch has returned (`cleanupStream()`). A
  consumer registered meanwhile gets the end at once, nothing more is sent after a cancel, and the client's answer to
  the cancel is not reported as a reset by the client. A send then reports the closed stream or, once the connection
  has closed, the closed connection.
- The record of a WebSocket stream's close frame (`ws_close_records_`) is released with the tunnel, unless a connection
  still uses it: it also keeps a closed session in the socket's map for that connection (`hasHandlerStreams()`). It then
  goes when the connection ends its stream (`noteHandlerDone()`) or, if it never does, with a later release
  (`releaseCloseRecordLocked()`).
- A consumer registered after the client has ended its side gets the data that arrived before, then the end.
- The HTTP/3 server's operation has the Queue of a tunnel registered until the dispatch has returned and the stream has
  closed. When the connection closes before that, the operation releases the Queues of the tunnels that have ended
  (`getEndedServerTunnels()`) without another end. The reverse order is not covered: when a handler cancels or resets a
  tunnel after the operation has ended its Queue for the close of the connection, the session, which does not know
  that, gives the Queue another end. A consumer therefore stops at the first one.

The close of the connection is not an end of its tunnels: a Queue or frame state gets nothing then. The HTTP server
ends its WebSocket connections itself when the listener's operation reports the close; other code that registers a
consumer on the `Socket` waits with a timeout.

A cancelled request that is not a tunnel is noted only for its datagrams (`cancelled_requests_`, see below); its
dispatch releases it when it returns.

## The end of a request body on a server

`QoreSocketObjectQuicStreamDataPollOperation::checkData()` decides what a reader of a request body gets: the data that
has arrived, or the end, for which `getStreamBodyIncompleteReason()` tells whether the body is complete. A body ends
with the client's FIN, and before it when the client resets the stream (`takeStreamData()`) or the connection closes,
which `checkData()` tests before it takes the data, so that all data is read first. ngtcp2 reports the close of a reset
stream only once the client has acknowledged the server's own reset, and never if the connection closes first, so a
reader is not left to wait for it (qore#9817):

- `streamResetCallback()` wakes the readers when the client's reset arrives.
- `SocketQuicServerPollOperation::reportSessionClose()` is the one place where the listener's operation ends what waits
  for a connection that it sees closed, whatever closed it: tunnels, datagrams, readers, InputStreams.  The pass that
  calls it runs after the packets of the poll cycle have been read; writing packets does not close a connection, and the
  idle timeout, which a write can find, wakes the readers itself (`markClosed()`).
- The operations that send a response read the packets of every connection of the listener in its place, so they end the
  reads of a connection that closed as well (`endDispatch()`).  `QuicSession::endReads()` wakes the readers once for
  each connection, whoever calls it first.

A connection closed by its idle timeout reads no more packets: ngtcp2 does not change its state then, and a late packet
could add data to a body that was reported as incomplete.  The exception's argument tells who ended the body, so that a
server answers 400 for a client that ended it, and 503 if it stops itself.  A drain (`drainSessions()`) closes a
connection without marking its bodies as ended by the server (as `abort()` of the listener's operation does before it
closes its connections, also after an error of its own), and needs no such mark: it closes only a connection that
has no stream left in `streams_`, and `getStreamBodyIncompleteReason()` names the connection only for a stream in it.

A socket that is closed while a thread reads from it aborts the read's operation before it can test the stream again.
The thread tests the stream itself then (`QoreSocketObjectQuicStreamDataPollOperation::takeOutput()`), so that a body
that was cut off does not end as a complete one.

A reader registers before it looks at the state for the last time, and the state changes before the wake-up, so no
wake-up is lost. The waiters are kept by the I/O identity hash of their socket and not by a reference: a session wakes
them with its lock held, where the last reference to a reader's object must not be released.

## Datagrams

Datagrams (RFC 9221, RFC 9297) have no flow control, so the receiver bounds what it keeps and drops the rest, as the
network may. All limits count the payload:

| what | limit |
|---|---|
| streams without a registered Queue, together | 4096 datagrams and 4 MiB |
| a registered Queue without a maximum size | fewer than 1024 values, whoever pushed them, and 1 MiB of datagrams |
| a registered Queue with a maximum size | its maximum size |
| all of a connection | 8 MiB |

The values were measured on a loaded machine. Each `readQuicDatagram()` is an operation of the I/O thread, which also
receives the packets, so one thread reads about 20,000 datagrams per second and falls behind a faster sender: then every
limit loses datagrams in the end. At 10,000 per second a reader was up to 1,900 behind; 1,024 lost some then and 4,096
none. The consumer of a Queue does not need the I/O thread and is about 10 times as fast, so it needs a smaller limit.

The limits are a member of the session (`datagram_limits_`), so that a test of a debug build reaches them with a few
datagrams (`dbg_quic_set_datagram_limits()`); nothing else changes them.

Datagrams that wait to be sent, because the congestion window is closed, are limited for each connection to 4096 and
4 MiB, here with the stream ID in front of the payload (`pending_datagrams_`). The sender gets an error above the limit
(`QUIC-DATAGRAM-BUFFER-FULL`) and not a silent drop, so that a loop that only sends learns of it; the call does not
wait, as a datagram that waits is late. On a closed connection the error is `QUIC-STREAM-CLOSED`, as for the data of a
stream, and `endDatagrams()` releases the ones that wait, as the session stays while a handler uses it.

A datagram is not fragmented, and `ngtcp2_conn_writev_datagram()` returns 0 without an error both for one that does not
fit into a packet and when nothing can be sent now (congestion, pacing, the amplification limit). The two are told apart
by the size, before the call:

- `submitDatagram()` refuses what no packet of the connection can take (`QUIC-DATAGRAM-SIZE-ERROR`,
  `getMaxDatagramSizeLocked()`): the limit comes from the largest packet that both sides allow, not from the present
  one. Path MTU discovery probes only some sizes and can end below it, so a datagram that is accepted may never be sent.
- `writePacketsLocked()` moves a datagram that does not fit on the present path (`datagramFitsPathLocked()`) from the
  start of the list to `large_datagrams_`, so that it does not stop the others. When the path has a larger packet size,
  the next write puts it back in front. At most 16 wait there, and the oldest is dropped for another one, as the path
  can also keep its size; they count for the limits above.
- What is left in `pending_datagrams_` fits, so a 0 means that it waits.

A Queue that is registered late takes the datagrams kept for its stream as far as it has room; the rest is dropped.

A datagram for a stream that the peer cannot have, or that has ended or been released, is dropped at once
(`canTakeDatagramLocked()`); one for a stream that the client may still open is kept, as it can overtake the first
packet of its stream. One message is logged for each connection.

On a client the last datagrams of a stream can arrive after the end of its response, and the application can start to
read later still. The end of a response therefore releases only the records of the stream (`releaseStreamRecords()`).
The datagrams are kept, and more are taken, until the application releases the stream (`releaseStream()`, called by the
destructor of the stream handle), and a registered Queue gets every datagram for a stream that has been opened. A
client's poll operation declares this with `setApplicationReleasesStreams()`; the session then has the streams that are
neither released nor cancelled in `application_streams_`. A cancel by the client refuses further datagrams but leaves
those that are there. It also releases the records of the stream (`releaseStreamRecords()`), as nothing sends on it any
more (qore#9829); the application releases the stream itself. A request that is dropped before its caller has its stream
ID is released by the connection (`HttpClientConnection::releaseDroppedRequestImpl()`).

What is left of the datagrams of a client's stream after each event:

| client | the response ends | cancel | the stream is dropped | the connection closes |
|---|---|---|---|---|
| `HttpClientIo` stream handle | everything; more are taken | what has arrived; no more is taken | nothing: the destructor calls `releaseStream()` | what has arrived, until the session is released |
| the operation without a handle | the same | the same | everything, until the caller calls `Http3ClientPollOperationBase::releaseStream()` | the same |
| `HTTPClient` | nothing: no datagram is taken, as no code can get its socket (`setApplicationReadsNoDatagrams()`) | nothing | nothing | nothing |
| a plain `Socket` | what has arrived; more are taken until the stream has closed and the response was taken, and always for a registered Queue | nothing | no such event: what was kept stays until it is read | what has arrived, until the session is released |

On a server, the datagrams of a request go when its dispatch returns or the server cancels it. A request that had arrived
whole before its dispatch has no record in the session any more, so its datagrams go already when its stream closes: when
the client has received the whole response, or has reset the stream.

A registered Queue keeps what it has in all cases; a cancel and the close of the connection end it, a release only
unregisters it. The datagrams that stay are bounded by the limits above. A stream that is not released also leaves its
entry in `application_streams_`, which has no limit of its own. Both go with the connection.

A stream handle has to know its stream to release it. A thread that is cancelled while it submits a request therefore
still waits for the stream ID (`Http3ClientPollOperation::submitQuicRequestWithStreamCredit()`), which is one step of the
I/O thread, and records it (`HttpClientStreamHandle::recordSubmittedStream()`). Known gaps, where the stream stays until
the connection closes, as a cancellation is not deferred for sandboxed code (`design/cooperative-cancellation.md`):

- a thread of a restricted caller is cancelled while it waits for the stream ID; right after that, the request is
  cancelled and released instead of recorded;
- a cancelled thread drops a handle whose class is of a sandboxed Program: its destructor does not run.

`DatagramQueue` holds the sizes of the datagrams that the session pushed to a Queue. A Queue is read in order, so what
has been read is found by comparing their number with the size of the Queue (`updateDatagramQueue()`), before each push
and, when the connection is at its limit, for all Queues. The entry is kept for each Queue, not for each stream, and
outlives the registration until the Queue has been read or deleted: otherwise a peer could fill a Queue again with each
new stream. It does not reference the Queue, so that an idle connection does not keep the datagrams alive;
`QuicDatagramQueueWatch`, a room listener of the Queue, tells when the Queue is deleted, before its memory is released.

A datagram Queue gets one end for each registration that is not unregistered or replaced, and the registration is
released with it:

| side | when |
|---|---|
| both | the session closes, or had closed before the registration |
| both | this side cancels the stream |
| server | the stream closes |
| server | a tunnel is reset |
| server | the dispatch of a request that is not a tunnel returns |

A Queue registered after one of these gets the end at once; on a client that uses only the socket, after its cancel only
until the stream has closed, as the note of the cancel goes then. A cancelled request that is not a tunnel is
noted for that in `cancelled_requests_` until its stream closes.

`readQuicDatagram()` returns nothing when no datagram is left and `datagramsEnded()` is true: no more are taken for a
stream that was opened. A read that waits has to run again when the datagrams of its stream end:

- the release and the cancel of a stream and its close wake the readers (`notifyDatagramData()`). A poll operation on the
  I/O thread that cancels its stream wakes nothing itself; a read that ran before the packet that closes the stream
  would otherwise wait for the peer's next packet;
- the reset of a tunnel (`resetStream()`) does not: its caller always wakes the socket's I/O thread, which then runs
  all operations of the socket, also if there was no memory for the STOP_SENDING.

`endDatagrams()` ends the registrations of a closed session and wakes the readers in `readQuicDatagram()`, which
return the datagrams that are kept before they report the close. `markClosed()` calls it, and so does the thread that
drives the connection when it sees a close by the peer or a failed connection (`reportCloseIfNew()`; on a client in
`SocketQuicClientPollOperation::continuePoll()`): such a session is not marked closed, as the data received before the
close stays readable.

A client gets no end when its stream ends, as the last datagrams can arrive after it. The application's release of the
stream unregisters the Queue without an end (`releaseStream()`): a stream handle unregisters its own Queue itself, but
another one can be registered. A Queue registered after the release or after a cancel gets what is kept and then the end.

## Locks

`mtx_`, then `connect_data_mutex_` or `datagram_mutex_` (never both), then the mutex of a `QuicDatagramQueueWatch`,
then the lock of a Queue. A Queue calls its listeners without its lock. `markClosed()` sets `closed_` before it takes
`datagram_mutex_`, a close by the peer is seen with `mtx_` held, and `registerDatagramQueue()` tests it after it has
released that mutex, so that exactly one of them ends a Queue that is registered while the session closes. A Queue is
released without `datagram_mutex_`.  `cancelStream()`, `resetStream()`, `cleanupStream()`, `releaseStream()` and
`registerDatagramQueue()` release it after `mtx_` too (`EndedDatagramQueue`).  This matters only for a Queue that still
has values: the application's delete empties a Queue, but one of a derived class whose constructor registered it and
then failed is deleted without its destructor.  The destructors of the objects in it then run where the session drops the
last reference.  Other locks are still held there in these cases:

- `mtx_`: at the close of a stream, an idle close, and a cancel made by the session itself for a response body that has
  ended or failed, as the callers of these hold it;
- the `op_lock` of the HTTP/3 server's operation and the lock of its socket: by the I/O thread of a server that reports
  the close of a session.

The operation of a client releases them without its locks when it sees the close.

The Queues of tunnels are released with both `mtx_` and `connect_data_mutex_` held, by the same functions
(`endConnectRegistrationsLocked()`).
