/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_socket_object_private.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
    THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QORESOCKETOBJECTPRIVATE_H
#define _QORE_INTERN_QORESOCKETOBJECTPRIVATE_H

#include <optional>
#include <qore/Qore.h>
#include <qore/QoreSocketObject.h>

#include <atomic>
#include <memory>
#include <utility>
#include "qore/intern/QC_Socket.h"

class SocketPollOperationBase;

// an in-memory set of trusted CA certificates (include/qore/intern/QC_SSLTrustStore.h)
class QoreSSLTrustStore;
struct QoreTlsExporterArgs;
class Http2SentResponses;
class Http2Session;

//! Returns the HTTP/2 session of the socket, or nullptr if it has none
DLLLOCAL std::shared_ptr<Http2Session> qore_socket_object_get_h2_session(const QoreSocketObject* s);

//! Has the I/O thread of the socket run the socket's operations in its next round; can be called in every thread
/** On an I/O thread the wake is only queued, also for a socket of another I/O thread: a call in the step of one
    operation can concern the socket of another one.
*/
DLLLOCAL void qore_socket_object_wake_async_controller(QoreSocketObject* s, ExceptionSink* xsink);

struct HttpClientProgress;

//! The library-internal operations of QoreSocketObject (qore#4380)
/** These functions were non-inline DLLLOCAL members of the public QoreSocketObject class: they are not part of the
    module API (they were never exported), so they live here, in the implementation of the library.  Construct the
    object from the socket object and call the operation:

    @code
    qore_socket_object_private(sock).isHttp2(xsink);
    @endcode

    The object holds only the pointer to the socket object and a reference to its private data, and it is a friend of
    QoreSocketObject.
*/
class qore_socket_object_private {
public:
    //! the socket object
    QoreSocketObject* so;
    //! its private data
    my_socket_priv*& priv;

    DLLLOCAL explicit qore_socket_object_private(QoreSocketObject* n_so) : so(n_so), priv(n_so->priv) {
    }

    //! for a holder of the socket object (ReferenceHolder, SimpleRefHolder, ...)
    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_socket_object_private(H& holder) : qore_socket_object_private(holder.operator->()) {
    }

    //! for the operations that are const members of the socket object
    DLLLOCAL explicit qore_socket_object_private(const QoreSocketObject* n_so)
            : so(const_cast<QoreSocketObject*>(n_so)), priv(const_cast<QoreSocketObject*>(n_so)->priv) {
    }

    //! Records after a read pass of a server's operation that the socket had no more data; see HttpClientIdleCheck
    DLLLOCAL void finishIdleReadPass(const QoreHashNode* poll_info) {
        priv->idle_check.finishReadPass(*so, poll_info);
    }

    //! Creates a socket object that owns an open connected descriptor (Socket::socketpair(), qore#9151)
    /** The descriptor is always owned by the library from the call on: it is closed with the socket object, and
        closed here if the object cannot be created (out of memory, in which case the exception is thrown), so that
        the caller never closes it
    */
    DLLLOCAL static QoreSocketObject* createConnected(int fd, int family, int type, int protocol);

    //! Returns the bytes of the socket's send buffer that the peer has not acknowledged, or 0 if unknown
    DLLLOCAL int64 getUnacknowledgedSendBytes() const;

    //! Shuts down the sending side of the connection only (a half-close); see Socket::shutdownWrite()
    /** @return 0 for success, -1 for error (exception raised)
    */
    DLLLOCAL int shutdownWrite(ExceptionSink* xsink);

    DLLLOCAL QoreStringNode* getSSLCipherNameString(ExceptionSink* xsink);

    DLLLOCAL QoreStringNode* getSSLCipherVersionString(ExceptionSink* xsink);

    DLLLOCAL bool isSecure(ExceptionSink* xsink);

    DLLLOCAL bool isSecureForAsyncPoll() const;

    //! Internal async-poll helper for idle-data probes already running on the I/O thread.
    /** This is the nonblocking implementation used by async poll operations.
        This method acquires the socket lock before probing.
        Public synchronous callers must use @ref checkIdleData(), which delegates
        through the async I/O controller.

        @since %Qore 3.0
    */
    DLLLOCAL int checkIdleDataForAsyncPoll(ExceptionSink* xsink, bool buffered_is_data = false);

    //! Internal async-poll helper for idle-data probes when the socket lock is already held.
    /** This is the lock-held variant of @ref checkIdleDataForAsyncPoll().

        @param xsink exception sink; set on SSL error
        @param buffered_is_data if true, bytes that the socket has already read from the descriptor count as data
        (a server whose client sent its next request before the response to the previous one, pipelining, or an HTTP
        client that has bytes after the end of a response, which keep the connection from being reused)

        @return > 0  application-layer data is available
        @return   0  no application data; any TLS post-handshake record was drained
        @return  -1  connection closed or error (socket already closed or xsink set)

        @since %Qore 3.0
    */
    DLLLOCAL int checkIdleDataForAsyncPollLocked(ExceptionSink* xsink, bool buffered_is_data = false);

    //! Returns the number of bytes that the socket has read from its descriptor and not yet returned to a reader
    /** Such bytes are returned before any other by the next read, also after a TLS connection is started on the
        socket, which never reads them: an HTTP client checks that none follow a proxy's response to \c CONNECT
        before it starts the TLS connection to the target server through the tunnel (qore#7486).  Acquires the
        socket lock.

        @since %Qore 3.0
    */
    DLLLOCAL size_t getBufferedReadBytes() const;

    //! Error-reporting variant of @ref setNoDelay() for poll operation code.
    /** @ref setNoDelay() is already safe on async I/O execution paths -- libqore selects the
        inline (non-controller) route for socket config actions itself -- so this helper differs
        only in error reporting: it raises failures on @a xsink instead of flattening them to -1.

        @param nodelay the TCP_NODELAY value to set
        @param xsink exception sink
        @return 0 on success, -1 on error

        @since %Qore 3.0
    */
    DLLLOCAL int setNoDelayForAsyncPoll(int nodelay, ExceptionSink* xsink);

    //! Error-reporting variant of @ref setUserTimeout() for poll operation code.
    /** @ref setUserTimeout() is already safe on async I/O execution paths -- libqore selects the
        inline (non-controller) route for socket config actions itself -- so this helper differs
        only in error reporting: it raises failures on @a xsink instead of flattening them to -1.

        @param ms the TCP_USER_TIMEOUT value in milliseconds
        @param xsink exception sink
        @return 0 on success, -1 on error

        @since %Qore 3.0
    */
    DLLLOCAL int setUserTimeoutForAsyncPoll(int ms, ExceptionSink* xsink);

    DLLLOCAL void setAlpnProtocolsForAsyncPoll(const QoreListNode* protocols, ExceptionSink* xsink);

    //! Sets the CA locations from the async I/O thread; see setSslCaLocations()
    DLLLOCAL void setSslCaLocationsForAsyncPoll(const char* ca_file, const char* ca_path, ExceptionSink* xsink);

    //! Sets or clears the in-memory trust store that peer certificates are verified against (qoretechnologies/qore#7248)
    /** On the async I/O thread it is set directly, otherwise with a TLS state poll operation, as
        QoreSocketObject::setSslCaLocations() sets the CA locations
    */
    DLLLOCAL void setSslTrustStore(QoreSSLTrustStore* ts, ExceptionSink* xsink);

    //! Sets the trust store of CA locations read under a sandbox policy, or clears it with nullptr (qore#7518)
    /** On the async I/O thread it is set directly, otherwise with a TLS state poll operation
    */
    DLLLOCAL void setSslCaTrustStore(QoreSSLTrustStore* ts, const char* ca_file, const char* ca_path,
            ExceptionSink* xsink);

    //! Sets the in-memory trust store from the async I/O thread; see setSslTrustStore()
    DLLLOCAL void setSslTrustStoreForAsyncPoll(QoreSSLTrustStore* ts, ExceptionSink* xsink);

    //! Sets or clears (with an empty string) the certificate pinned for the TLS client connections (qore#8723)
    /** @param der the DER bytes of the certificate

        On the async I/O thread it is set directly, otherwise with a TLS state poll operation
    */
    DLLLOCAL void setSslPinnedCert(std::string der, ExceptionSink* xsink);

    //! Sets or clears the pinned certificate from the async I/O thread or on a socket not yet in use (qore#8723)
    DLLLOCAL void setSslPinnedCertForAsyncPoll(std::string der, ExceptionSink* xsink);

    //! Returns the DER bytes of the certificate pinned for the TLS client connections, or nullptr (qore#8723)
    DLLLOCAL BinaryNode* getSslPinnedCertDer(ExceptionSink* xsink) const;

    DLLLOCAL QoreStringNode* getAlpnProtocol(ExceptionSink* xsink) const;

    DLLLOCAL QoreStringNode* getAlpnProtocolForAsyncPoll() const;

    //! Returns true if ALPN protocols are set on the socket
    DLLLOCAL bool hasAlpnProtocolsForAsyncPoll() const;

    //! The result of checkServerKeyPairForAsyncPoll()
    enum class ServerKeyPair {
        Usable,     //!< there are a certificate and a private key that belong together
        Missing,    //!< there is no certificate or no private key
        Mismatch,   //!< the private key is not that of the certificate
    };

    //! Checks the certificate and the private key of a server's TLS handshake
    /** @param c the certificate; if nullptr, that of the socket is checked
        @param p the private key; if nullptr, that of the socket is checked
    */
    DLLLOCAL ServerKeyPair checkServerKeyPairForAsyncPoll(const QoreSSLCertificate* c,
        const QoreSSLPrivateKey* p) const;

    DLLLOCAL bool isHttp2(ExceptionSink* xsink) const;

    //! Internal HTTP/2 client helper: enqueue request without waking the controller.
    /** The caller must wake the owning poll operation after registering the
        stream action that will receive the response.

        See Http2Session::submitRequest() for \a streaming, \a whole_response and \a http_progress.

        @since %Qore 3.0
    */
    DLLLOCAL int32_t submitHttp2RequestNoWake(const QoreHashNode* headers, const void* body,
        size_t body_len, ExceptionSink* xsink, bool streaming, bool whole_response,
        std::shared_ptr<HttpClientProgress> http_progress);

    //! Mark an HTTP/2 stream for incremental response body delivery
    /** Internal direct variant for callers that already serialized request submission on the
        async I/O thread; mutates only lock-protected Http2Session bookkeeping (no nghttp2 calls),
        so it is safe to call from any thread.
    */
    DLLLOCAL void setHttp2StreamStreamingDirect(int32_t stream_id);

    //! Records the response headers of the HTTP/2 client session for event reporting
    /** @see Http2Session::setRecordResponseHeaderEvents()

        @since %Qore 3.0
    */
    DLLLOCAL void setHttp2RecordResponseHeaderEvents(bool v);

    //! Enables socket-flushed client request send progress tracking on the HTTP/2 session
    DLLLOCAL void setHttp2TrackClientSendProgress(bool v);

    //! Reads socket-flushed client request send progress (and optional received bytes) for an HTTP/2 stream
    DLLLOCAL bool getHttp2ClientStreamSendProgress(int32_t stream_id, bool& headers_sent,
        int64_t& body_bytes_sent, bool& end_stream_sent, int64_t& end_stream_us, bool erase = false,
        int64_t* rx_bytes = nullptr);

    //! Records the response headers of the HTTP/3 client session for event reporting
    /** @see QuicSession::setRecordResponseHeaderEvents()

        @since %Qore 3.0
    */
    DLLLOCAL void setQuicRecordResponseHeaderEvents(bool v);

    //! Enables saving client stream send progress snapshots on the HTTP/3 session
    DLLLOCAL void setQuicTrackClientSendProgress(bool v);

    //! Sends the application's WebSocket close frame on an HTTP/2 stream, unless one was sent on it before
    /** See Http2Session::sendStreamCloseFrame(); otherwise as sendHttp2StreamData()

        @return 0 if the frame was sent, 1 if a close frame was sent on the stream before (only the end of the
        stream is sent, if requested), -1 on error (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int sendHttp2StreamWebSocketClose(int32_t stream_id, const BinaryNode* data, bool end_stream,
            ExceptionSink* xsink);

    //! Internal async-poll helper for HTTP/2 stream DATA reads.
    /** Public synchronous callers must use @ref readHttp2StreamData(), which
        delegates through the async I/O controller. Poll operations use this
        helper so I/O-thread stream dispatch can drain the already-owned HTTP/2
        session buffer directly.

        @since %Qore 3.0
    */
    DLLLOCAL BinaryNode* readHttp2StreamDataForAsyncPoll(int32_t stream_id, size_t max_bytes,
            ExceptionSink* xsink);

    //! Internal async-poll helper for HTTP/2 pending data flushes.
    /** Public synchronous callers must use @ref flushHttp2PendingData(), which
        delegates through the async I/O controller.  Poll operations use this
        helper so I/O-thread execution can flush the session directly.

        @param xsink exception sink
        @return 0 on success, @ref SOCK_POLLIN or @ref SOCK_POLLOUT if another
        readiness event is needed, -1 on error

        @since %Qore 3.0
    */
    DLLLOCAL int flushHttp2PendingDataForAsyncPoll(ExceptionSink* xsink);

    //! Has the I/O thread of the socket make one step of a native poll operation, and waits for it
    /** The continuePoll() of an operation whose steps use the session of the socket calls this first on every thread
        that is not an I/O thread.  Such a step needs the I/O thread, which takes the operation's locks for its own
        steps, for the renewal of the timeout and for an abort: a caller that waited for the I/O thread within its own
        step, with these locks held, could wait for a thread that waits for it.

        The caller must hold no lock that a step or the abort() of the operation takes.  On a worker that continues a
        poll operation, which must not wait for the I/O thread, the step is refused before anything is changed.

        @param polled_op the operation; its continuePoll() is called once on the I/O thread
        @param closed returns true if the operation has ended; called on the current thread if the step was not made
        @param cname the class name for exceptions
        @param xsink for the exceptions of the step, which are raised as if the current thread had made it, or
        SOCKET-SYNC-ON-IO-THREAD-ERROR (refused), SOCKET-CLOSED (canceled before it was made), or the exception of a
        cancellation of the current thread

        @return the poll information of the step; nullptr if it has none, or if the operation ended before the step
    */
    DLLLOCAL QoreHashNode* continuePollOnIoThread(SocketPollOperationBase* polled_op,
            bool (*closed)(const SocketPollOperationBase* polled_op), const char* cname, ExceptionSink* xsink);
    //! Writes pending HTTP/2 session output once without blocking on any thread (qore#9816)
    DLLLOCAL int flushHttp2PendingDataOnClose(ExceptionSink* xsink);
    //! Submits a lightweight flush operation on the current I/O thread when HTTP/2 output remains after a step
    //! completes a request (qore#9967)
    DLLLOCAL void submitHttp2SessionFlushOnIoThread(int initial_events,
            std::shared_ptr<std::atomic<bool>> cancelled);

    //! Internal async-poll helper for HTTP/2 stream DATA enqueue.
    /** Public synchronous callers must use @ref sendHttp2StreamData(), which
        delegates through the async I/O controller.  Poll operations use this
        helper so protocol callbacks can enqueue DATA directly on the locked HTTP/2 session, also when an
        application thread installs a WebSocket decoder and feeds buffered frames. It never waits for an I/O
        command; off the I/O thread it wakes the controller to flush the queued bytes.

        @param stream_id the HTTP/2 stream ID
        @param data bytes to enqueue, or nullptr for no body data
        @param end_stream whether this ends the stream
        @param xsink receives session, flow-control or controller errors
        @return 0 on success, -1 on error

        @since %Qore 3.0
    */
    DLLLOCAL int sendHttp2StreamDataForAsyncPoll(int32_t stream_id, const BinaryNode* data,
            bool end_stream, ExceptionSink* xsink);

    //! Sends a WebSocket control frame (a pong or a close echo) of a stream's frame state on an HTTP/2 stream
    /** A close frame and a pong are not refused for a full send buffer; see Http2Session::sendStreamControlFrame()
        (issue #5900).  Safe on the I/O thread, as sendHttp2StreamDataForAsyncPoll().

        @return 0 if the frame was buffered or kept, 1 if the frame was refused for a full buffer (a frame that is
        not a pong or a close, or a stream's second close frame), -1 on error (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int sendHttp2StreamControlFrameForAsyncPoll(int32_t stream_id, const BinaryNode* data,
            ExceptionSink* xsink);

    //! Internal variant of resetHttp2StreamAsync() with an explicit HTTP/2 error code
    DLLLOCAL int resetHttp2StreamAsync(int32_t stream_id, uint32_t error_code, ExceptionSink* xsink);

    //! Internal async-poll helper for HTTP/2 stream closed checks.
    DLLLOCAL bool isHttp2StreamClosedForAsyncPoll(int32_t stream_id) const;

    //! Returns true if the client has ended the HTTP/2 stream, or if there is no such stream; called on any thread
    /** Reads the state of the session under its lock, which is never held during I/O: no operation is run for it
    */
    DLLLOCAL bool isHttp2StreamBodyReceived(int32_t stream_id) const;

    //! Internal async-poll helper for HTTP/2 remote stream closed checks.
    DLLLOCAL bool isHttp2StreamRemoteClosedForAsyncPoll(int32_t stream_id) const;

    //! How an HTTP/2 stream stands for the drain of its stream queue (see getHttp2StreamEndForAsyncPoll())
    enum class Http2StreamEnd {
        //! the stream is open
        Open,
        //! the peer ended the stream (END_STREAM), or the stream was closed (reset, GOAWAY, or its record released)
        Ended,
        //! the socket has no HTTP/2 session: its connection was closed (aborted or failed); how the stream would have
        //! ended is not known
        ConnectionClosed,
    };

    //! Async-poll helper: how an HTTP/2 stream stands, from one look at the socket's HTTP/2 session
    /** The session is taken once, so a connection closed meanwhile on another thread (an abort) is reported either
        as ConnectionClosed or with the state of the stream in the session taken; a stream is never reported as
        ended because the session was gone when it was looked at (issue #7699).

        Off the async I/O thread, the state of the stream is read as with isHttp2StreamRemoteClosedForAsyncPoll() and
        isHttp2StreamClosedForAsyncPoll(), which do not tell a closed connection from an ended stream.
    */
    DLLLOCAL Http2StreamEnd getHttp2StreamEndForAsyncPoll(int32_t stream_id) const;

    //! Internal async-poll helper: True if the request body of an HTTP/2 server stream exceeded the maximum size
    DLLLOCAL bool isHttp2StreamBodyTooLargeForAsyncPoll(int32_t stream_id) const;

    //! Internal async-poll helper: True if the peer ended an HTTP/2 stream with END_STREAM
    DLLLOCAL bool isHttp2StreamEndStreamReceivedForAsyncPoll(int32_t stream_id) const;

    //! True if this endpoint has not ended its side of an HTTP/2 stream (see Http2Session::isStreamLocalOpen())
    DLLLOCAL bool isHttp2StreamLocalOpen(int32_t stream_id) const;

    //! Returns true if the HTTP/2 stream is known and was reset (issue #5859)
    DLLLOCAL bool isHttp2StreamResetForAsyncPoll(int32_t stream_id) const;

    //! Sets the host name of the next TLS connection made on the socket (async-poll helper)
    /** The name is sent with SNI and the server certificate is verified against it; by default it is the host
        that the socket connected to.  A TLS connection to a server through a proxy tunnel is made for the server,
        not for the proxy that the socket connected to.

        @since %Qore 3.0
    */
    DLLLOCAL void setSslTargetHostForAsyncPoll(const char* host);

    //! Returns where the socket's current connection leads, or a null pointer if no asynchronous connect recorded it
    /** Can be called from any thread; see QoreConnectionDestinations

        @since %Qore 3.0
    */
    DLLLOCAL std::shared_ptr<const QoreConnectionDestinations> getConnectedDestinations() const;

    //! Returns the trailers received for an HTTP/2 stream, or nullptr if none were received
    /** Can be called from any thread

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* getHttp2StreamTrailers(int32_t stream_id) const;

    //! Drains stream IDs reset by the peer since the last call (I/O thread only)
    /** Used by the HTTP/2 server poll operation to surface peer RST_STREAMs for
        persistent-session teardown.  Returns an empty vector if there is no
        HTTP/2 session.
    */
    DLLLOCAL std::vector<int32_t> takeHttp2PeerResetReportsForAsyncPoll();

    //! Releases the records that the HTTP/2 session of the socket keeps for a stream that the caller is done with
    /** See Http2Session::releaseStream(); a no-op if the socket has no HTTP/2 session.  Not for an I/O thread that
        holds the lock of the socket.
    */
    DLLLOCAL void releaseHttp2Stream(int32_t stream_id);

    //! Returns a description of the state of a stream of the HTTP/2 session of the socket (qore#7826)
    /** See Http2Session::describeStream(), followed by the state of the connection's transport (see
        qore_socket_private::describeTransport()); empty if the socket has no HTTP/2 session.  Not for an I/O thread
        that holds the lock of the socket.
    */
    DLLLOCAL std::string describeHttp2Stream(int32_t stream_id);

    //! Marks an HTTP/2 server stream whose request body is delivered to a Queue that the handler registers
    /** See Http2Session::setStreamBodyConsumer(); a no-op if the socket has no HTTP/2 session.  Not for an I/O thread
        that holds the lock of the socket.
    */
    DLLLOCAL void setHttp2StreamBodyConsumer(int32_t stream_id);

    //! Releases the body consumer of an HTTP/2 server stream once its Queue has received the end of the body
    /** See Http2Session::releaseStreamBodyConsumer(); a no-op if the socket has no HTTP/2 session.  Not for an I/O
        thread that holds the lock of the socket.
    */
    DLLLOCAL void releaseHttp2StreamBodyConsumer(int32_t stream_id);

    //! Tells the HTTP/2 session that the consumer of a CONNECT tunnel has been ended (qore#7770)
    DLLLOCAL void releaseHttp2TunnelConsumer(int32_t stream_id);

    //! Releases the records that a QUIC session of the socket keeps for a stream that the caller is done with
    /** A no-op if the socket has no such session.  Not for an I/O thread that holds the lock of the socket.

        @param session_id the QUIC session ID
        @param stream_id the stream ID
        @param application true if the application is done with the stream (QuicSession::releaseStream()); false if
        only its response has ended (QuicSession::releaseStreamRecords())
    */
    DLLLOCAL void releaseQuicStream(int64_t session_id, int64_t stream_id, bool application);

    //! True if the QUIC session still has the bidirectional stream open (see QuicSession::isBidiStreamOpen())
    DLLLOCAL bool isQuicBidiStreamOpen(int64_t session_id, int64_t stream_id) const;

    //! Watches the response on an HTTP/2 server stream so that the result of its transmission is reported
    /** Must be called before the response is submitted; see Http2Session::watchResponseSend().  The result is
        taken with takeHttp2ResponseSendResultsForAsyncPoll().

        @return 0 on success, -1 if an exception was raised
    */
    DLLLOCAL int watchHttp2ResponseSend(int32_t stream_id, ExceptionSink* xsink);

    //! Sends a GOAWAY on the socket's server HTTP/2 session before the server closes the connection (qore#5899)
    /** Does nothing if the socket has no server HTTP/2 session, or if a GOAWAY was sent already; the frame is written
        without blocking on the I/O thread of the socket, and a caller on another thread waits for that; a caller on
        an I/O thread or in a continuePoll worker only submits the frame, which the connection's poll operation writes

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int sendHttp2ShutdownGoaway(ExceptionSink* xsink);

    //! Starts a graceful drain of the socket's server HTTP/2 session (qore#5899)
    /** Submits a GOAWAY like sendHttp2ShutdownGoaway(); the streams open then are served to their end, and the
        connection's poll operation closes the connection when none is left.  Does nothing if the socket has no
        server HTTP/2 session.  Run on the I/O thread of the socket like sendHttp2ShutdownGoaway()

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int startHttp2Drain(ExceptionSink* xsink);

    //! Returns true if a drain of the socket's HTTP/2 session was started and it has no open stream and nothing to write
    DLLLOCAL bool isHttp2DrainComplete() const;

    //! Returns true if the HTTP/2 session wants to neither read nor write and has nothing left to send (qore#7770)
    DLLLOCAL bool isHttp2SessionDone() const;

    //! Returns the error code of the GOAWAY frame of a connection error that the HTTP/2 session sent, or -1
    DLLLOCAL int64_t getHttp2GoawayErrorSent() const;

    //! Returns true if the server drains the socket's connection (see Socket::drainHttpConnection())
    DLLLOCAL bool isHttpDraining() const;

    //! Drains the transmission results of HTTP/2 responses watched with watchHttp2ResponseSend() (I/O thread only)
    /** @return (stream ID, sent) pairs; empty if there is no HTTP/2 session
    */
    DLLLOCAL std::vector<std::pair<int32_t, bool>> takeHttp2ResponseSendResultsForAsyncPoll();

    //! Returns the record of the watched HTTP/2 responses that have been sent, or nullptr without an HTTP/2 session
    DLLLOCAL std::shared_ptr<Http2SentResponses> getHttp2SentResponses();

    //! Watches the response on an HTTP/3 server stream so that the result of its transmission is reported
    /** Must be called before the response is submitted; see QuicSession::watchResponseSend().

        @return 0 on success, -1 if an exception was raised (for example when the QUIC session is gone)
    */
    DLLLOCAL int watchQuicResponseSend(int64_t session_id, int64_t stream_id, ExceptionSink* xsink);

    //! Configures the receive limit of the WebSocket on this QUIC stream before CONNECT is accepted.
    DLLLOCAL void setQuicWebSocketMessageLimit(int64_t session_id, int64_t stream_id, size_t size);

    //! Returns QuicSession::getHeldStreamCount(), or 0 if the session is gone
    DLLLOCAL int64_t getQuicHeldStreamCount(int64_t session_id) const;

    //! Calls QuicSession::creditWaitingStream() and wakes the I/O thread, which sends the credit
    DLLLOCAL void creditQuicWaitingStream(int64_t session_id, int64_t stream_id, ExceptionSink* xsink);

    //! Returns true if the given QUIC session of the socket is closed or no longer exists
    /** Takes the socket's lock and its QUIC session lock; it does not wait for the I/O thread.

        @param session_id the QUIC session
    */
    DLLLOCAL bool isQuicSessionClosedOrGone(int64_t session_id) const;

    //! Returns true if nothing can reach the peer on the stream any more: it reset the stream, or the session is gone
    /** See QuicSession::isStreamPeerReset(); takes the locks that isQuicSessionClosedOrGone() takes.

        @param session_id the QUIC session
        @param stream_id the QUIC stream
    */
    DLLLOCAL bool isQuicStreamPeerClosed(int64_t session_id, int64_t stream_id) const;

    //! Returns true if nothing can reach the peer on the stream, also if the stream closed after its release
    /** As @ref isQuicStreamPeerClosed(), but the session forgets the reset of a stream that the application has
        released when the stream closes, so that a stream that was closed counts as well, but not one that the
        client has not opened yet.

        @param session_id the QUIC session
        @param stream_id the QUIC stream
    */
    DLLLOCAL bool isQuicStreamGone(int64_t session_id, int64_t stream_id) const;

    //! Returns true if the peer reset the HTTP/2 stream of a request whose dispatch has not ended
    DLLLOCAL bool isHttp2StreamPeerReset(int32_t stream_id) const;

    //! Returns true if the peer reset the HTTP/2 stream, or the stream of a request is closed; see isQuicStreamGone()
    DLLLOCAL bool isHttp2StreamGone(int32_t stream_id) const;

    DLLLOCAL long verifyPeerCertificate(ExceptionSink* xsink);

    //! Sets the SSL verification mode, raising SOCKET-SSL-ERROR if a live TLS session cannot apply it (qore#8538)
    DLLLOCAL void setSslVerifyMode(int mode, ExceptionSink* xsink);

    //! Returns the verification mode set on the socket, or QORE_SSL_VERIFY_MODE_UNSET if none is set (qore#8721)
    DLLLOCAL int getSslVerifyModeSetting(ExceptionSink* xsink);

    //! Sets whether all peer certificates are accepted, raising SOCKET-SSL-ERROR if a live TLS session cannot apply
    //! verification settings when disabling accept-all (qore#8538)
    DLLLOCAL void acceptAllCertificates(bool accept_all, ExceptionSink* xsink);

    //! Returns the SSL verification mode in effect (\c SSL_VERIFY_NONE if none is set)
    DLLLOCAL int getSslVerifyMode(ExceptionSink* xsink) const;

    //! Returns true if all peer certificates are accepted
    DLLLOCAL bool getAcceptAllCertificates(ExceptionSink* xsink) const;

    //! Sets the verification settings of a socket that is not in use yet: a new connection's before its first operation
    /** The settings are made directly under the socket's lock, so no thread is waited for

        @param mode the verification mode, or QORE_SSL_VERIFY_MODE_UNSET to follow the process-wide mode; if nullptr,
        the socket keeps the one that it has
        @param accept_all if true, all peer certificates are accepted; without a value, the socket keeps its setting
        @param xsink if the settings cannot be made, the exception is added here: the connection must not go on then

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int setSslVerificationForAsyncPoll(const int* mode, std::optional<bool> accept_all,
        ExceptionSink* xsink);

    DLLLOCAL QoreObject* getRemoteCertificate(ExceptionSink* xsink) const;

    //! Returns the certificate of the peer of the TLS connection in DER format (qore#9702)
    /** Unlike getRemoteCertificate(), it does not depend on captureRemoteCertificates().

        @return the certificate, or nullptr if the socket has no TLS connection or the peer sent no certificate, or
        if an exception was raised
    */
    DLLLOCAL BinaryNode* getPeerCertificateDer(ExceptionSink* xsink) const;

    //! Returns the certificate of the peer of a QUIC session of the socket in DER format (qore#9702)
    /** @param session_id the session, > 0
        @param xsink raises QUIC-SESSION-ERROR if there is no such session

        @return the certificate, or nullptr if the peer sent no certificate or an exception was raised
    */
    DLLLOCAL BinaryNode* getQuicPeerCertificateDer(int64_t session_id, ExceptionSink* xsink);

    //! Returns the result of the verification of the peer's certificate of a QUIC session of the socket (qore#9702)
    /** @param session_id the session, > 0
        @param xsink raises QUIC-SESSION-ERROR if there is no such session

        @return the OpenSSL verification result, or -1 if the peer sent no certificate or an exception was raised
    */
    DLLLOCAL long verifyQuicPeerCertificate(int64_t session_id, ExceptionSink* xsink);

    //! Returns an exporter value of the socket's TLS connection (RFC 5705, RFC 8446 section 7.5; qore#9152)
    /** @param args the arguments, checked with QoreTlsExporterArgs::set()
        @param xsink for the exception if the value cannot be returned

        @return the value, or nullptr if it cannot be returned (TLS-EXPORTER-ERROR raised)
    */
    DLLLOCAL BinaryNode* getTlsExporter(QoreTlsExporterArgs&& args, ExceptionSink* xsink);

    //! Returns an exporter value of the TLS connection of a QUIC session of the socket (qore#9152)
    /** @param session_id the session, > 0
        @param args the arguments, checked with QoreTlsExporterArgs::set()
        @param xsink for the exception if the value cannot be returned

        @return the value, or nullptr if it cannot be returned (QUIC-SESSION-ERROR or TLS-EXPORTER-ERROR raised)
    */
    DLLLOCAL BinaryNode* getQuicTlsExporter(int64_t session_id, QoreTlsExporterArgs&& args, ExceptionSink* xsink);

    //! Sets the maximum size in bytes of an HTTP/2 or HTTP/3 response body received into memory (0 = unlimited)
    /** Can be called from any thread; client sessions on this socket read the value when response data arrives.
    */
    DLLLOCAL void setMaxResponseBodySize(int64 size);

    //! Returns the time in microseconds since data was last received on the socket, or -1 if no data was received
    /** Can be called from any thread; see qore_socket_private::last_data_recv_us

        @since %Qore 3.0
    */
    DLLLOCAL int64 getDataIdleUs() const;

    //! Sets the encoding assumed for text HTTP/2 response bodies whose encoding is not determined otherwise
    /** Can be called from any thread; client sessions on this socket read the value when a response is complete.

        @param enc the assumed encoding; nullptr means ISO-8859-1
    */
    DLLLOCAL void setHttpAssumedEncoding(const QoreEncoding* enc);

    //! Sets whether whole text HTTP/2 client response bodies are decoded to strings
    /** Can be called from any thread; client sessions on this socket read the value when a response is complete.

        @param decode if false, bodies are returned as received
    */
    DLLLOCAL void setHttpDecodeBody(bool decode);

    //! Internal no-wake variant used when callers must register stream state before polling resumes
    DLLLOCAL int64_t submitQuicRequestNoWake(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len, ExceptionSink* xsink);

    //! Internal no-wake variant used when callers must register stream state before polling resumes
    DLLLOCAL int64_t submitQuicRequestStreamingNoWake(const char* method, const char* path,
        const QoreHashNode* headers, ExceptionSink* xsink);

    //! Internal async-poll helper for client-side HTTP/3 stream DATA enqueue.
    /** Public synchronous callers must use @ref sendQuicClientStreamData(), which
        delegates through the async I/O controller. Poll operations use this
        helper so protocol callbacks can enqueue DATA directly on the locked QUIC session, also when an
        application thread installs a WebSocket decoder and feeds buffered frames. It never waits for an I/O
        command; off the I/O thread it wakes the controller to flush the queued bytes.

        @param stream_id the stream ID returned by submitQuicRequestStreaming()
        @param data body data (may be nullptr with len 0 to send empty DATA + END_STREAM)
        @param len length of data
        @param end_stream true to signal the end of the request body
        @param xsink exception sink

        @return 0 on success, 1 if buffer full (backpressure), -1 on error

        @since %Qore 3.0
    */
    DLLLOCAL int sendQuicClientStreamDataForAsyncPoll(int64_t stream_id, const void* data, size_t len,
        bool end_stream, ExceptionSink* xsink);

    //! Sends a WebSocket control frame (a pong or a close echo) of a stream's frame state on an HTTP/3 client stream
    /** See QuicSession::sendStreamControlFrame() (issue #5900); safe on the I/O thread, as
        sendQuicClientStreamDataForAsyncPoll().

        @return 0 if the frame was staged or kept, 1 if the frame was refused (a frame that is not a pong or a close,
        or a stream's second close frame), -1 on error (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int sendQuicClientStreamControlFrameForAsyncPoll(int64_t stream_id, const void* data, size_t len,
        ExceptionSink* xsink);

    //! Mark a client-side HTTP/3 stream for incremental response body delivery
    /** Internal direct variant for callers that already serialized request submission on the
        async I/O thread; mutates only lock-protected QuicSession bookkeeping (no ngtcp2 calls),
        so it is safe to call from any thread.

        @since %Qore 3.0
    */
    DLLLOCAL void setQuicClientStreamStreamingDirect(int64_t stream_id);

    //! Sets the record of the data of an HTTP/3 client request; can be called from any thread
    DLLLOCAL void setQuicClientStreamHttpProgress(int64_t stream_id, std::shared_ptr<HttpClientProgress> progress);

    //! Submit trailers on a client-side HTTP/3 streaming request
    /** Internal helper for HTTP/3 client connection code; delegates the
        QuicSession mutation to the async I/O controller.

        @since %Qore 3.0
    */
    DLLLOCAL int submitQuicClientTrailers(int64_t stream_id, const QoreHashNode* trailers,
        ExceptionSink* xsink);

    //! Internal async-aware HTTP/3 stream cancellation helper
    /** Non-I/O-thread callers delegate cancellation to the async I/O
        controller.  I/O-thread callers cancel directly on the already-owned
        session.  Missing sessions are ignored to keep cleanup paths
        idempotent.

        @since %Qore 3.0
    */
    DLLLOCAL int cancelQuicStreamAsync(int64_t session_id, int64_t stream_id, ExceptionSink* xsink);

    //! Ends a request stream of a client that the server has not processed, with H3_REQUEST_REJECTED
    /** The client can send the request again (RFC 9114 section 4.1.1)
    */
    DLLLOCAL int refuseQuicStreamAsync(int64_t session_id, int64_t stream_id, ExceptionSink* xsink);

    //! Sets the limit of the data of an HTTP/2 stream that is buffered for sending; see Http2Session::setStreamSendLimit()
    /** @return 0 on success, -1 on error (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int setHttp2StreamSendLimit(int32_t stream_id, int64_t limit, ExceptionSink* xsink);

    //! Sets the limit of the data of an HTTP/3 streaming response that is staged for sending; see QuicSession::setStreamSendLimit()
    /** @return 0 on success, -1 on error (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int setQuicStreamSendLimit(int64_t session_id, int64_t stream_id, int64_t limit, ExceptionSink* xsink);

    //! Has the stream credit of an HTTP/2 client stream's response data granted as the action's consumer takes it
    /** Installs a consume hook (see HttpStreamConsumeHook) on @p action if it is a streaming action that delivers
        the data to a consumer (ChannelAction, which hands the hook to a WebSocket frame state installed on it later)
        or discards it (StreamingHeadersPromiseNotifierAction), and then defers the stream's credit (issue #5820);
        with any other action, the stream's credit is granted as the data is received.  Called before the action is
        registered for the stream.

        @since %Qore 3.0
    */
    DLLLOCAL void installHttp2StreamConsumeHook(int32_t stream_id, AbstractAsyncAction* action);

    //! Defers the stream credit of an HTTP/2 client stream's data until it is taken from the stream (issue #5859)
    /** For a stream whose data is drained to a registered stream queue: the data that the queue has no room for
        stays in the stream without credit.

        @since %Qore 3.0
    */
    DLLLOCAL void setHttp2StreamCreditOnConsume(int32_t stream_id);

    //! Fails an HTTP/2 client stream with the error given: its response is the error (issue #5859)
    /** @return true if the stream was failed, false if it has ended or there is no HTTP/2 session

        @since %Qore 3.0
    */
    DLLLOCAL bool failHttp2Stream(int32_t stream_id, const char* err, const char* desc);

    //! Has the stream credit of an HTTP/3 client stream's response data granted as the action's consumer takes it
    /** See installHttp2StreamConsumeHook().

        @since %Qore 3.0
    */
    DLLLOCAL void installQuicStreamConsumeHook(int64_t session_id, int64_t stream_id, AbstractAsyncAction* action);

    //! Sends the application's WebSocket close frame on an HTTP/3 stream, unless one was sent on it before
    /** See QuicSession::sendStreamCloseFrame(); otherwise as submitQuicStreamData()

        @return 0 if the frame was staged, 1 if a close frame was staged on the stream before (only the end of the
        stream is sent, if requested), -1 on error (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int submitQuicStreamWebSocketClose(int64_t session_id, int64_t stream_id, const void* data, size_t len,
        bool end_stream, ExceptionSink* xsink);

    //! Returns the trailers received for an HTTP/3 stream, or nullptr if none were received
    /** @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* getQuicStreamTrailers(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) const;

    //! Internal async-poll helper for submitting and flushing an HTTP/2 PING.
    /** Public synchronous callers must use @ref submitHttp2Ping(), which
        delegates through the async I/O controller.  Poll operations use this
        helper so I/O-thread execution can submit and flush directly.

        @param xsink exception sink
        @return 0 on success, @ref SOCK_POLLIN or @ref SOCK_POLLOUT if another
        readiness event is needed, -1 on error

        @since %Qore 3.0
    */
    DLLLOCAL int submitHttp2PingForAsyncPoll(ExceptionSink* xsink);

#ifdef DEBUG
    //! Debug-only: arm a one-shot fd-swap simulation on the next controller wait.
    /** Called via the @c dbg_force_fd_swap_next_wait() debug builtin in
        @ref lib/ql_debug.cpp.  DLLLOCAL so the function never appears
        in the public ABI — debug-only test hook with no release-build
        surface.

        @since %Qore 3.0
    */
    DLLLOCAL void dbgForceFdSwapNextWait();

    //! Debug-only: closes the socket from another thread at the start of the next SSL I/O call on it
    /** Called via the @c dbg_close_socket_at_next_ssl_io() debug builtin in @ref lib/ql_debug.cpp: the close is
        made where an I/O call is about to use the TLS connection, as an abort or a close made by another thread
        can be.

        @since %Qore 3.0
    */
    DLLLOCAL void dbgCloseAtNextSslIo();

    //! Debug-only: makes the next close of the socket reset the connection at once
    /** Called via the @c dbg_reset_socket() debug builtin in @ref lib/ql_debug.cpp, so a test peer can reset a
        connection deterministically on every platform; see qore_socket_private::dbg_abortive_close.

        @since %Qore 3.0
    */
    DLLLOCAL void dbgResetOnClose();

    //! Debug-only: the next SSL write fails with SSL_ERROR_SSL while errno holds EPIPE
    DLLLOCAL void dbgForceSslErrorSslAtNextWrite();

    //! Debug-only: the next SSL read fails with SSL_ERROR_SSL and an empty error queue, as OpenSSL 4.0 refuses an
    //! operation on a connection that an earlier fatal error ended
    DLLLOCAL void dbgForceSslReadRefused();

    //! Debug-only: the next accept() of the listening socket fails with \a err before it takes a connection from the
    //! queue (qore#9470)
    DLLLOCAL void dbgForceAcceptError(int err);

    //! Debug-only: the setup of the next \a count connections that an HTTP accept operation accepts from the listening
    //! socket fails, as when their peers reset them right after they were accepted (qore#9470)
    DLLLOCAL void dbgForceAcceptSetupError(int count);

    //! Debug-only: returns true, once for each connection set with dbgForceAcceptSetupError(), if the setup of a
    //! connection accepted from the listening socket is to fail
    DLLLOCAL bool dbgTakeAcceptSetupError();

    //! Debug-only: the next write of the TLS transport fails with the given error number without writing
    DLLLOCAL void dbgForceTlsTransportWriteError(int err);

    //! Debug-only: the write of a TLS 1.3 server's session tickets fails with the given error number without writing
    DLLLOCAL void dbgForceTlsTicketWriteError(int err);

    //! Debug-only: the next TLS write stages its ciphertext, as with a full socket buffer, and the drain of it fails as
    //! when the peer reset the connection
    DLLLOCAL void dbgForceStagedWriteFailure();

    //! Debug-only: the TLS writes wait for the socket to be readable without writing until a TLS read returns data,
    //! as while the read of a partly received TLS record must be retried first (qore#8065)
    DLLLOCAL void dbgTlsWriteWaitsRead();

    //! Debug-only: returns the number of records that a session of the socket keeps for its streams, by kind
    /** Called via the @c dbg_socket_stream_records() debug builtin in @ref lib/ql_debug.cpp, so tests can show that
        a long-lived session does not keep records for the streams it has finished.

        @param session_id the ID of a QUIC session of the socket; 0 for the HTTP/2 session of the socket
        @param xsink raises \c DBG-ARGUMENT-ERROR if the socket has no such session

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* dbgGetStreamRecordCounts(int64_t session_id, ExceptionSink* xsink);

    //! Debug-only: holds or releases the writes of the socket's HTTP/2 session (qore#7653, qore#9520)
    /** @param hold true to hold the writes
        @param xsink raises \c DBG-ARGUMENT-ERROR if the socket has no HTTP/2 session
        @param serialize when \a hold is true, also run sendPendingData() once so queued DATA frames serialize into
        the session's send buffer while staying unwritten on the socket
    */
    DLLLOCAL int dbgHoldH2Writes(bool hold, ExceptionSink* xsink, bool serialize = false);
    //! Debug-only: lets the held writes of the HTTP/2 session (dbgHoldH2Writes()) write the given bytes, and writes
    //! them on the calling thread (qore#9520)
    DLLLOCAL int dbgAllowH2Writes(int64_t bytes, ExceptionSink* xsink);

    //! Debug-only: writes data on the TLS connection of the socket in the calling thread, without the I/O thread
    /** Called via the @c dbg_tls_answer_and_reset() debug builtin in @ref lib/ql_debug.cpp, so a test peer can answer
        while the I/O thread of its socket is held by a debug hook (issue #7523).  The socket must have no I/O
        operation in progress.

        @param data the data to write
        @param size the size of the data
        @param timeout_ms the time the write may wait for the socket
        @param fd set to the socket's descriptor
        @param xsink raises \c DBG-ARGUMENT-ERROR if the socket has no TLS connection, \c DBG-TLS-WRITE-ERROR if the
        write fails or does not complete in time

        @return 0 if all the data was written, -1 if not (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int dbgTlsWriteNow(const char* data, size_t size, int timeout_ms, int& fd, ExceptionSink* xsink);

    //! Debug-only: returns the result of each QUIC query of the socket when the query is aborted (qore#8375)
    /** Called via the @c dbg_quic_query_abort_values() debug builtin in @ref lib/ql_debug.cpp: a synchronous QUIC
        query (such as getQuicStreamAckedBytes()) runs without a time limit, so no Qore code can abort one, and its
        aborted result is tested here.

        @return a hash of the queries by name, each with the value that the query returns when it is aborted

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* dbgQuicQueryAbortValues(ExceptionSink* xsink);
#endif
};

#endif // _QORE_INTERN_QORESOCKETOBJECTPRIVATE_H
