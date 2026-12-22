/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollOperationValues.cpp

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

#include "qore/Qore.h"
#include "qore/QoreSandboxManager.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QC_HttpIdlePollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/SocketRecvHttpLinePollOperation.h"
#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/qore_socket_private.h"

#include <new>
#include <typeinfo>

namespace {
//! the deepest nesting of operations without objects of their own; the library nests them one level deep
constexpr int PollOperationMaxDepth = 8;

//! the nesting of the operations whose values the thread reads now
thread_local int poll_operation_depth = 0;

class PollOperationDepth {
public:
    PollOperationDepth() {
        ++poll_operation_depth;
    }

    ~PollOperationDepth() {
        --poll_operation_depth;
    }
};

//! returns true if an operation of exactly this type holds no Qore value but its socket and goal
/** Compared with the exact type: a class derived from one of these, also by a binary module, can hold values.  The
    hashes that some of them create are not read, as only the thread that runs the operation uses them: they hold only
    data received from the network.
*/
bool poll_operation_holds_socket_only(const std::type_info& t) {
    static const std::type_info* const types[] = {
        // the target, addresses and TLS state
        &typeid(SocketConnectPollOperation),
        &typeid(SocketUpgradeClientSslPollOperation),
        &typeid(SocketUpgradeServerSslPollOperation),
        &typeid(SocketShutdownSslPollOperation),
        // the data to send: a string or binary data
        &typeid(SocketSendPollOperation),
        &typeid(SocketSendToPollOperation),
        // the data received, and the pattern that ends it
        &typeid(SocketRecvPollOperation),
        &typeid(SocketRecvSomePollOperation),
        &typeid(SocketRecvDataPollOperation),
        &typeid(SocketRecvUntilBytesPollOperation),
        &typeid(SocketRecvHttpLinePollOperation),
        &typeid(SocketRecvFromPollOperation),
        // the message header received, as a hash of strings
        &typeid(SocketReadHttpHeaderPollOperation),
        &typeid(SocketReadHttpResponseHeaderPollOperation),
        // the body received, as a string or binary data, and trailers, as strings
        &typeid(SocketReadHttpChunkedBodyPollOperation),
        // the operation that it runs is one of the receive operations here, created by it for its own socket
        &typeid(SocketReadHttpBodyPollOperation),
        // the response, as a string or binary data, and the next request header received, as a hash of strings
        &typeid(SocketSendAndReadHeaderPollOperation),
        // only numbers, names and flags
        &typeid(SocketLingeringClosePollOperation),
        &typeid(SocketShutdownPollOperation),
        &typeid(SocketSetupPollOperation),
        &typeid(SocketDataAvailablePollOperation),
        &typeid(HttpIdlePollOperationPriv),
        // the request received or the response, as strings and binary data, and the session of the socket: the queues
        // and streams that code gives to an HTTP/2 or QUIC session with a Socket method belong to the socket, and the
        // visitor of Socket does not give them (see the design document)
        &typeid(SocketHttp2ServerPollOperation),
        &typeid(SocketHttp2SendResponsePollOperation),
        &typeid(SocketHttp2FlushPollOperation),
        &typeid(SocketQuicServerPollOperation),
        &typeid(SocketQuicSendResponsePollOperation),
    };
    for (const std::type_info* i : types) {
        if (*i == t) {
            return true;
        }
    }
    return false;
}

//! adds the values of an operation; \a inner: the operation has no object, whose members would hold its socket
int poll_operation_add_values(const SocketPollOperationBase* op, QoreListNode& values, bool inner) {
    if (poll_operation_depth >= PollOperationMaxDepth) {
        return -1;
    }
    PollOperationDepth depth;

    const QorePollOperationValues* v = dynamic_cast<const QorePollOperationValues*>(op);
    if (!v && !poll_operation_holds_socket_only(typeid(*op))) {
        return -1;
    }

    // the goal is a string
    const SocketPollOperationMembers* m = dynamic_cast<const SocketPollOperationMembers*>(op);
    QoreValue sock = m ? m->getReferencedPollMember("sock") : QoreValue();
    if (sock) {
        values.push(sock, nullptr);
    } else {
        // the values of the socket itself, as no object may give them; the object of an operation that has one can have
        // the socket as a member, which is then read twice
        const SocketPollSocketOperationBase* so = dynamic_cast<const SocketPollSocketOperationBase*>(op);
        QoreSocketObject* s = so ? qore_socket_poll_claim::getSocket(so) : nullptr;
        if (s) {
            ExceptionSink xs;
            ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
            ReferenceHolder<QoreListNode> l(qore_socket_check_values(s), &xs);
            if (!l) {
                return -1;
            }
            ConstListIterator i(*l);
            while (i.next()) {
                values.push(i.getReferencedValue(), nullptr);
            }
        } else if (inner) {
            return -1;
        }
    }
    return v ? v->getValuesForCheck(values) : 0;
}
}

QorePollOperationValueLock::QorePollOperationValueLock(QoreThreadLock& l) {
    if (qore_private_data_visit_waits()) {
        l.lock();
    } else if (l.trylock()) {
        qore_private_data_values_busy();
        return;
    }
    lock = &l;
}

void PollOperationStreamObject::release(ExceptionSink* xsink) {
    QoreObject* o;
    {
        AutoLocker al(l);
        o = obj;
        obj = nullptr;
    }
    if (o) {
        o->deref(xsink);
    }
}

int PollOperationStreamObject::getValuesForCheck(QoreListNode& values) const {
    if (!has_object) {
        return -1;
    }
    // a leaf lock, held only to copy or clear the pointer, so also a check that must not wait takes it
    AutoLocker al(l);
    if (obj) {
        values.push(obj->refSelf(), nullptr);
    }
    return 0;
}

int qore_poll_operation_add_inner_values(const SocketPollOperationBase* op, QoreListNode& values) {
    return poll_operation_add_values(op, values, true);
}

QoreListNode* qore_poll_operation_check_values(AbstractPrivateData* pd) {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    ReferenceHolder<QoreListNode> rv(&xs);
    try {
        rv = new QoreListNode(autoTypeInfo);
        if (!poll_operation_add_values(static_cast<SocketPollOperationBase*>(pd), **rv, false)) {
            return rv.release();
        }
    } catch (std::bad_alloc&) {
        // refused below
    }
    // the values read before the refusal are released with the walk, as its caller can hold a lock
    QoreDeclarationValuesForCheck::releaseAfterWalk(rv.release());
    return nullptr;
}
