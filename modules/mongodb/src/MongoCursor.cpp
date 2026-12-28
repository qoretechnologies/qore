/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    MongoCursor.cpp

    Qore mongodb module - MongoCursor class implementation

    Copyright (C) 2025 Qore Technologies, s.r.o.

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
*/

#include "QC_MongoCursor.h"
#include "bson_conversion.h"

// CID_MONGOCURSOR and QC_MONGOCURSOR are defined in QC_MongoCursor.cpp (generated from .qpp)

QoreHashNode* QoreMongoCursor::next(ExceptionSink* xsink) {
    // every call of the driver holds the client's lock, also against close() in another thread
    // (qoretechnologies/qore#9298)
    QoreMongoDriverCall driver_call(driverLock(), xsink);
    if (!driver_call) {
        return nullptr;
    }
#ifdef DEBUG
    // the cursor's documents and errors are converted under the lock (see qore_mongo_dbg_cursor_conversions)
    QoreMongoDbgCursorConversion dbg_cursor_conversion;
#endif
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(mask.get());
    if (!cursor) {
        xsink->raiseException("MONGODB-CURSOR-ERROR", "the cursor is closed");
        return nullptr;
    }

    // the document is held by the driver's cursor, so it is converted under the lock: the conversion only creates
    // values (and releases none but those that it created, on an error), so no Qore code runs (see
    // QoreMongoClientLock; qoretechnologies/qore#9298)
    const bson_t* doc;
    if (!mongoc_cursor_next(cursor, &doc)) {
        bson_error_t error;
        if (mongoc_cursor_error(cursor, &error)) {
            mask->raise(xsink, "MONGODB-CURSOR-ERROR", "cursor error", error);
        }
        return nullptr;
    }

    return bson_to_qore_hash(doc, xsink);
}

bool QoreMongoCursor::more(ExceptionSink* xsink) const {
    // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
    QoreMongoDriverCall driver_call(driverLock(), xsink);
    if (!driver_call) {
        return false;
    }
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(mask.get());
    if (!cursor) {
        return false;
    }

    return mongoc_cursor_more(cursor);
}

QoreListNode* QoreMongoCursor::toList(ExceptionSink* xsink, int64 max_bytes) {
    // every call of the driver holds the client's lock, also against close() in another thread
    // (qoretechnologies/qore#9298)
    QoreMongoDriverCall driver_call(driverLock(), xsink);
    if (!driver_call) {
        return nullptr;
    }
#ifdef DEBUG
    // the cursor's documents and errors are converted under the lock (see qore_mongo_dbg_cursor_conversions)
    QoreMongoDbgCursorConversion dbg_cursor_conversion;
#endif
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(mask.get());
    if (!cursor) {
        xsink->raiseException("MONGODB-CURSOR-ERROR", "the cursor is closed");
        return nullptr;
    }

    // the documents are held by the driver's cursor, so they are converted under the lock, to new values only (see
    // next())
    ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);

    const bson_t* doc;
    int64 remaining = max_bytes;
    while (mongoc_cursor_next(cursor, &doc)) {
        // Count the original BSON before allocating a Qore record. Never return a partial list.
        if (max_bytes > 0) {
            if (doc->len > remaining) {
                xsink->raiseException("MONGODB-RESULT-LIMIT",
                    "query result exceeds max_result_bytes (%lld BSON bytes)",
                    static_cast<long long>(max_bytes));
                return nullptr;
            }
            remaining -= doc->len;
        }
        QoreHashNode* h = bson_to_qore_hash(doc, xsink);
        if (*xsink) {
            return nullptr;
        }
        list->push(h, xsink);
    }

    bson_error_t error;
    if (mongoc_cursor_error(cursor, &error)) {
        mask->raise(xsink, "MONGODB-CURSOR-ERROR", "cursor error", error);
        return nullptr;
    }

    return list.release();
}
