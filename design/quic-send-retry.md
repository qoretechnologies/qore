# QUIC datagrams that a send does not send

ngtcp2 counts a QUIC packet as sent when it writes it (`ngtcp2_conn_writev_stream()` and friends), before Qore hands
the datagram to the socket. A datagram that the socket does not take is therefore lost to the connection, which
recovers it only with its loss recovery (PTO, with exponential backoff), and a later datagram that overtakes it makes
the connection declare it lost. Qore keeps every datagram that a send does not send, and sends it before any that are
written after it (qore#7414).

## The session keeps them

`QuicSession::sendPackets()` sends a batch written by `QuicSession::processTimerAndWrite()` and keeps the datagrams
not sent in the session (`unsent_`). The next `processTimerAndWrite()` puts them at the front of its batch, so
whichever poll operation writes next for the session sends them first, in order. Several poll operations write for one
server session (the listener's `SocketQuicServerPollOperation`, the response operations
`SocketQuicSendResponsePollOperation` and `SocketQuicSendStreamingResponsePollOperation`, and
`Socket::flushQuicPendingData()`); all of them run on the I/O thread of the listener's socket (the async I/O
controller routes every operation on a socket to one thread), so the datagrams of a session are sent in the order in
which they were written. The datagrams of each session are kept apart: the sessions of a listener share its socket, and
one session's failed send does not drop another's datagrams.

## How a send is retried

`sendQuicPacketsKeepingUnsent()` (include/qore/intern/QuicCommon.h) classifies the result of a send:

|!Result|!Meaning|!The operation waits for
|`Sent`|all datagrams were sent|nothing
|`WaitWritable`|the socket's buffer is full (`EAGAIN`/`EWOULDBLOCK`), or the system call took fewer datagrams; also another error after some datagrams were sent, which the next send reports|`POLLOUT`
|`Backoff`|the interface's output queue is full (`ENOBUFS`, which macOS returns for UDP)|the time of the backoff
|`Error`|another error on the first datagram|nothing: the datagrams are dropped; `QUIC-SEND-ERROR` is raised, but see below for a listener's sessions

No event reports that an interface queue drained, and a UDP socket stays writable meanwhile, so waiting for `POLLOUT`
after `ENOBUFS` would spin. The session's `QuicSendBackoff` delays the next send instead: 1 ms after the first failure
in a row, doubling with each further failure up to 128 ms, and reset by any send that does not fail with `ENOBUFS`.
Until the time comes, a send of the session sends nothing. `QuicSession::getSendRetryAt()` gives the time, and
`QuicSession::getExpiry()` is no later than it while datagrams are kept, so every operation's poll timeout wakes it
then. The response operations return `QUIC_SEND_BACKOFF` from their `sendPendingPackets()` and poll for input only;
`Socket::flushQuicPendingData()` waits for no event, only for the timeout.

## Errors of a listener's sessions

The sessions of an HTTP/3 listener share one socket and one `SocketQuicServerPollOperation`, so an error raised by the
operation ends the connections of every client. `processTimersAndSendAll()` therefore raises only an error of the socket
itself (`isQuicSocketError()`: `EBADF`, `ENOTSOCK`, `EOPNOTSUPP`, `EPIPE`):

- any other send error belongs to the address or to a shortage: the datagrams are lost as on the way, and loss recovery
  sends their data again. `QuicSession::noteSendError()` logs each cause at most once in an idle timeout, and ends the
  session when no datagram of it could be sent for its idle timeout, also if its client still sends
- an error of a session when it writes (`processTimerAndWrite()`) ends that session (`endFailedSession()`): its client
  gets a CONNECTION_CLOSE if the connection can still write one, and its waiting threads are woken
- a receive error that is not the socket's own (Linux reports there that an earlier datagram was refused, for example)
  is skipped; `MAX_RECV_ERRORS` of them in a row are taken for an error of the socket

An operation that ends with an error calls `abort()` before it reports the error, which releases its claim on the socket
and its sessions. `HttpAsyncSocketIoController::handleH3OperationError()` then submits a new operation for the listener:
at once after the first error of a series, and after a delay (`HttpAcceptErrorBackoff`, up to 5 s) after each further
one. The delay is a timer of the controller, one of the listener's accept timers, so the listener's stop cancels it. A
request that arrives ends a series, as does an operation that runs for the longest delay (a second timer). From the
second error of a series until its end, the server leaves HTTP/3 out of the `Alt-Svc` header of the TCP listener:
`setH3Available()` keeps the state in the listener's entry and tells `HttpAsyncTarget::onHttp3Available()` each change,
in order and without a lock held.

The submission of the listener's operation (`submitQuicAcceptOp()`) is serialized with the listener's stop and removal
like that of a TCP accept operation. A new operation is given the listener's certificate if that was replaced before
(`stageH3Certificate()`), also while no operation ran.

## Tests

- `ut_quic_send_keeping_unsent()` in lib/ql_debug.cpp (run by
  examples/test/qore/classes/AsyncIoController/asyncio_unit_tests.qtest): the classification, the datagrams kept and
  their order, and the backoff.
- examples/test/qlib/Http3/QuicSendRetry.qtest: `ENOBUFS` and `EAGAIN` injected into the client's sends, the
  server's sends of one and of two connections, and the sends of `Socket::flushQuicPendingData()`, with
  `dbg_quic_fail_sends()`; the requests complete, no `QUIC-SEND-ERROR` is raised, and the server's connections
  declare no packet lost (`dbg_quic_server_session_packets()`).
- examples/test/qlib/HttpServer/HttpServerH3ListenerErrors.qtest: errors of one client's address, of one session, of
  receive calls and of the socket, with `dbg_quic_fail_sends_to()`, `dbg_quic_fail_server()` and
  `dbg_quic_fail_sends()`; the other clients are served, and the listener goes on.

In a debug build, the send hook of `qore_quic_test_set_send_hook()` is called once for each datagram, on every
platform: on Linux, a failed datagram ends the `sendmmsg()` call before it, as a failure of that datagram would.
