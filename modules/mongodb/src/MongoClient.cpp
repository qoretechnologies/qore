/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    MongoClient.cpp

    Qore mongodb module - MongoClient class implementation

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

#include "QC_MongoClient.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <vector>

// CID_MONGOCLIENT and QC_MONGOCLIENT are defined in QC_MongoClient.cpp (generated from .qpp)

#ifdef DEBUG
namespace {
//! the handles of the module's objects, for the module's tests (qoretechnologies/qore#9278); the lock and the log are
//! never destroyed: a destructor of an object of the module can run in code run at exit (qore#8450)
QoreNeverDestroyed<QoreThreadLock> dbg_handles_m_storage;
QoreThreadLock& dbg_handles_m = dbg_handles_m_storage.value;
int dbg_handles[4] = {0, 0, 0, 0};
QoreNeverDestroyed<std::vector<int>> dbg_destructions_storage;
std::vector<int>& dbg_destructions = dbg_destructions_storage.value;
const char* dbg_handle_names[4] = {"client", "database", "collection", "cursor"};
}

void qore_mongo_dbg_handle(qore_mongo_dbg_handle_e kind, bool created) {
    AutoLocker al(dbg_handles_m);
    if (created) {
        ++dbg_handles[kind];
    } else {
        assert(dbg_handles[kind] > 0);
        --dbg_handles[kind];
        dbg_destructions.push_back(kind);
    }
}

namespace {
//! the allocations still to fail, and those to skip before them (qore_mongo_dbg_fail_object_allocations()), under
//! dbg_handles_m
int dbg_fail_objects = 0;
int dbg_skip_objects = 0;
}

void qore_mongo_dbg_fail_object_allocations(int n, int skip) {
    AutoLocker al(dbg_handles_m);
    dbg_fail_objects = n > 0 ? n : 0;
    dbg_skip_objects = skip > 0 ? skip : 0;
}

bool qore_mongo_dbg_object_allocation_fails() {
    AutoLocker al(dbg_handles_m);
    if (!dbg_fail_objects) {
        return false;
    }
    if (dbg_skip_objects) {
        --dbg_skip_objects;
        return false;
    }
    --dbg_fail_objects;
    return true;
}

QoreHashNode* qore_mongo_dbg_live_handles() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    AutoLocker al(dbg_handles_m);
    for (int i = 0; i < 4; ++i) {
        rv->setKeyValue(dbg_handle_names[i], dbg_handles[i], nullptr);
    }
    return rv.release();
}

QoreListNode* qore_mongo_dbg_take_destructions() {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), nullptr);
    AutoLocker al(dbg_handles_m);
    for (int kind : dbg_destructions) {
        rv->push(new QoreStringNode(dbg_handle_names[kind]), nullptr);
    }
    dbg_destructions.clear();
    return rv.release();
}
#endif
