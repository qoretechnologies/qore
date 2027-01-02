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
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/BinaryInputStream.h"
#include "qore/intern/FileInputStream.h"
#include "qore/intern/QC_HttpIdlePollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QoreFuture.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/SocketRecvHttpLinePollOperation.h"
#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/StringInputStream.h"
#include "qore/intern/TransformInputStream.h"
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
        &qore_http_client_ssl_upgrade_type(),
        &typeid(SocketUpgradeServerSslPollOperation),
        &typeid(SocketShutdownSslPollOperation),
        // the data to send: a string or binary data
        &typeid(SocketSendPollOperation),
        &typeid(SocketSendToPollOperation),
        // the data received, and the pattern that ends it
        &typeid(SocketRecvPollOperation),
        &typeid(SocketRecvSomePollOperation),
        &typeid(SocketRecvDataPollOperation),
        &typeid(SocketRecvAvailablePollOperation),
        &typeid(QoreSocketObjectQuicStreamDataPollOperation),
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
        &typeid(QoreSocketReadHttpBodyPollOperation),
        // the response, as a string or binary data, and the next request header received, as a hash of strings
        &typeid(SocketSendAndReadHeaderPollOperation),
        // only numbers, names and flags
        &typeid(SocketLingeringClosePollOperation),
        &typeid(SocketShutdownWritePollOperation),
        &typeid(SocketSetupPollOperation),
        &typeid(SocketDataAvailablePollOperation),
        &typeid(HttpIdlePollOperationPriv),
        // the request received or the response, as strings and binary data, and the session of the socket: the queues
        // and streams that code gives to an HTTP/2 or QUIC session with a Socket method belong to the socket, whose
        // visitor judges them (qore_socket_private::getValuesForCheck(), qore#9742)
        &typeid(SocketHttp2ServerPollOperation),
        &typeid(SocketHttp2SendResponsePollOperation),
        &typeid(SocketHttp2FlushPollOperation),
        &typeid(SocketQuicServerPollOperation),
        &typeid(SocketQuicSendResponsePollOperation),
        // the client side of an HTTP/2 or QUIC connection: the responses received, as hashes of strings and binary data,
        // the certificate and key of the client, and the error of a connection attempt, whose argument is made by the
        // library; the session of the socket as above
        &typeid(SocketHttp2ClientMultiplexPollOperation),
        &typeid(SocketQuicClientPollOperation),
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

//! adds the list that the visitor of a class returned, which the walk reads as any list; -1 if it refused its object
int async_action_add_list(QoreListNode* l, QoreListNode& values) {
    if (!l) {
        return -1;
    }
    values.push(l, nullptr);
    return 0;
}

//! adds the contents of a queue, which can be held without its object, and the object of a notifier
/** With the lock of the action held, under which the action pushes to the queue as well: the queue's lock is a leaf lock
*/
int async_action_add_queue(Queue* queue, QoreObject* notifier_obj, QoreListNode& values) {
    if (notifier_obj) {
        values.push(notifier_obj->refSelf(), nullptr);
    }
    return queue ? async_action_add_list(qore_queue_check_values(queue), values) : 0;
}

//! adds the values of an action to which the caller or its holder has a reference
int async_action_add_values(const AbstractAsyncAction* action, QoreListNode& values) {
    // only the C++ code of HTTPClient gives an action an event sink, whose values are not known here
    if (action->getEventSink()) {
        return -1;
    }
    const QoreAsyncActionValues* v = dynamic_cast<const QoreAsyncActionValues*>(action);
    return v ? v->getValuesForCheck(values) : -1;
}
}

int ObjectPromiseAction::getValuesForCheck(QoreListNode& values) const {
    // both are set until the last reference to the action is released.  The promise is read as well as its object, whose
    // private data is gone when the object was deleted
    values.push(object->refSelf(), nullptr);
    return async_action_add_list(qore_promise_check_values(promise), values);
}

int ObjectPromiseNotifierAction::getValuesForCheck(QoreListNode& values) const {
    // the action of the notifier holds nothing else
    return promise_action->getValuesForCheck(values);
}

int ChannelAction::getValuesForCheck(QoreListNode& values) const {
    QoreMutexValueLock l(mtx);
    if (!l) {
        return -1;
    }
    if (notifier_obj) {
        values.push(notifier_obj->refSelf(), nullptr);
    }
    // the locks of the parser, the queue and the channel are taken with the lock of this action held, as execute() does
    if (sse_state && async_action_add_values(sse_state, values)) {
        return -1;
    }
    if (frame_state && async_action_add_queue(frame_state->getMsgQueue(), nullptr, values)) {
        return -1;
    }
    return channel ? channel->getValuesForCheck(values) : 0;
}

int SseAction::getValuesForCheck(QoreListNode& values) const {
    QoreMutexValueLock l(mtx);
    return l ? async_action_add_queue(queue, notifier_obj, values) : -1;
}

int EventStreamAction::getValuesForCheck(QoreListNode& values) const {
    QoreMutexValueLock l(mtx);
    return l ? async_action_add_queue(queue, notifier_obj, values) : -1;
}

QoreAsyncActionCheckRefs::~QoreAsyncActionCheckRefs() {
    for (AbstractAsyncAction* a : actions) {
        qore_async_action_deref_off_thread(a);
    }
}

void QoreAsyncActionCheckRefs::add(AbstractAsyncAction* action) {
    if (action) {
        actions.push_back(action);
        action->ref();
    }
}

int QoreAsyncActionCheckRefs::getValuesForCheck(QoreListNode& values) const {
    for (const AbstractAsyncAction* a : actions) {
        if (async_action_add_values(a, values)) {
            return -1;
        }
    }
    return 0;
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

QoreMutexValueLock::QoreMutexValueLock(std::mutex& m) : lock(m, std::defer_lock) {
    if (qore_private_data_visit_waits()) {
        lock.lock();
    } else if (!lock.try_lock()) {
        qore_private_data_values_busy();
    }
}

bool qore_input_stream_holds_no_values(const InputStream* is) {
    // a stream that reads another one through a transform, whose class is final, holds what the other one holds
    while (typeid(*is) == typeid(TransformInputStream)) {
        is = static_cast<const TransformInputStream*>(is)->getInputStream();
    }
    const std::type_info& t = typeid(*is);
    return t == typeid(StringInputStream) || t == typeid(BinaryInputStream) || t == typeid(FileInputStream);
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
