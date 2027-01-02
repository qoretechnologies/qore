/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxMemory.cpp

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

// Sandbox memory accounting: see "Phase 4: memory" in design/sandbox-resource-limits.md

#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/BinaryOutputStream.h"
#include "qore/intern/StringOutputStream.h"
#include "qore/intern/TransformOutputStream.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/qore_thread_intern.h"

#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>

thread_local constinit QoreSandboxMemTls qore_sb_mem = {nullptr, 0};

//! the most a thread borrows beyond what it needs when it refills its balance
static constexpr int64_t QORE_SB_CHUNK = 256 * 1024;

QoreSandboxCharge::~QoreSandboxCharge() {
    for (QoreSandboxMemoryAccount* account : accounts) {
        account->deref();
    }
}

QoreSandboxMemoryAccount* QoreSandboxCharge::add(int64_t n) {
    assert(n > 0);
    state.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
    QoreSandboxMemoryAccount* over = nullptr;
    for (QoreSandboxMemoryAccount* account : accounts) {
        // in one order with a change of the limit (QoreSandboxManager::setMemoryLimit()): this thread sees the new
        // limit, or the thread that sets it sees this use
        int64_t used = account->used.fetch_add(n, std::memory_order_seq_cst) + n;
        int64_t limit = account->limit.load(std::memory_order_seq_cst);
        if (!over && limit > 0 && used > limit) {
            over = account;
        }
    }
    return over;
}

void QoreSandboxCharge::sub(int64_t n) {
    assert(n > 0);
    for (QoreSandboxMemoryAccount* account : accounts) {
        account->used.fetch_sub(n, std::memory_order_relaxed);
    }
    // last: the charge can be deleted here
    if (state.fetch_sub(static_cast<uint64_t>(n), std::memory_order_acq_rel) == static_cast<uint64_t>(n)) {
        delete this;
    }
}

uint64_t QoreSandboxMemoryAccount::nextMask() {
    static std::atomic<unsigned> count{0};
    return 1ull << (count.fetch_add(1, std::memory_order_relaxed) & 63);
}

QoreSandboxMemoryAccount* QoreSandboxCharge::findOverLimit() const {
    for (QoreSandboxMemoryAccount* account : accounts) {
        if (account->isOverLimit()) {
            return account;
        }
    }
    return nullptr;
}

bool QoreSandboxCharge::cleanupAllows(int64_t n) {
    int64_t bytes = static_cast<int64_t>(state.load(std::memory_order_relaxed) & (HOLD - 1));
    int64_t most = cleanup_limit.load(std::memory_order_relaxed);
    if (!most) {
        // a request before an allocation, which may never be made, starts nothing: what the cleanups may use is
        // counted from the bytes in use when a limit is exceeded
        if (!findOverLimit()) {
            return n <= QORE_SANDBOX_CLEANUP_BYTES;
        }
        int64_t start = bytes + QORE_SANDBOX_CLEANUP_BYTES;
        // another thread of the call can have set it meanwhile, which is then returned in most
        if (cleanup_limit.compare_exchange_strong(most, start, std::memory_order_relaxed)) {
            most = start;
        }
    }
    return n <= most - bytes;
}

bool QoreSandboxCharge::takePassOn() {
    bool rv = false;
    for (QoreSandboxMemoryAccount* account : accounts) {
        if (!account->isOverLimit()) {
            account->resetPassOn();
        } else if (account->takePassOn()) {
            rv = true;
        }
    }
    return rv;
}

int64_t QoreSandboxCharge::remaining() const {
    int64_t rv = INT64_MAX;
    for (const QoreSandboxMemoryAccount* account : accounts) {
        int64_t limit = account->limit.load(std::memory_order_relaxed);
        if (limit > 0) {
            int64_t left = limit - account->used.load(std::memory_order_relaxed);
            if (left < rv) {
                rv = left < 0 ? 0 : left;
            }
        }
    }
    return rv;
}

/** Without a lock: the charge is made by an allocation, which can happen while the thread holds the thread list's
    lock (qore#9440)
*/
void qore_sb_flag_over_limit() {
    int tid = q_gettid();
    if (tid > 0 && tid < MAX_QORE_THREADS) {
        thread_list.requestSandboxLimitSelf(tid);
    }
}

void qore_sb_recheck_intern() {
    if (qore_sb_mem.charge->findOverLimit()) {
        // what the thread has borrowed and not used is taken off when the limit is checked (qore_sb_find_over_limit())
        qore_sb_flag_over_limit();
    }
}

void qore_sb_charge_slow(QoreSandboxCharge* charge, int64_t n) {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (charge != t.charge) {
        // storage charged to another call (or by a thread outside any call): charged directly; the thread is only
        // stopped if it runs a call with a limit that is now exceeded
        if (charge->add(n) && t.charge && t.charge->findOverLimit()) {
            qore_sb_flag_over_limit();
        }
        return;
    }
    // borrow what is missing plus a chunk; near a limit the chunk shrinks, so that what threads have borrowed and not
    // used stays a small part of the limit
    assert(t.balance < n);
    int64_t chunk = QORE_SB_CHUNK;
    int64_t left = charge->remaining();
    if (left != INT64_MAX && left / 8 < chunk) {
        chunk = left / 8;
    }
    int64_t want = n - t.balance + chunk;
    QoreSandboxMemoryAccount* over = charge->add(want);
    t.balance += want - n;
    // the allocation is made in any case: the thread is stopped at its next cancellation point
    if (over) {
        qore_sb_flag_over_limit();
    }
}

void qore_sb_release_slow(QoreSandboxCharge* charge, int64_t n) {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (charge != t.charge) {
        charge->sub(n);
        return;
    }
    // keep a chunk, return the rest; the charge is referenced by the call, so this cannot delete it
    t.balance += n;
    int64_t excess = t.balance - QORE_SB_CHUNK;
    if (excess > 0) {
        t.balance -= excess;
        charge->sub(excess);
    }
}

QoreSandboxCharge* qore_sb_set_charge(QoreSandboxCharge* charge) {
    QoreSandboxMemTls& t = qore_sb_mem;
    QoreSandboxCharge* prev = t.charge;
    if (prev && t.balance) {
        // prev is referenced by the call that made it current, so this cannot delete it
        prev->sub(t.balance);
    }
    t.balance = 0;
    t.charge = charge;
    // for the threads that find a limit exceeded (qore_sb_pass_on_over_limit())
    thread_list.setSandboxAccounts(q_gettid(), charge ? charge->getMask() : 0);
    return prev;
}

QoreSandboxMemoryAccount* qore_sb_find_over_limit() {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (!t.charge) {
        return nullptr;
    }
    // the bytes the thread has borrowed but not used are not in use
    if (t.balance) {
        t.charge->sub(t.balance);
        t.balance = 0;
    }
    QoreSandboxMemoryAccount* over = t.charge->findOverLimit();
    if (!over) {
        t.charge->endCleanup();
    }
    return over;
}

bool qore_sb_cleanup_allows() {
    QoreSandboxMemTls& t = qore_sb_mem;
    assert(t.charge);
    if (!t.charge->cleanupAllows(-t.balance)) {
        // the limit is reported or noted now, which passes it on
        return false;
    }
    qore_sb_pass_on_new_over_limit();
    return true;
}

void qore_sb_pass_on_new_over_limit() {
    if (qore_sb_mem.charge && qore_sb_mem.charge->takePassOn()) {
        qore_sb_pass_on_over_limit();
    }
}

void qore_sb_pass_on_over_limit() {
    QoreSandboxMemTls& t = qore_sb_mem;
    const QoreSandboxCharge* charge = t.charge;
    if (!charge) {
        return;
    }
    // the bytes the thread has borrowed but not used are not in use
    if (t.balance) {
        t.charge->sub(t.balance);
        t.balance = 0;
    }
    // noted before the threads are told, so that the next call does not tell them again
    t.charge->takePassOn();
    uint64_t mask = 0;
    for (const QoreSandboxMemoryAccount* account : charge->accounts) {
        if (account->isOverLimit()) {
            mask |= account->getMask();
        }
    }
    if (mask) {
        thread_list.requestSandboxMemoryLimit(mask);
    }
}

void qore_sb_raise_memory_limit(QoreSandboxMemoryAccount* account, ExceptionSink* xsink,
        const char* operation) {
    account->refusals.fetch_add(1, std::memory_order_relaxed);
    int64_t limit = account->limit.load(std::memory_order_relaxed);
    ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
    arg->setKeyValue("memory_limit", limit, xsink);
    xsink->raiseExceptionArg("SANDBOX-MEMORY-LIMIT", arg.release(), new QoreStringNodeMaker("%s: the sandbox memory "
        "limit of " QLLD " bytes was exceeded (" QLLD " bytes in use)", operation, static_cast<int64>(limit),
        static_cast<int64>(account->used.load(std::memory_order_relaxed))));
}

size_t qore_sb_available() {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (!t.charge) {
        return SIZE_MAX;
    }
    size_t rv = SIZE_MAX;
    for (const QoreSandboxMemoryAccount* account : t.charge->accounts) {
        int64_t limit = account->limit.load(std::memory_order_relaxed);
        if (limit <= 0) {
            continue;
        }
        // the thread's borrowed bytes are available to it
        int64_t left = limit - (account->used.load(std::memory_order_relaxed) - t.balance);
        if (left <= 0) {
            return 0;
        }
        rv = std::min(rv, static_cast<size_t>(left));
    }
    return rv;
}

int64_t qore_sb_memory_limit() {
    int64_t rv = 0;
    if (const QoreSandboxCharge* charge = qore_sb_mem.charge) {
        for (const QoreSandboxMemoryAccount* account : charge->accounts) {
            int64_t limit = account->limit.load(std::memory_order_relaxed);
            if (limit > 0 && (!rv || limit < rv)) {
                rv = limit;
            }
        }
    }
    return rv;
}

int qore_sb_check_alloc(size_t n, ExceptionSink* xsink, const char* operation) {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (!t.charge) {
        return 0;
    }
    for (QoreSandboxMemoryAccount* account : t.charge->accounts) {
        int64_t limit = account->limit.load(std::memory_order_relaxed);
        if (limit <= 0) {
            continue;
        }
        // the thread's borrowed bytes are available to it
        int64_t used = account->used.load(std::memory_order_relaxed) - t.balance;
        // the difference cannot overflow: the limit is positive, and the use counts as 0 if the balance is larger than
        // the value of the account that was read
        if (n > static_cast<size_t>(INT64_MAX)
                || static_cast<int64_t>(n) > limit - std::max(used, static_cast<int64_t>(0))) {
            // the cleanup of trusted code has a little more
            if (n <= static_cast<size_t>(QORE_SANDBOX_CLEANUP_BYTES) && qore_thread_in_cleanup()
                    && t.charge->cleanupAllows(static_cast<int64_t>(n) - t.balance)) {
                continue;
            }
            account->refusals.fetch_add(1, std::memory_order_relaxed);
            ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
            arg->setKeyValue("memory_limit", limit, xsink);
            xsink->raiseExceptionArg("SANDBOX-MEMORY-LIMIT", arg.release(), new QoreStringNodeMaker("%s: allocating "
                QLLD " bytes would exceed the sandbox memory limit of " QLLD " bytes (" QLLD " bytes in use)",
                operation, static_cast<int64>(n), static_cast<int64>(limit), static_cast<int64>(used)));
            return -1;
        }
    }
    return 0;
}

void qore_sb_count_refusal() {
    const QoreSandboxCharge* charge = qore_sb_mem.charge;
    if (!charge) {
        return;
    }
    // of nested sandboxes, the request fails because of the one with the least memory left
    QoreSandboxMemoryAccount* tightest = nullptr;
    int64_t least = 0;
    for (QoreSandboxMemoryAccount* account : charge->accounts) {
        int64_t limit = account->limit.load(std::memory_order_relaxed);
        if (limit <= 0) {
            continue;
        }
        int64_t left = limit - account->used.load(std::memory_order_relaxed);
        if (!tightest || left < least) {
            tightest = account;
            least = left;
        }
    }
    if (tightest) {
        tightest->refusals.fetch_add(1, std::memory_order_relaxed);
    }
}

//! the sandbox charges of binary buffers: BinaryNode has no private data, so they are kept in a sparse table that is
//! only used while charged buffers exist
namespace {
struct QoreSandboxBinaryCharge {
    QoreSandboxCharge* charge;
    size_t size;
};

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> sb_binary_lock_storage;
std::mutex& sb_binary_lock = sb_binary_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const void*, QoreSandboxBinaryCharge>> sb_binary_map_storage;
std::unordered_map<const void*, QoreSandboxBinaryCharge>& sb_binary_map = sb_binary_map_storage.value;
// a leaf lock: no other lock is taken while it is held (charging is done after it is released)
QoreNeverDestroyed<QoreForkStdMutex> sb_binary_fork_handler{sb_binary_lock, QFLR_LEAF, "sandbox_binary_charges"};
}

std::atomic<int64_t> qore_sb_binary_count{0};

void qore_sb_binary_resize(const void* node, size_t old_size, size_t new_size, QoreSandboxCharge* current) {
    QoreSandboxCharge* charge;
    size_t charged;
    {
        std::lock_guard<std::mutex> lock(sb_binary_lock);
        auto i = sb_binary_map.find(node);
        if (i != sb_binary_map.end()) {
            charge = i->second.charge;
            charged = i->second.size;
            if (new_size) {
                i->second.size = new_size;
            } else {
                // a buffer with no bytes does not keep the charge alive
                sb_binary_map.erase(i);
                qore_sb_binary_count.fetch_sub(1, std::memory_order_relaxed);
            }
        } else {
            charge = current;
            if (!charge || new_size <= old_size) {
                return;
            }
            try {
                sb_binary_map.emplace(node, QoreSandboxBinaryCharge{charge, new_size});
            } catch (std::bad_alloc&) {
                // the buffer is not charged; the allocator never fails because of accounting
                return;
            }
            qore_sb_binary_count.fetch_add(1, std::memory_order_relaxed);
            charged = 0;
        }
    }
    // the charge is alive: the bytes charged for this buffer keep it so, and only the node's owner changes them
    if (new_size > charged) {
        qore_sb_charge(charge, new_size - charged);
    } else if (new_size < charged) {
        qore_sb_release(charge, charged - new_size);
    }
}

void qore_sb_binary_free(const void* node, size_t size) {
    QoreSandboxBinaryCharge entry;
    {
        std::lock_guard<std::mutex> lock(sb_binary_lock);
        auto i = sb_binary_map.find(node);
        if (i == sb_binary_map.end()) {
            return;
        }
        entry = i->second;
        sb_binary_map.erase(i);
        qore_sb_binary_count.fetch_sub(1, std::memory_order_relaxed);
    }
    // the charged size is the one recorded: a node's length can shrink without its buffer being reallocated
    (void)size;
    if (entry.size) {
        qore_sb_release(entry.charge, entry.size);
    }
}

// serializes the threads that take the same string at the same time; every other change of a string's charge is made by
// the only holder of a reference to it.  A leaf lock: no other lock is taken while it is held
static QoreNeverDestroyed<std::mutex> sb_adopt_lock_storage;
static std::mutex& sb_adopt_lock = sb_adopt_lock_storage.value;
static QoreNeverDestroyed<QoreForkStdMutex> sb_adopt_fork_handler{sb_adopt_lock, QFLR_LEAF, "sandbox_adopted_strings"};

static void sb_adopt_string(const QoreStringNode* node, QoreSandboxCharge* current) {
    const qore_string_private* str = qore_string_private::get(*node);
    // a view has no storage of its own: it holds that of its parent
    while (str->view_parent) {
        str = qore_string_private::get(*str->view_parent);
    }
    QoreSandboxChargeRecord& record = const_cast<qore_string_private*>(str)->sb;
    size_t size = str->allocated;
    {
        std::lock_guard<std::mutex> lock(sb_adopt_lock);
        if (record.charge || !size) {
            return;
        }
        record.charge = current;
        record.charged = size;
    }
    qore_sb_charge(current, size);
}

static void sb_adopt_value(const QoreValue& v, QoreSandboxCharge* charge) {
    switch (v.getType()) {
        case NT_STRING:
            // a short string is stored in the value itself
            if (v.hasNode()) {
                sb_adopt_string(v.get<const QoreStringNode>(), charge);
            }
            break;
        case NT_BINARY:
            qore_sb_adopt_binary(*v.get<const BinaryNode>(), charge);
            break;
    }
}

void qore_sb_adopt_intern(const QoreValue& v) {
    QoreSandboxCharge* charge = qore_sb_mem.charge;
    switch (v.getType()) {
        case NT_HASH: {
            ConstHashIterator i(v.get<const QoreHashNode>());
            while (i.next()) {
                sb_adopt_value(i.get(), charge);
            }
            break;
        }
        case NT_LIST: {
            ConstListIterator i(v.get<const QoreListNode>());
            while (i.next()) {
                sb_adopt_value(i.getValue(), charge);
            }
            break;
        }
        default:
            sb_adopt_value(v, charge);
            break;
    }
}

thread_local constinit bool qore_sb_received_data = false;

//! the most levels below a value that qore_sb_adopt_put() charges
constexpr int SB_PUT_DEPTH = 4;

/** @param unique true if only the value that is put in the container holds what \a v is in: what is in a hash or list
    that other code holds too can be reached by that code, even if nothing else references it
*/
static void sb_adopt_put_value(QoreSandboxCharge* owner, const QoreValue& v, int depth, bool unique) {
    switch (v.getType()) {
        case NT_HASH: {
            const QoreHashNode* h = v.get<const QoreHashNode>();
            // the storage of a hash or list that other code holds too is not touched: that code can change it now
            unique = unique && h->is_unique();
            if (unique) {
                qore_hash_private::get(*const_cast<QoreHashNode*>(h))->adoptCharge(owner);
            }
            if (!depth) {
                break;
            }
            // the argument of an error is data of the library, and that of an event the value that the program gave
            const bool skip_arg = depth == SB_PUT_DEPTH && !h->existsKey("err");
            ConstHashIterator i(h);
            while (i.next()) {
                if (!skip_arg || strcmp(i.getKey(), "arg")) {
                    sb_adopt_put_value(owner, i.get(), depth - 1, unique);
                }
            }
            break;
        }
        case NT_LIST: {
            const QoreListNode* l = v.get<const QoreListNode>();
            unique = unique && l->is_unique();
            if (unique) {
                qore_list_private::get(*const_cast<QoreListNode*>(l))->adoptCharge(owner);
            }
            if (!depth) {
                break;
            }
            ConstListIterator i(l);
            while (i.next()) {
                sb_adopt_put_value(owner, i.getValue(), depth - 1, unique);
            }
            break;
        }
        default:
            sb_adopt_value(v, owner);
            break;
    }
}

void qore_sb_adopt_put_intern(QoreSandboxCharge* owner, const QoreValue& v) {
    assert(owner);
    // any other thread puts values of its caller in the container
    if (!v.hasNode() || (!qore_sb_received_data && !qore_on_async_io_thread()
            && !qore_in_async_io_continue_poll_worker())) {
        return;
    }
    sb_adopt_put_value(owner, v, SB_PUT_DEPTH, true);
}

void qore_sb_adopt_stream_intern(StreamBase* stream) {
    while (TransformOutputStream* t = dynamic_cast<TransformOutputStream*>(stream)) {
        stream = t->getTarget();
    }
    if (BinaryOutputStream* b = dynamic_cast<BinaryOutputStream*>(stream)) {
        b->adoptData();
    } else if (StringOutputStream* s = dynamic_cast<StringOutputStream*>(stream)) {
        s->adoptData();
    }
}

//! the header of memory allocated with q_sb_malloc(): what it is charged to
namespace {
struct alignas(16) QoreSandboxAllocHeader {
    QoreSandboxCharge* charge;
    size_t charged;
};
static_assert(sizeof(QoreSandboxAllocHeader) == 16, "the header keeps the alignment of malloc()");
}

void* q_sb_malloc(size_t size, ExceptionSink* xsink) {
    if (!size) {
        return nullptr;
    }
    if (xsink && qore_sb_check_alloc(size, xsink, "q_sb_malloc()")) {
        return nullptr;
    }
    if (size > SIZE_MAX - sizeof(QoreSandboxAllocHeader)) {
        if (xsink) {
            xsink->outOfMemory();
        }
        return nullptr;
    }
    QoreSandboxAllocHeader* h = static_cast<QoreSandboxAllocHeader*>(malloc(sizeof(QoreSandboxAllocHeader) + size));
    if (!h) {
        if (xsink) {
            xsink->outOfMemory();
        }
        return nullptr;
    }
    QoreSandboxChargeRecord rec;
    rec.sync(size);
    h->charge = rec.charge;
    h->charged = rec.charged;
    return h + 1;
}

void* q_sb_realloc(void* ptr, size_t size, ExceptionSink* xsink) {
    if (!ptr) {
        return q_sb_malloc(size, xsink);
    }
    if (!size) {
        q_sb_free(ptr);
        return nullptr;
    }
    QoreSandboxAllocHeader* h = static_cast<QoreSandboxAllocHeader*>(ptr) - 1;
    if (xsink && size > h->charged && qore_sb_check_alloc(size - h->charged, xsink, "q_sb_realloc()")) {
        return nullptr;
    }
    if (size > SIZE_MAX - sizeof(QoreSandboxAllocHeader)) {
        if (xsink) {
            xsink->outOfMemory();
        }
        return nullptr;
    }
    QoreSandboxAllocHeader* nh = static_cast<QoreSandboxAllocHeader*>(realloc(h,
        sizeof(QoreSandboxAllocHeader) + size));
    if (!nh) {
        if (xsink) {
            xsink->outOfMemory();
        }
        return nullptr;
    }
    QoreSandboxChargeRecord rec;
    rec.charge = nh->charge;
    rec.charged = nh->charged;
    rec.sync(size);
    nh->charge = rec.charge;
    nh->charged = rec.charged;
    return nh + 1;
}

void q_sb_free(void* ptr) {
    if (!ptr) {
        return;
    }
    QoreSandboxAllocHeader* h = static_cast<QoreSandboxAllocHeader*>(ptr) - 1;
    QoreSandboxChargeRecord rec;
    rec.charge = h->charge;
    rec.charged = h->charged;
    rec.release();
    free(h);
}

int q_sb_check_alloc(size_t size, ExceptionSink* xsink, const char* operation) {
    assert(xsink);
    return qore_sb_check_alloc(size, xsink, operation);
}

bool q_sb_has_memory_limit() {
    if (qore_sb_mem.charge) {
        for (QoreSandboxMemoryAccount* account : qore_sb_mem.charge->accounts) {
            if (account->limit.load(std::memory_order_relaxed) > 0) {
                return true;
            }
        }
    }
    return false;
}
