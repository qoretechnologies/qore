/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerAppenderQueue.cpp LoggerAppenderQueue class definition */
/*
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

#include "qore_logger.h"
#include "QoreLoggerAppenderQueue.h"
#include "QC_LoggerAppender.h"
#include "qore/intern/ql_misc.h"

//! the error that the Queue of a deleted LoggerAppenderQueue object raises (qore#7881)
const char* LoggerQueueDeletedErr = "LOGGER-QUEUE-DELETED";

//! returns true if the exception is that of the Queue of a deleted LoggerAppenderQueue object
static bool isQueueDeletedError(ExceptionSink& xsink) {
    const QoreValue v = xsink.getExceptionErr();
    if (v.getType() != NT_STRING) {
        return false;
    }
    QoreStringValueHelper err(v);
    return !strcmp(err->c_str(), LoggerQueueDeletedErr);
}

//! Adds appender event with optional timeout for backpressure
bool QoreLoggerAppenderQueue::push(ExceptionSink* xsink, const QoreObject* appender, int64 type,
        const QoreValue params, int64 timeout_ms) {
    // a queue whose object was destroyed is processed by nobody (qore#7881)
    if (isClosed()) {
        return false;
    }

    // Calculate byte size of params for memory tracking
    int64 param_size = q_get_value_byte_size(params, xsink);
    if (*xsink) {
        return false;
    }

    // Check memory limit if set
    if (max_bytes > 0) {
        AutoLocker al(byte_lock);

        // Wait for space if blocking
        // Note: Always allow an entry when queue is empty to prevent deadlock with oversized entries
        if (timeout_ms >= 0) {
            while (current_bytes.load() + param_size > max_bytes && current_bytes.load() > 0 && !isClosed()) {
                if (timeout_ms == 0) {
                    // Block indefinitely
                    byte_cond.wait(byte_lock);
                } else {
                    // Wait with timeout
                    int rc = byte_cond.wait(byte_lock, timeout_ms);
                    if (rc == ETIMEDOUT) {
                        xsink->raiseException("QUEUE-TIMEOUT", "timeout exceeded waiting for queue space");
                        return false;
                    }
                }
            }
        } else {
            // Negative timeout = drop immediately if full (but always allow if queue is empty)
            if (current_bytes.load() + param_size > max_bytes && current_bytes.load() > 0) {
                return false;
            }
        }

        // the queue was closed while this producer waited for space (qore#7881)
        if (isClosed()) {
            return false;
        }
        current_bytes += param_size;
    }

    // Create and push event hash
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    h->setKeyValue("appender", appender->refSelf(), nullptr);
    h->setKeyValue("type", type, nullptr);
    h->setKeyValue("params", params.refSelf(), nullptr);
    h->setKeyValue("_size", param_size, nullptr);  // Store size for byte tracking
    q.push(xsink, qobj, h.release());
    // the queue was closed while the event was pushed: refused like a closed queue (qore#7881)
    if (*xsink && isClosed() && isQueueDeletedError(*xsink)) {
        xsink->clear();
        if (max_bytes > 0) {
            AutoLocker al(byte_lock);
            current_bytes -= param_size;
            byte_cond.broadcast();
        }
        return false;
    }

    // Roll back current_bytes if push failed
    if (*xsink && max_bytes > 0) {
        AutoLocker al(byte_lock);
        current_bytes -= param_size;
        byte_cond.broadcast();  // Wake any waiting producers
    }

    return !*xsink;
}

void QoreLoggerAppenderQueue::reduceBytes(int64 bytes) {
    if (max_bytes > 0) {
        AutoLocker al(byte_lock);
        current_bytes -= bytes;
        byte_cond.broadcast();  // Wake any waiting producers
    }
}

void QoreLoggerAppenderQueue::process(int64 ms, ExceptionSink* xsink) {
    while (true) {
        ReferenceHolder<QoreHashNode> rec(getEvent(ms, xsink), xsink);
        if (!rec) {
            break;
        }

        QoreValue appender = rec->getKeyValue("appender", xsink);
        assert(!*xsink);
        assert(appender.getType() == NT_OBJECT);
        // check if processEvent() method is builtin
        QoreObject* app = appender.get<QoreObject>();
        const QoreValue type = rec->getKeyValue("type");
        assert(type.getType() == NT_INT);
        const QoreValue params = rec->getKeyValue("params");
        {
            // make optimized call if possible
            const QoreMethod* m = app->getClass()->findMethod("processEvent");
            assert(m);
            if (m->isBuiltin()) {
                ReferenceHolder<QoreLoggerAppender> aholder(
                    app->tryGetReferencedPrivateData<QoreLoggerAppender>(CID_LOGGERAPPENDER, xsink), xsink
                );
                if (aholder) {
                    aholder->processEvent((int)type.getAsBigInt(), params, xsink);
                    continue;
                }
            }
        }

        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        args->push(type.getAsBigInt(), xsink);
        args->push(params.refSelf(), xsink);
        app->evalMethod("processEvent", *args, xsink).discard(xsink);
    }
}

QoreHashNode* QoreLoggerAppenderQueue::getEvent(int64 ms, ExceptionSink* xsink) {
    if (!q.size() && !ms) {
        return nullptr;
    }
    ValueHolder h(xsink);
    if (!ms) {
        h = q.shift(xsink, qobj, -1);
    } else if (ms > 0) {
        h = q.shift(xsink, qobj, (int)ms);
    } else {
        h = q.shift(xsink, qobj);
    }
    if (*xsink) {
        const QoreValue v = xsink->getExceptionErr();
        QoreStringValueHelper err(v);
        // a queue whose object was deleted has no more events (qore#7881)
        if (v.getType() == NT_STRING && (!strcmp(err->c_str(), "QUEUE-TIMEOUT")
                || (isClosed() && !strcmp(err->c_str(), LoggerQueueDeletedErr)))) {
            xsink->clear();
        }
        return nullptr;
    }
    QoreHashNode* rv = h.releaseAs<QoreHashNode>();
    // Reduce byte counter for memory-based backpressure tracking
    // This must be done here (not just in process()) because subclasses like
    // LoggerAppenderQueueThreadPool override process() and call getEvent() directly
    if (rv) {
        QoreValue size_val = rv->getKeyValue("_size");
        if (size_val.getType() == NT_INT) {
            reduceBytes(size_val.getAsBigInt());
        }
    }
    return rv;
}

QoreListNode* QoreLoggerAppenderQueue::getValuesForCheck() {
    // the queue object is set when the object is created and is the q internal member too (qore#7848)
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        if (qobj) {
            rv->push(qobj->objectRefSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_logger_appender_queue_check_values(AbstractPrivateData* pd) {
    return static_cast<QoreLoggerAppenderQueue*>(pd)->getValuesForCheck();
}

void QoreLoggerAppenderQueue::destructor(ExceptionSink* xsink) {
    // the Queue is the q internal member, which is released after the destructor: the reference is taken over first
    // (qore#7881)
    if (!owns_qobj) {
        qobj->ref();
        owns_qobj = true;
    }
    closed.store(true, std::memory_order_release);
    {
        AutoLocker al(byte_lock);
        byte_cond.broadcast();
    }
    // the Queue is closed under its own lock: its events are discarded, its waiting consumers and producers are woken,
    // and later pushes fail, so that no event is left in it that nobody processes (its cycle through the appender,
    // whose private data references this one, could no longer be collected)
    SimpleRefHolder<QoreStringNode> desc(new QoreStringNode("the LoggerAppenderQueue object has been deleted"));
    q.setError(LoggerQueueDeletedErr, *desc, qobj, xsink);
    current_bytes = 0;
}
