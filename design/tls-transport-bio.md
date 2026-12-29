# TLS transport BIO

A TLS connection of a `Socket` (`SSLSocketHelper`) reaches its socket through a filter BIO of its own, the "qore TLS
transport" BIO (`SSLSocketHelper::getTransportBioMethod()`), pushed over OpenSSL's socket BIO by
`SSLSocketHelper::setTransport()` in place of `SSL_set_fd()`.

## Why

A write that fails because the peer closed or reset the connection leaves the socket open, as a plain socket's does:
what the peer sent before - an early HTTP response, say - is still in the receive buffer and is read
([HTTP/1 buffered request duplex](http1-buffered-request-duplex.md)).  When the socket BIO reports such a write as a
failure, OpenSSL takes it for a fatal error of the connection (`tls_retry_write_records()` returns
`OSSL_RECORD_RETURN_FATAL`; `ossl_tls_handle_rlayer_return()` calls `ossl_statem_send_fatal(SSL_AD_NO_ALERT)`).
OpenSSL 3 still lets the connection be read then.  OpenSSL 4 checks the state of the connection at the start of every
read, peek and write (`ssl_reset_error_state()`) and refuses all of them after a fatal error: the read fails with
`SSL_ERROR_SSL` and an empty error queue (openssl/openssl#29991; qore#8477).

## What the BIO does

- A write of the socket that fails with `EPIPE`, `ECONNRESET` or `ECONNABORTED` (`qore_socket_errno_is_peer_close()`;
  Windows socket errors are mapped to these) is recorded in `SSLSocketHelper::transport_write_error` and reported to
  OpenSSL as a write to retry.  OpenSSL keeps the record for the retry and the connection stays readable, on every
  OpenSSL version.
- Every later write of data, or of an alert outside a handshake, that reaches the BIO fails at once with the
  recorded error and is never reported as one to retry, so that no writer can loop on `SSL_ERROR_WANT_WRITE`.
- Everything else that OpenSSL writes after the failure, which is a message of a later handshake such as a key update
  (`SSL_get_state()` is not `TLS_ST_OK`), is dropped and reported as written.  Nobody would receive it, and OpenSSL
  sends an outstanding handshake message before it reads anything, so an error would make what the peer sent before it
  closed the connection unreadable.  The BIO of a layered connection does the same for the handshake messages of its
  own connection once that one's first handshake completed.
- Every other error of the socket, and every read and control call, is passed through unchanged.
- The errors of the writes of the connection's first handshake (until `startConnect()` or `startAccept()` records
  that it completed: `handshake_done`) are passed through unchanged too: OpenSSL handles the peer's close there
  itself.  A TLS 1.3 server ignores `EPIPE` and `ECONNRESET` when
  it sends its session tickets at the end of the handshake (`statem_srvr.c`, `TLS_ST_SW_SESSION_TICKET`), so that it
  can still read what a client that closed at once sent; a write to retry would make the accept wait for the socket to
  be writable and then fail.  Any other first handshake fails anyway when its write fails.  A later handshake message
  is recorded as a write of data is.  OpenSSL sends the answer to a TLS 1.3 `KeyUpdate` with the next write: when it is
  the answer that fails, that write raises the error, the answer is dropped at the next read, and the read returns what
  the peer sent.  A TLS 1.2 renegotiation that the peer starts is answered inside a read: that read raises the recorded
  error, and the next one drops the message and goes on reading.
  The error does not say that the connection ended "during the TLS handshake": that is said of the first handshake only
  (`handshake_done`), as `SSL_is_init_finished()` is false again while OpenSSL answers one of these requests.
- Only a flush can set the retry flags of a control call; every other control call leaves the flags of the last read
  or write, which `SSL_get_error()` reads, as they are.

The callers of OpenSSL that would wait for the socket to be writable after `SSL_ERROR_WANT_WRITE` check
`recordedWriteError()` first and raise the write error with `raiseWriteFailure()` (`SOCKET-SSL-ERROR`, the error number
as its argument):

- `doNonBlockingIo()`, before the ciphertext of a write is staged; a later write fails there without calling OpenSSL,
  which still waits for the failed write to be retried with the same data; the socket stays open
- `drainStaged()`, for staged ciphertext; the socket stays open
- `startShutdown()` and `shutdown()`, before they check for incomplete I/O, which the failed write can leave; no
  `close_notify` alert can be sent, and `sendCloseNotify()` sends none after a failed write (`write_failed` or a
  recorded error)
- `startConnect()` and `startAccept()`, for a connection layered over another TLS connection whose write failed: the
  handshake cannot complete, and the socket is closed

A read that finds the failure itself - it sends staged ciphertext first, say - raises the recorded error with the socket
left open, as the data of an earlier write was lost; the next read returns what the peer sent.

## BIO chains

- TCP TLS connection: `SSL` (read and write) -> transport BIO -> socket BIO (`BIO_NOCLOSE`; the socket closes the
  descriptor).  `SSL_free()` frees the chain.
- While ciphertext is staged ([duplex TLS polling](tls-duplex-polling.md)): the write side is a BIO pair whose network
  half `drainStaged()` writes to the transport BIO; the read side stays on the transport BIO.
- A connection layered over another TLS connection (TLS through a TLS proxy) uses the "qore layered TLS" BIO, which
  calls the outer connection; a failed write of the outer connection's transport is reported through the outer
  connection's transport BIO and checked on the connection that owns the socket (`wireTls()`).  After such a failure
  this BIO drops the messages of a later handshake of its own connection too.
- QUIC and HTTP/3 (`QuicSession`) use `ngtcp2_crypto_ossl` without a BIO and are not affected.  Qore has no DTLS.
- Kernel TLS: Qore does not set `SSL_OP_ENABLE_KTLS`, but an OpenSSL configuration (`Options = KTLS`) can.  OpenSSL
  starts and queries kernel TLS only with control calls on the record layer's BIO (`BIO_set_ktls()`,
  `BIO_get_ktls_send()`, `BIO_get_ktls_recv()`, `BIO_set_ktls_ctrl_msg()`), which the transport BIO passes to the
  socket BIO, and it reads and writes through the transport BIO to the socket BIO, which uses the kernel's TLS
  then; so kernel TLS keeps working, and a failed write is recorded the same way.

The debug hook `dbg_force_tls_transport_write_error()` makes the next write of the transport fail with a given error
without writing, in a handshake, a write or a shutdown; `dbg_force_tls_ticket_write_error()` makes the write of a TLS
1.3 server's session tickets fail.
