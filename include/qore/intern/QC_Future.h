/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Future.h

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

#ifndef _QORE_CLASS_FUTURE_H
#define _QORE_CLASS_FUTURE_H

#include <qore/QoreFuture.h>
#include "qore/intern/QC_FutureImpl.h"

DLLEXPORT extern qore_classid_t CID_FUTURE;
DLLEXPORT extern QoreClass* QC_FUTURE;

DLLLOCAL QoreClass* initFutureClass(QoreNamespace& ns);

//! Block on any Qore @c Future object from C++, with timeout.
/** Used by sync code paths that need to wait synchronously on a Future
    returned from an async submission (e.g. the sync @c HTTPClient
    facade delegating to @c HttpClientIo via the composition pattern).

    Fast path: if @a future_obj is a @c FutureImpl (the default Promise
    backing), the C++ @ref QoreFuture::get() is called directly — no
    interpreter overhead.  Slow path: for custom Future subclasses
    (e.g. @c HttpCancellableFuture), the Qore-level
    @c Future::get(timeout) method is dispatched via @c evalMethod.

    @param future_obj the Qore Future object (must not be null)
    @param timeout_ms wait budget in milliseconds; 0 or negative means
        "wait indefinitely"
    @param xsink exception sink

    @return the resolved Future value on success; @c QoreValue() on
        timeout (raises @c FUTURE-TIMEOUT), cancellation (raises
        @c FUTURE-CANCELLED), or any exception propagated from the
        Future's @c setError() or @c setException() side

    @note The returned value is owned by the caller and must be
        dereferenced when no longer needed.

    @since %Qore 3.0
*/
DLLLOCAL QoreValue q_future_get_blocking(QoreObject* future_obj,
        int64 timeout_ms, ExceptionSink* xsink);

class HttpClientConnectionBase;

//! Gets the response of an HTTP request with a limit on the time in which none of its data is sent or received
/** Unlike the timeout of q_future_get_blocking(), the limit does not bound the time of the whole response: it starts
    again with all data of the request.  See HttpClientProgressWait.

    @param future_obj the future of the request, which the caller holds a reference to
    @param limit_ms the limit in milliseconds; none if it is not positive
    @param conn the connection of the request, which the caller holds a reference to
    @param xsink raises \c FUTURE-TIMEOUT when the limit has passed

    @return the result of the future
*/
DLLLOCAL QoreValue q_future_get_http_response(QoreObject* future_obj, int64 limit_ms, HttpClientConnectionBase* conn,
        ExceptionSink* xsink);

//! Renames a @c FUTURE-TIMEOUT exception raised by q_future_get_blocking() to the caller's own error code
/** A caller that blocks on a future to implement a timeout of its own must report the error code that its
    API documents, not the future's implementation-level code; otherwise code catching the documented error -
    and predicates that classify transport failures, such as \c QUnit::Test::isConnectionError() - will not
    recognize the timeout.

    Does nothing unless the top exception is @c FUTURE-TIMEOUT, so an unrelated exception is never renamed.

    @param xsink the sink holding the exception
    @param err the error code to use instead of @c FUTURE-TIMEOUT
    @param desc_prefix text prepended to the exception description

    @since %Qore 3.0
*/
DLLLOCAL void q_future_rename_timeout(ExceptionSink* xsink, const char* err, const char* desc_prefix);

//! Returns true if the value is a future that has been resolved with a value; does not wait
/** A future of a class of its own (not the class that @c Promise::getFuture() returns) is not looked at: false is
    returned for it, as for a pending or rejected future.

    @param future the future object

    @since %Qore 3.0
*/
DLLLOCAL bool q_future_has_value(const QoreValue& future);

#endif // _QORE_CLASS_FUTURE_H
