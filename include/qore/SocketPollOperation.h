/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SocketPollOperation.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_SOCKETPOLLOPERATION_H

#define _QORE_SOCKETPOLLOPERATION_H

#include <qore/SocketPollOperationBase.h>
#include <qore/QoreSocketObject.h>
#include <qore/QoreSandboxManager.h>
#include <qore/AbstractPollState.h>
#include <qore/ReferenceHolder.h>
#include <qore/QoreThreadLock.h>
#include <qore/AbstractQoreNode.h>
#include <qore/QoreString.h>
#include <qore/Transform.h>

#include <atomic>
#include <memory>
#include <string>

/** @file SocketPollOperation.h
    Public header exporting the inner poll operation building blocks for
    non-blocking socket I/O.  External modules can compose these operations
    to implement protocol-specific poll pipelines (e.g. HTTP client,
    WebSocket, custom framing protocols).

    @par Exported operations
    - SocketPollSocketOperationBase — intermediate base owning a socket + poll state
    - SocketConnectPollOperation — TCP (+ optional TLS) connect
    - SocketSendPollOperation — non-blocking send (string or binary)
    - SocketRecvPollOperationBase — base for recv operations
    - SocketRecvPollOperation — recv exactly N bytes
    - SocketRecvDataPollOperation — recv available data
    - SocketRecvUntilBytesPollOperation — recv until a byte pattern
    - SocketUpgradeClientSslPollOperation — client-side TLS handshake
    - SocketReadHttpHeaderPollOperation — read HTTP response/request headers
    - SocketReadServerSentEventPollOperation — read one Server-Sent Event message
    - SocketReadHttpChunkedBodyPollOperation — read one HTTP/1 chunked body or chunk
    - SocketReadHttpBodyPollOperation — read HTTP response body (Content-Length / chunked / close)

    @par NOT exported (stay internal)
    - SocketAcceptPollOperation (server-side accept)
    - SocketHttp2* (HTTP/2 protocol)
    - SocketQuic* (QUIC / HTTP/3)
    - SocketSendAndReadHeaderPollOperation (HTTP server keep-alive)
    - SocketSendStreamAndReadHeaderPollOperation
    - SocketRecvFromPollOperation (UDP)
    - SocketSendToPollOperation (UDP)

    @since %Qore 3.0
*/

//! Connection poll goals
///@{
constexpr int SPG_CONNECT = 1;
constexpr int SPG_CONNECT_SSL = 2;
///@}

//! Connection/send/recv poll states
///@{
constexpr int SPS_NONE = 0;
constexpr int SPS_CONNECTING = 1;
constexpr int SPS_CONNECTING_SSL = 2;
constexpr int SPS_CONNECTED = 3;
///@}

struct qore_socket_private;

//! The socket and the goal of a poll operation that the library keeps with the operation (qore#6839)
/** The operations of the classes in this header (the operations of the synchronous Socket calls and of the
    SocketPollOperation objects) keep the socket and the goal of their object here instead of as private:internal
    members of the object, so that creating the object of an operation allocates no member storage.  The values are
    released when the object is deleted (SocketPollOperation::destructor()), as its members were, and a strong
    reference to the socket is reported to the scan for recursive references of the object, as a member was.  %Qore
    code gets the goal with getGoal(), and the library gets the socket with
    SocketPollOperationBase::getReferencedSocketObject().

    @since %Qore 3.0
*/
class SocketPollOperationMembers {
public:
    DLLLOCAL SocketPollOperationMembers() = default;

    //! releases any values left (an operation whose object was not deleted normally)
    /** inline, as an operation that keeps no values (an operation that runs in the object of another class) is
        created and destroyed for each step of an operation
    */
    DLLLOCAL ~SocketPollOperationMembers() {
        if (poll_sock || poll_goal) {
            releaseRemainingPollMembers();
        }
    }

    //! sets the value of \c "sock" or \c "goal"; the reference of the value is consumed
    DLLEXPORT void setPollMember(const char* key, QoreValue val, ExceptionSink* xsink);

    //! returns a referenced value of \c "sock" or \c "goal", or no value if none is set
    DLLEXPORT QoreValue getReferencedPollMember(const char* key) const;

    //! releases the values; called when the object of the operation is deleted
    DLLEXPORT void releasePollMembers(ExceptionSink* xsink);

    //! reports the socket of the operation to the scan for recursive references of its object if it holds it strongly
    /** a member was scanned with the object; see design/dgc.md Pattern B and qore_socket_poll_op_scan_members()
    */
    DLLEXPORT bool scanPollMembers(class RObject& obj, class RSetHelper& rsh);

    //! the object of the operation, if it is registered for the scan of its private data (a strong socket reference)
    /** a value that is given up is marked on it (RObject::edgesRemoved()), as for the other containers of
        design/dgc.md
    */
    class RObject* poll_scan_holder = nullptr;

private:
    //! releases the values left when the operation is destroyed
    DLLEXPORT void releaseRemainingPollMembers();

    //! the lock of the values: the async I/O controller reads the socket while the object can be deleted
    /** a spin lock, held only to copy a value: an operation is created for each synchronous Socket call, and a mutex
        would cost its creation more than the member storage that the members save
    */
    mutable std::atomic_flag poll_member_lock = ATOMIC_FLAG_INIT;
    QoreValue poll_sock;
    QoreValue poll_goal;
};

//! Intermediate base class that owns a socket reference and an AbstractPollState
/** Provides the abort() logic that clears non-blocking state and optionally
    closes the socket.  All concrete socket poll operations that work on a
    connected socket inherit from this class.

    @since %Qore 3.0
*/
class SocketPollSocketOperationBase : public SocketPollOperationBase, public SocketPollOperationMembers {
    friend class qore_socket_poll_socket_operation_base_ops;
    //! the release of the operation's claim on its socket (include/qore/intern/QC_SocketPollOperation.h; qore#8298)
    friend class qore_socket_poll_claim;
public:
    //! Creates the operation with a QoreObject self reference (for Qore-space ops)
    DLLEXPORT SocketPollSocketOperationBase(QoreObject* self);

    //! Creates the operation with a referenced socket
    DLLEXPORT SocketPollSocketOperationBase(QoreSocketObject* sock);

    //! Creates the operation with a referenced socket and specific direction flags
    /** @param sock the socket (caller must have ref'd it)
        @param direction bitmask of NB_SEND, NB_RECV, NB_CONNECT
    */
    DLLEXPORT SocketPollSocketOperationBase(QoreSocketObject* sock, unsigned direction);

    DLLEXPORT ~SocketPollSocketOperationBase();

    //! Aborts the operation: resets poll_state, clears non-block, optionally closes socket
    /** @note Out-of-line because the implementation accesses socket internals.
    */
    DLLEXPORT virtual void abort(ExceptionSink* xsink) override;

protected:
    std::unique_ptr<AbstractPollState> poll_state;
    QoreSocketObject* sock = nullptr;
    int state = SPS_NONE;
    bool set_non_block = false;
    //! true once the operation has ended with an error, whose step released its claim on the socket; written and read
    //! with the socket's lock held (qore#8298)
    /** A retained operation is then not continued again: the socket can belong to another operation by then.  It is
        in the padding after \c set_non_block, so that the class's layout does not change for the modules that derive
        from it.
    */
    bool ended_with_error = false;
    //! true while a step of the operation runs (qore_socket_poll_op_continue()); with the socket's lock held (qore#8298)
    /** Also in the padding after \c set_non_block
    */
    bool step_active = false;
    //! true from an abort that the shared abort entry (qore_socket_poll_op_abort()) took while a step ran, or that it
    //! runs, until the abort has ended; with the socket's lock held (qore#8311)
    /** In the last byte of the padding after \c set_non_block: no step begins while it is set, and an abort requested
        while a step runs is made when the step ends, so that no step uses the socket after its claim was handed over
    */
    bool abort_pending = false;
    //! Direction flags for this operation (NB_SEND, NB_RECV, or NB_ALL)
    unsigned non_block_direction = NB_ALL;

    //! Returns true if abort() should close the socket (default: true)
    DLLEXPORT virtual bool abortNeedsClose() const;

    //! Base abort implementation; caller must hold the socket lock.
    DLLEXPORT void abortLocked(ExceptionSink* xsink);
};

//! Non-blocking TCP connect (with optional TLS upgrade)
/** State machine: none -> connecting -> [connecting-ssl ->] connected

    @since %Qore 3.0
*/
class SocketConnectPollOperation : public SocketPollSocketOperationBase {
public:
    //! Creates the connect poll operation
    /** @param xsink exception sink
        @param ssl if true, perform TLS handshake after TCP connect
        @param target connection target (host:port or path)
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* target,
            QoreSocketObject* sock);
    //! Creates the connect poll operation with optional deferred controller initialization
    /** @param xsink exception sink
        @param ssl if true, perform TLS handshake after TCP connect
        @param target connection target (host:port or path)
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* target,
            QoreSocketObject* sock, bool defer_init);

    //! Creates a connect poll operation governed by the sandbox of the thread that requested the connection
    /** Use this constructor for an operation created on another thread than the one that requested the connection,
        such as an async I/O thread, which has no Program and therefore no sandbox of its own.

        @param xsink exception sink
        @param ssl if true, perform TLS handshake after TCP connect
        @param target connection target (host:port or path)
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
        @param sandbox_manager the sandbox manager resolved for network policy checks on the requesting thread
        (will be ref'd), or nullptr if no sandbox governs the connection

        @since %Qore 3.0
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* target,
            QoreSocketObject* sock, bool defer_init, QoreSandboxManager* sandbox_manager);

    //! Creates the INET connect poll operation
    /** @param xsink exception sink
        @param ssl if true, perform TLS handshake after TCP connect
        @param host host name or address
        @param service service name or port string
        @param family address family
        @param socktype socket type
        @param protocol protocol number
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* host, const char* service,
            int family, int socktype, int protocol, QoreSocketObject* sock);
    //! Creates the INET connect poll operation with optional deferred controller initialization
    /** @param xsink exception sink
        @param ssl if true, perform TLS handshake after TCP connect
        @param host host name or address
        @param service service name or port string
        @param family address family
        @param socktype socket type
        @param protocol protocol number
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* host, const char* service,
            int family, int socktype, int protocol, QoreSocketObject* sock, bool defer_init);

    //! Creates the UNIX-domain connect poll operation
    /** @param xsink exception sink
        @param ssl if true, perform TLS handshake after connect
        @param path UNIX-domain socket path
        @param socktype socket type
        @param protocol protocol number
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* path, int socktype,
            int protocol, QoreSocketObject* sock);
    //! Creates the UNIX-domain connect poll operation with optional deferred controller initialization
    /** @param xsink exception sink
        @param ssl if true, perform TLS handshake after connect
        @param path UNIX-domain socket path
        @param socktype socket type
        @param protocol protocol number
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* path, int socktype,
            int protocol, QoreSocketObject* sock, bool defer_init);

    //! Dereferences the operation; clears non-block and deref's the socket on last ref
    DLLEXPORT void deref(ExceptionSink* xsink) override;

    DLLEXPORT virtual bool goalReached() const override;

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

protected:
    //! Called in the constructor before starting the connect
    /** Subclasses can override to perform pre-connection validation.
        @return 0 on success, non-zero to abort construction
    */
    DLLEXPORT virtual int preVerify(ExceptionSink* xsink);

    //! Called when the TCP connection is established (before TLS)
    DLLEXPORT virtual void connected();

    //! Initiates the TLS handshake after TCP connect
    DLLEXPORT int startSslConnect(ExceptionSink* xsink);

    DLLEXPORT virtual const char* getStateImpl() const override;

    DLLEXPORT int checkContinuePoll(ExceptionSink* xsink);

private:
    enum class ConnectTarget {
        Auto,
        Inet,
        Unix,
    };

    DLLEXPORT void init(ExceptionSink* xsink, bool ssl);
    DLLEXPORT void init(ExceptionSink* xsink, bool ssl, bool defer_init);
    DLLEXPORT void initLocked(ExceptionSink* xsink);
    DLLEXPORT AbstractPollState* startConnect(ExceptionSink* xsink);
    DLLEXPORT std::string getTraceTarget() const;

    std::string target;
    std::string service;
    ConnectTarget connect_target = ConnectTarget::Auto;
    int family = Q_AF_UNSPEC;
    int socktype = Q_SOCK_STREAM;
    int protocol = 0;
    int sgoal = 0;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
    SimpleRefHolder<QoreSandboxManager> sandbox_manager;
};

//! Non-blocking send operation (string or binary data)
/** State machine: sending -> sent

    @since %Qore 3.0
*/
class SocketSendPollOperation : public SocketPollSocketOperationBase {
public:
    //! Creates a send operation for string data
    /** @param xsink exception sink
        @param data the string to send (must be passed already referenced)
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketSendPollOperation(ExceptionSink* xsink, QoreStringNode* data, QoreSocketObject* sock);
    //! Creates a send operation for string data with optional deferred controller initialization
    /** @param xsink exception sink
        @param data the string to send (must be passed already referenced)
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketSendPollOperation(ExceptionSink* xsink, QoreStringNode* data, QoreSocketObject* sock,
            bool defer_init);

    //! Creates a send operation for binary data
    /** @param xsink exception sink
        @param data the binary data to send (must be passed already referenced)
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketSendPollOperation(ExceptionSink* xsink, BinaryNode* data, QoreSocketObject* sock);
    //! Creates a send operation for binary data with optional deferred controller initialization
    /** @param xsink exception sink
        @param data the binary data to send (must be passed already referenced)
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketSendPollOperation(ExceptionSink* xsink, BinaryNode* data, QoreSocketObject* sock,
            bool defer_init);

    //! Dereferences the operation; clears non-block send flag and deref's the socket on last ref
    DLLEXPORT void deref(ExceptionSink* xsink) override;

    DLLEXPORT virtual bool goalReached() const override;

    DLLEXPORT virtual const char* getStateImpl() const override;

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Returns the number of payload bytes already written to the socket
    /** Non-decreasing; equal to the payload size once @ref goalReached() returns @ref True.  Only the thread
        driving @ref continuePoll() may call it, since that call is what advances the count.

        Lets a caller that concatenated several logical units into one send tell which of them have reached the
        wire after a partial write - the HTTP/1.1 client uses it to detect that the request header block of a
        buffered request has been transmitted, so it can start reading the response while the body is still
        going out.

        After a failure the count is the number of bytes written before the failure, so a caller can tell that the
        request header block reached the peer, which may already have answered it before it reset the connection.
        The count is a lower bound: a BSD-derived stack (macOS) fails a write that a reset interrupts without
        reporting the bytes it had already transmitted, so after a reset more may have reached the peer than the
        count shows.

        @return the number of payload bytes written to the socket so far; 0 before the operation has written
        anything, and the full payload size once it has reached its goal

        @since %Qore 3.0
    */
    DLLEXPORT size_t getBytesSent() const;

private:
    friend class qore_socket_poll_events_ops;

    SimpleRefHolder<SimpleValueQoreNode> data;
    const char* buf;
    size_t size;
    bool sent = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
    //! bytes written before the operation failed; see getBytesSent()
    size_t failed_bytes_sent = 0;

    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT int initLocked(ExceptionSink* xsink);
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

//! Base class for non-blocking receive operations
/** State machine: receiving -> received

    Subclasses provide the specific receive strategy (fixed size, available
    data, or pattern-terminated).

    @since %Qore 3.0
*/
class SocketRecvPollOperationBase : public SocketPollSocketOperationBase {
public:
    //! Creates the recv base with direction NB_RECV
    /** @param sock the socket (caller must have ref'd it)
        @param to_string if true, output will be a QoreStringNode; otherwise BinaryNode
    */
    DLLEXPORT SocketRecvPollOperationBase(QoreSocketObject* sock, bool to_string);

    //! Dereferences the operation; clears non-block recv flag and deref's the socket on last ref
    DLLEXPORT virtual void deref(ExceptionSink* xsink) override;

    //! Aborts: clears data buffer then delegates to base abort
    DLLEXPORT virtual void abort(ExceptionSink* xsink) override;

    //! Recv-base abort impl; caller must hold the socket lock.
    DLLEXPORT void abortLocked(ExceptionSink* xsink);

    DLLEXPORT virtual bool goalReached() const override;

    DLLEXPORT virtual const char* getStateImpl() const override;

    //! Returns the received data (ref'd), or nothing if not yet received
    DLLEXPORT virtual QoreValue getOutput() const override;

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

private:
    friend class qore_socket_poll_events_ops;

protected:
    SimpleRefHolder<SimpleValueQoreNode> data;
    bool to_string;
    bool received = false;

    //! Initializes the non-blocking receive state
    DLLEXPORT int initIntern(ExceptionSink* xsink);

    //! Initializes the concrete receive poll state
    DLLEXPORT virtual int initPollState(ExceptionSink* xsink);

    //! Subclasses must indicate whether abort should close the socket
    DLLEXPORT virtual bool abortNeedsClose() const override = 0;

    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
};

//! Receives exactly N bytes non-blockingly
/** @since %Qore 3.0
*/
class SocketRecvPollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the operation to receive exactly @a size bytes
    /** @param xsink exception sink
        @param size number of bytes to receive
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
    */
    DLLEXPORT SocketRecvPollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock, bool to_string);
    //! Creates the operation to receive exactly @a size bytes with optional deferred controller initialization
    /** @param xsink exception sink
        @param size number of bytes to receive
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketRecvPollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock, bool to_string,
            bool defer_init);

private:
    size_t size;

    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

//! Receives up to N bytes non-blockingly
/** @since %Qore 3.0
*/
class SocketRecvSomePollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the operation to receive up to @a size bytes
    /** @param xsink exception sink
        @param size maximum number of bytes to receive
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
    */
    DLLEXPORT SocketRecvSomePollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock,
            bool to_string);
    //! Creates the operation to receive up to @a size bytes with optional deferred controller initialization
    /** @param xsink exception sink
        @param size maximum number of bytes to receive
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketRecvSomePollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock,
            bool to_string, bool defer_init);

private:
    size_t size;

    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

//! Receives all available data non-blockingly
/** @since %Qore 3.0
*/
class SocketRecvDataPollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the operation to receive available data
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
    */
    DLLEXPORT SocketRecvDataPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool to_string);
    //! Creates the operation to receive available data with optional deferred controller initialization
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketRecvDataPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool to_string,
            bool defer_init);

    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;

private:
    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
};

//! Receives the data that is available non-blockingly, up to a maximum size
/** The operation waits for data and is done as soon as it has some: it takes what can be read without waiting, but
    never more than the maximum, so that data that follows (the next request on an HTTP connection, for example) stays
    in the socket.

    @since %Qore 3.0
*/
class SocketRecvAvailablePollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the operation
    /** @param xsink exception sink
        @param max_size the most bytes to receive; must not be 0
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
        @param buffer if given, the data is appended to it: it must have no other user until takeBuffer() returns it;
        the caller's reference is taken; not with \a to_string
    */
    DLLEXPORT SocketRecvAvailablePollOperation(ExceptionSink* xsink, size_t max_size, QoreSocketObject* sock,
            bool to_string, bool defer_init = false, BinaryNode* buffer = nullptr);

    //! Ends the operation and returns the buffer given to the constructor, which it then no longer uses
    /** The buffer has the data that was in it before, followed by the data received if the operation reached its goal.
    */
    DLLEXPORT BinaryNode* takeBuffer(ExceptionSink* xsink);

    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;

private:
    size_t max_size;
    //! the buffer that the data is appended to, if any
    SimpleRefHolder<BinaryNode> buffer;
    //! the size of the data in the buffer before the operation
    size_t start_size;
};

//! Receives data until a byte pattern is matched
/** @since %Qore 3.0
*/
class SocketRecvUntilBytesPollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the operation to receive until the given byte pattern
    /** @param xsink exception sink
        @param pattern the byte pattern to match (ref'd internally)
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
    */
    DLLEXPORT SocketRecvUntilBytesPollOperation(ExceptionSink* xsink, const QoreStringNode* pattern,
            QoreSocketObject* sock, bool to_string);
    //! Creates the operation to receive until the given byte pattern with optional deferred controller initialization
    /** @param xsink exception sink
        @param pattern the byte pattern to match (ref'd internally)
        @param sock the socket (will be ref'd)
        @param to_string if true, return a string; otherwise binary
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketRecvUntilBytesPollOperation(ExceptionSink* xsink, const QoreStringNode* pattern,
            QoreSocketObject* sock, bool to_string, bool defer_init);

private:
    SimpleRefHolder<QoreStringNode> pattern;

    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

//! The kind of TLS connection made by SocketUpgradeClientSslPollOperation
/** @since %Qore 3.0
*/
enum class SslUpgradeMode : unsigned char {
    //! A TLS connection to the peer of the socket, with the socket's client certificate and ALPN protocols
    Normal,
    //! A TLS connection to an HTTPS proxy, without the client certificate and ALPN protocols meant for the target
    Proxy,
    //! A TLS connection to a server through a tunnel of an HTTPS proxy, carried by the socket's TLS connection to
    //! the proxy
    Layered,
};

//! Non-blocking client-side TLS handshake upgrade
/** Upgrades an already-connected plaintext socket to TLS, or, with SslUpgradeMode::Layered, makes a TLS connection
    carried by the socket's TLS connection.

    @since %Qore 3.0
*/
class SocketUpgradeClientSslPollOperation : public SocketPollSocketOperationBase {
public:
    //! Creates the TLS upgrade operation
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketUpgradeClientSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    //! Creates the TLS upgrade operation with optional deferred controller initialization
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketUpgradeClientSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool defer_init);
    //! Creates a TLS upgrade operation of the given kind
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
        @param mode the kind of TLS connection to make
    */
    DLLEXPORT SocketUpgradeClientSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool defer_init,
            SslUpgradeMode mode);

    //! Dereferences the operation; clears non-block and deref's the socket on last ref
    DLLEXPORT void deref(ExceptionSink* xsink) override;

    DLLEXPORT virtual bool goalReached() const override;

    DLLEXPORT virtual const char* getStateImpl() const override;

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Returns SSL handshake output with negotiated ALPN metadata
    DLLEXPORT virtual QoreValue getOutput() const override;

private:
    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT void initLocked(ExceptionSink* xsink);

    bool done = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
    SslUpgradeMode mode = SslUpgradeMode::Normal;
};

//! Non-blocking HTTP header reader
/** Reads HTTP response or request headers from a connected socket.
    Output is a hash with header information.

    @since %Qore 3.0
*/
class SocketReadHttpHeaderPollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the HTTP header read operation
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketReadHttpHeaderPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    //! Creates the HTTP header read operation with optional deferred controller initialization
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketReadHttpHeaderPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool defer_init);

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Returns the parsed HTTP header hash
    DLLEXPORT virtual QoreValue getOutput() const override;

    //! Aborts: clears output buffer then delegates to base abort
    DLLEXPORT virtual void abort(ExceptionSink* xsink) override;

private:
    mutable ReferenceHolder<QoreHashNode> out;

    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

class StreamDecoder;

//! Non-blocking Server-Sent Event reader
/** Reads a single Server-Sent Event message from a connected socket.

    @since %Qore 3.0
*/
class SocketReadServerSentEventPollOperation : public SocketRecvPollOperationBase {
public:
    //! Creates the SSE read operation
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
    */
    DLLEXPORT SocketReadServerSentEventPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    //! Creates the SSE read operation with optional deferred controller initialization
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketReadServerSentEventPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
            bool defer_init);
    //! Creates the SSE read operation with optional content decompression
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param content_encoding content encoding to decompress
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation
    */
    DLLEXPORT SocketReadServerSentEventPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
            const QoreStringNode* content_encoding, bool defer_init);
    //! Creates the SSE read operation with optional content decompression and a maximum event size
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param content_encoding the HTTP content coding of the stream (ex: \c "gzip" or \c "deflate"), or nullptr
        @param max_event_size the maximum size of an event in bytes; <= 0 means no limit; a larger event raises
        \c SSE-EVENT-TOO-LARGE
        @param defer_init if true, socket non-blocking setup is deferred until the async controller runs the operation

        @since %Qore 3.0
    */
    DLLEXPORT SocketReadServerSentEventPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
            const QoreStringNode* content_encoding, int64 max_event_size, bool defer_init);

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Returns the parsed SseMessageInfo hash
    DLLEXPORT virtual QoreValue getOutput() const override;

    //! Aborts: clears output buffer then delegates to base abort
    DLLEXPORT virtual void abort(ExceptionSink* xsink) override;

protected:
    DLLEXPORT virtual const char* getStateImpl() const override;

private:
    QoreString event_data;
    mutable ReferenceHolder<QoreHashNode> out;
    //! the decompression algorithm of a compressed stream
    std::string decode_alg;
    //! the decoder of a compressed stream; owned by the socket, so that data left after an event is kept
    StreamDecoder* decoder = nullptr;
    //! the maximum size of an event in bytes; <= 0 means no limit
    int64 max_event_size = 0;
    int eol_count = 0;
    bool bytes_consumed = false;

    DLLEXPORT void init(ExceptionSink* xsink, bool defer_init);
    DLLEXPORT bool processSseChar(ExceptionSink* xsink, qore_socket_private* sp, char c);
    DLLEXPORT virtual int initPollState(ExceptionSink* xsink) override;
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

//! Non-blocking HTTP/1 chunked body reader
/** Reads an HTTP/1 chunked transfer body from a connected socket.

    This operation supports the return-value Socket APIs.  Callback and
    OutputStream variants remain caller-thread orchestration paths because they
    run Qore callbacks or stream methods.

    @since %Qore 3.0
*/
class SocketReadHttpChunkedBodyPollOperation : public SocketRecvPollOperationBase {
public:
    //! Chunked body reading sub-states
    enum class ChunkedBodyState {
        RECV_CHUNK_SIZE,    //!< Reading chunk size line
        RECV_CHUNK_DATA,    //!< Reading chunk payload + CRLF
        RECV_TRAILER,       //!< Reading trailer lines after last chunk
        DONE                //!< Chunked body reading complete
    };

    //! Creates the chunked body reader
    /** @param xsink exception sink
        @param sock the socket (caller must have ref'd it)
        @param binary_body true to return the body as BinaryNode, false to return a string
        @param read_once true to return after one data chunk
        @param source event source identifier
    */
    DLLEXPORT SocketReadHttpChunkedBodyPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
            bool binary_body, bool read_once, int source);

    //! Dereferences the operation; cleans up socket ref and poll state on last ref
    DLLEXPORT virtual void deref(ExceptionSink* xsink) override;

    DLLEXPORT virtual bool goalReached() const override;

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLEXPORT virtual void abort(ExceptionSink* xsink) override;

    //! Returns the chunked body hash
    DLLEXPORT virtual QoreValue getOutput() const override;

protected:
    DLLEXPORT virtual const char* getStateImpl() const override;

private:
    mutable ReferenceHolder<QoreHashNode> out;
    SimpleRefHolder<BinaryNode> body_bin;
    SimpleRefHolder<QoreStringNode> body_str;
    QoreString trailers;
    ChunkedBodyState chunked_body_state = ChunkedBodyState::RECV_CHUNK_SIZE;
    int64_t current_chunk_size = 0;
    bool binary_body = true;
    bool read_once = false;
    bool current_read_to_string = true;
    bool http_expect_cleared = false;
    int source = QORE_SOURCE_SOCKET;
    int authorized_tid = -1;
    bool bytes_consumed = false;

    DLLEXPORT void cleanup(ExceptionSink* xsink);
    DLLEXPORT void startCurrentOp(ExceptionSink* xsink);
    DLLEXPORT int setOutputBody(ExceptionSink* xsink);
    DLLEXPORT int handleChunkSize(ExceptionSink* xsink);
    DLLEXPORT int handleChunkData(ExceptionSink* xsink);
    DLLEXPORT int handleTrailer(ExceptionSink* xsink);
    DLLEXPORT virtual bool abortNeedsClose() const override;
};

class qore_socket_read_http_body_ops;

//! Non-blocking HTTP body reader — auto-selects Content-Length, chunked TE, or connection-close
/** This operation reads the body of an HTTP response based on transfer parameters
    extracted from the response headers. It encapsulates the entire body-reading
    state machine (Content-Length fixed reads, chunked transfer encoding with
    trailer support, and connection-close EOF reads) as a single reusable
    inner poll operation.

    @par Usage
    After SocketReadHttpHeaderPollOperation completes, extract the transfer
    parameters from the headers and create this operation:
    @code{.cpp}
    auto* body_op = new SocketReadHttpBodyPollOperation(xsink, sock,
        status_code, content_length, chunked, connection_close, is_head);
    @endcode

    @since %Qore 3.0
*/
class SocketReadHttpBodyPollOperation : public SocketPollOperationBase {
public:
    //! Body reading sub-states
    enum class BodyState {
        RECV_LENGTH,        //!< Reading fixed-length body (Content-Length)
        RECV_CHUNK_SIZE,    //!< Reading chunk size line
        RECV_CHUNK_DATA,    //!< Reading chunk payload + CRLF
        RECV_CHUNK_CRLF,    //!< Reading trailer lines after last chunk
        RECV_CLOSE,         //!< Reading until EOF (Connection: close)
        DONE                //!< Body reading complete
    };

    //! Creates the body reader
    /** @param xsink exception sink
        @param sock the socket (will be ref'd)
        @param status_code HTTP response status code (for no-body detection)
        @param content_length Content-Length value (-1 = not present)
        @param chunked true if Transfer-Encoding: chunked
        @param connection_close true if Connection: close
        @param is_head true if the request method was HEAD (no body)
    */
    DLLEXPORT SocketReadHttpBodyPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
            int status_code, int64_t content_length, bool chunked,
            bool connection_close, bool is_head);

    DLLEXPORT virtual ~SocketReadHttpBodyPollOperation();

    //! Dereferences the operation; cleans up socket ref and inner ops on last ref
    DLLEXPORT void deref(ExceptionSink* xsink) override;

    DLLEXPORT virtual bool goalReached() const override;

    DLLEXPORT virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLEXPORT virtual void abort(ExceptionSink* xsink) override;

    //! Returns the accumulated body data
    DLLEXPORT virtual QoreValue getOutput() const override;

protected:
    DLLEXPORT virtual const char* getStateImpl() const override;

private:
    QoreSocketObject* sock_obj;                     //!< ref'd socket
    SocketPollOperationBase* current_op = nullptr;   //!< ref'd inner op
    BinaryNode* body = nullptr;                      //!< accumulated body (ref'd)
    BodyState body_state;
    int64_t remaining = 0;                           //!< bytes remaining for Content-Length

    friend class qore_socket_read_http_body_ops;

    DLLEXPORT void cleanup(ExceptionSink* xsink);
    DLLEXPORT void releaseCurrentOp(ExceptionSink* xsink);

    // Sub-state handlers
    DLLEXPORT QoreHashNode* handleRecvLength(ExceptionSink* xsink);
    DLLEXPORT QoreHashNode* handleRecvChunkSize(ExceptionSink* xsink);
    DLLEXPORT QoreHashNode* handleRecvChunkData(ExceptionSink* xsink);
    DLLEXPORT QoreHashNode* handleRecvChunkCrlf(ExceptionSink* xsink);
    DLLEXPORT QoreHashNode* handleRecvClose(ExceptionSink* xsink);

    //! Create the initial inner op based on body mode
    DLLEXPORT void startBodyRead(ExceptionSink* xsink);
};

#endif // _QORE_SOCKETPOLLOPERATION_H
