/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_HttpClientPingPollOperationBase.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_CLASS_HTTPCLIENTPINGPOLLOPERATIONBASE_H

#define _QORE_CLASS_HTTPCLIENTPINGPOLLOPERATIONBASE_H

#include "qore/SocketPollOperationBase.h"
#include "qore/ReferenceHolder.h"
#include "qore/QoreThreadLock.h"
#include "qore/intern/QorePollOperationValues.h"

#include <atomic>
#include <string>

//! C++ base for HTTP client ping/verify poll operations
/** This single class handles WebSocket ping, SSE connect verification, and
    generic HTTP ping operations. It wraps an inner poll operation (from
    HTTPClient.startPollSendRecv) and validates the response when it completes.

    Configuration via constructor parameters:
    - Status code range (e.g. 101-101 for WebSocket, 200-299 for HTTP)
    - Optional header name + prefix validation (e.g. Content-Type: text/event-stream)
    - Optional WebSocket Sec-WebSocket-Accept key validation

    The inner operation handles the entire HTTP request/response lifecycle
    (connect, optional SSL, send request, read response). This outer class
    just delegates continuePoll() to the inner op and validates the response
    when it completes.

    @since %Qore 3.0
*/
class HttpClientPingPollOperationPriv : public SocketPollOperationBase, public QorePollOperationValues {
public:
    //! Creates the ping/verify poll operation
    /** @param self the QoreObject wrapping this private data
        @param inner_op the inner poll operation (from HTTPClient.startPollSendRecv); already ref'd by caller
        @param inner_obj the QoreObject wrapping inner_op; already ref'd by caller
        @param expected_status_lo lowest acceptable HTTP status code (inclusive)
        @param expected_status_hi highest acceptable HTTP status code (inclusive)
        @param err_code Qore exception error code for validation failures
        @param validate_header_name optional response header name to validate (lowercase)
        @param validate_header_prefix optional required prefix for the header value
        @param ws_key optional WebSocket key for Sec-WebSocket-Accept validation
    */
    DLLLOCAL HttpClientPingPollOperationPriv(QoreObject* self,
        SocketPollOperationBase* inner_op, QoreObject* inner_obj,
        int expected_status_lo, int expected_status_hi,
        const char* err_code,
        const char* validate_header_name = nullptr,
        const char* validate_header_prefix = nullptr,
        const char* ws_key = nullptr);

    DLLLOCAL virtual ~HttpClientPingPollOperationPriv();

    // --- SocketPollOperationBase overrides ---

    DLLLOCAL bool goalReached() const override {
        return goal_reached.load(std::memory_order_acquire);
    }

    DLLLOCAL bool needsWorkerDispatch() const override;

    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL void abort(ExceptionSink* xsink) override;
    DLLLOCAL QoreValue getOutput() const override;

    // --- Accessors ---

    //! Returns true if the operation was closed or aborted; can be called from any thread
    DLLLOCAL bool isClosed() const {
        return closed.load(std::memory_order_acquire);
    }

    //! Returns true if an error was recorded; can be called from any thread (reads @ref has_error, without a lock)
    DLLLOCAL bool hasError() const;

    //! Returns the recorded error with a new reference, or nullptr if none was recorded; can be called from any thread
    /** Read under @ref error_lock, which the writer holds while it stores the complete error hash, so the hash is
        returned complete and safely published to the calling thread
    */
    DLLLOCAL QoreHashNode* getErrorInfo() const;

    DLLLOCAL void cleanup(ExceptionSink* xsink);

    //! Gives the values that the operation holds to the registration checks (qore#9868)
    /** Can be called from any thread; it never waits for the I/O thread, which holds the locks taken here only to change
        what they protect
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

    //! Releases the operation's state (cleanup()) with its last reference
    /** An async I/O controller that holds the operation can still continue it after the destructor of its object
        (issue #6464)
    */
    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            cleanup(xsink);
            delete this;
        }
    }

    //! Releases the operation's state (cleanup()) with its last reference, without a caller's exception sink
    DLLLOCAL void deref() override {
        if (ROdereference()) {
            ExceptionSink xsink;
            cleanup(&xsink);
            delete this;
        }
    }

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! The inner poll operation and its object, taken with references of their own for one use
    /** Taken under @ref inner_lock; cleanup() releases the operation's references while other threads can use it
        (the thread driving the operation, or a thread reading its state or aborting it), which keep it until they are
        done.  The last references of the inner operation and its object can therefore be released by the thread that
        holds the InnerRef (for example the I/O thread that drives the operation), and their teardown then runs on
        that thread
    */
    class InnerRef {
    public:
        DLLLOCAL InnerRef(const HttpClientPingPollOperationPriv& op);
        DLLLOCAL ~InnerRef();

        DLLLOCAL explicit operator bool() const {
            return inner_op != nullptr;
        }

        DLLLOCAL SocketPollOperationBase* operator->() const {
            return inner_op;
        }

    private:
        SocketPollOperationBase* inner_op = nullptr;
        QoreObject* inner_obj = nullptr;

        DLLLOCAL InnerRef(const InnerRef&) = delete;
        DLLLOCAL InnerRef& operator=(const InnerRef&) = delete;
    };

    //! Protects @ref inner_op and @ref inner_obj, which cleanup() releases while other threads can use them
    /** A leaf lock: no other lock is taken and no Qore code runs while it is held
    */
    mutable QoreThreadLock inner_lock;

    //! The inner poll operation (ref'd); protected by @ref inner_lock
    SocketPollOperationBase* inner_op;

    //! QoreObject wrapper for inner_op (ref'd, keeps inner_op alive); protected by @ref inner_lock
    QoreObject* inner_obj;

    //! Whether the operation has completed (success or failure)
    /** The flags are set by the thread that drives the operation (or by abort()) and read by any thread: they are
        stored with release and loaded with acquire ordering, so a thread that sees a flag set also sees what was
        written before it: setError() stores the error before it sets @ref completed and @ref closed, and
        continuePoll() stores the output before it sets @ref goal_reached and @ref completed
    */
    std::atomic<bool> completed{false};

    //! Whether the goal has been reached (response validated successfully)
    std::atomic<bool> goal_reached{false};

    //! Whether the operation has been closed/aborted
    std::atomic<bool> closed{false};

    // --- Validation configuration ---

    //! Lowest acceptable HTTP status code (inclusive)
    int expected_status_lo;

    //! Highest acceptable HTTP status code (inclusive)
    int expected_status_hi;

    //! Qore exception error code for validation failures
    std::string err_code;

    //! Optional response header name to validate (lowercase, empty = no check)
    std::string validate_header_name;

    //! Optional required prefix for the validated header value
    std::string validate_header_prefix;

    //! Pre-computed expected Sec-WebSocket-Accept value (empty = no WS check)
    std::string expected_ws_accept;

    // --- Output ---

    //! Response output hash (ref'd or nullptr); stored complete under @ref error_lock, which getOutput() takes
    QoreHashNode* output = nullptr;

    //! Protects @ref error_info and @ref output, which the thread driving the operation records and any thread reads
    /** A leaf lock: no other lock is taken and no Qore code runs while it is held
    */
    mutable QoreThreadLock error_lock;

    //! Error info hash (ref'd or nullptr); protected by @ref error_lock
    QoreHashNode* error_info = nullptr;
    //! Set (release) when @ref error_info is stored, under the lock that protects it; read (acquire) without a lock
    //! by hasError()
    std::atomic<bool> has_error{false};

    //! Validates the HTTP response and sets goal_reached or error
    /** @param out the response output, held by the caller
    */
    DLLLOCAL void validateResponse(const QoreHashNode* out, ExceptionSink* xsink);

    //! Sets error state with the configured error code
    DLLLOCAL void setError(const char* desc, ExceptionSink* xsink);
};

DLLLOCAL QoreClass* initHttpClientPingPollOperationBaseClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_HTTPCLIENTPINGPOLLOPERATIONBASE_H
