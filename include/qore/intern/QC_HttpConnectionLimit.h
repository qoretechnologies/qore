/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_HttpConnectionLimit.h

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

#ifndef _QORE_INTERN_QC_HTTPCONNECTIONLIMIT_H
#define _QORE_INTERN_QC_HTTPCONNECTIONLIMIT_H

#include <qore/Qore.h>
#include "qore/intern/HttpConnectionLimit.h"

#include <memory>
#include <utility>

DLLLOCAL extern qore_classid_t CID_HTTPCONNECTIONSLOT;
DLLLOCAL extern QoreClass* QC_HTTPCONNECTIONSLOT;

DLLLOCAL extern qore_classid_t CID_HTTPCONNECTIONLIMIT;
DLLLOCAL extern QoreClass* QC_HTTPCONNECTIONLIMIT;

DLLLOCAL QoreClass* initHttpConnectionSlotClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initHttpConnectionLimitClass(QoreNamespace& ns);

//! Internal Qore wrapper for an HttpConnectionSlot RAII token
class QoreHttpConnectionSlot : public AbstractPrivateData {
public:
    DLLLOCAL explicit QoreHttpConnectionSlot(HttpConnectionSlot&& slot) noexcept
        : slot_(std::move(slot)) {
    }

    DLLLOCAL bool release() noexcept {
        return slot_.release();
    }

    DLLLOCAL bool isActive() const noexcept {
        return static_cast<bool>(slot_);
    }

private:
    HttpConnectionSlot slot_;
};

//! Internal Qore wrapper for a shared HttpConnectionLimit counter
class QoreHttpConnectionLimit : public AbstractPrivateData {
public:
    DLLLOCAL explicit QoreHttpConnectionLimit(std::shared_ptr<HttpConnectionLimit> limit) noexcept
        : limit_(std::move(limit)) {
    }

    DLLLOCAL const std::shared_ptr<HttpConnectionLimit>& get() const noexcept {
        return limit_;
    }

private:
    std::shared_ptr<HttpConnectionLimit> limit_;
};

//! Creates an HttpConnectionLimit QoreObject directly (used by internal/debug code only)
DLLLOCAL QoreObject* qore_create_http_connection_limit_object(int64 max_connections, ExceptionSink* xsink);

#endif // _QORE_INTERN_QC_HTTPCONNECTIONLIMIT_H
