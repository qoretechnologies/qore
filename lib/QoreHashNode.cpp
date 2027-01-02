/*
    QoreHashNode.cpp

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

#include <qore/Qore.h>
#include "qore/intern/QoreSharedCopies.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreFormatBounds.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreHashKeyHelper.h"
#include "qore/intern/QoreTypeDeclPin.h"
#include "qore/intern/QoreParseHashNode.h"
#include "qore/intern/QorePlainElementCopies.h"
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/ParserSupport.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_type_safe_ref_helper_priv.h"

#include "qore/intern/qore_siphash.h"
#include "qore/intern/qore_keyed_hash.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreTextWork.h"

#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <strings.h>

#include <openssl/err.h>
#include <openssl/rand.h>

#if defined(__linux__)
#include <sys/random.h>
#endif

static const char* qore_hash_type_name = "hash";

#ifdef DEBUG
std::atomic<int64> qore_dbg_live_hashes{0};
#endif

namespace {
//! What the result of a hash map operator or a hash literal keeps while it is built
/** See qore_hash_private::pinCommonType() */
struct QoreHashCommonTypePin {
    const qore_hash_private* h;
    QoreTypeDeclPin pin;
    QoreHashCommonTypePin* next;
};
}

// the pins of the hashes that this thread builds, that of the innermost operator first; a hash has one only while its
// operator runs, in one thread, so no lock is needed
static thread_local constinit QoreHashCommonTypePin* common_type_pins = nullptr;

void qore_hash_private::pinCommonType(const QoreTypeInfo* ti) {
    if (common_type_pinned) {
        for (QoreHashCommonTypePin* p = common_type_pins; p; p = p->next) {
            if (p->h == this) {
                p->pin.set(ti);
                common_type_kept = true;
                return;
            }
        }
        assert(false);
    }
    if (!qore_type_needs_decl_pin(ti)) {
        common_type_kept = true;
        return;
    }
    std::unique_ptr<QoreHashCommonTypePin> p(new QoreHashCommonTypePin{this, {}, common_type_pins});
    p->pin.set(ti);
    common_type_pins = p.release();
    common_type_pinned = true;
    common_type_kept = true;
}

void qore_hash_private::releaseCommonTypePin() {
    assert(common_type_pinned);
    common_type_pinned = false;
    common_type_kept = false;
    for (QoreHashCommonTypePin** p = &common_type_pins; *p; p = &(*p)->next) {
        if ((*p)->h == this) {
            // unlinked first: the release of a declaration can free other hashes
            std::unique_ptr<QoreHashCommonTypePin> pin(*p);
            *p = pin->next;
            return;
        }
    }
    // the hash was built in another thread
    assert(false);
}

// hashes should always be empty by the time they are deleted
// because object destructors need to be run...
qore_hash_private::~qore_hash_private() {
    assert(member_list.empty());
#ifdef DEBUG
    qore_dbg_live_hashes.fetch_sub(1, std::memory_order_relaxed);
#endif
    sb.release();
    unpinCommonType();
    if (hashdecl) {
        typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hashdecl))->deref();
    }
}

void qore_hash_private::setHashDecl(const TypedHashDecl* hd) {
    // Only clear complexTypeInfo when SETTING a hashdecl, not when clearing one
    // This allows hashes to transition between hashdecl and complex types without losing type info
    if (hd && complexTypeInfo) {
        // Setting a new hashdecl: clear the complex type
        complexTypeInfo = nullptr;
    }
    if (hashdecl) {
        typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hashdecl))->deref();
    }
    if (hd) {
        typed_hash_decl_private::get(*hd)->ref();
    }
    hashdecl = hd;

}

//! exchanges an element of a designated container and the one of its converted copy: see
//! qore_list_private::takeConverted()
/** \a count and \a converted_count are the numbers of elements of the two containers that need a scan
*/
static void qore_take_converted_element(QoreValue& v, unsigned& count, QoreValue& converted,
        unsigned& converted_count) noexcept {
    const qore_type_t t = v.getType();
    if ((t != NT_LIST && t != NT_HASH) || converted.getType() != t || v.isOpaque() || converted.isOpaque()
            || v.getInternalNode() == converted.getInternalNode() || !v.getInternalNode()->is_unique()) {
        return;
    }
    const unsigned before = needs_scan(v) ? 1 : 0;
    const unsigned converted_before = needs_scan(converted) ? 1 : 0;
    if (t == NT_LIST) {
        qore_list_private::takeConverted(*v.get<QoreListNode>(), *converted.get<QoreListNode>());
    } else {
        qore_hash_private::takeConverted(*v.get<QoreHashNode>(), *converted.get<QoreHashNode>());
    }
    std::swap(v, converted);
    count += (needs_scan(v) ? 1 : 0) - before;
    converted_count += (needs_scan(converted) ? 1 : 0) - converted_before;
}

void qore_hash_private::takeConverted(QoreHashNode& h, QoreHashNode& converted) noexcept {
    assert(&h != &converted);
    QoreWeakReadGuard guard(true);
    qore_hash_private& p = *h.priv;
    qore_hash_private& c = *converted.priv;
    assert(!p.common_type_pinned && !c.common_type_pinned);
    for (HashMember* m : p.member_list) {
        if (HashMember* cm = c.findMember(m->key.c_str(), m->key.size())) {
            qore_take_converted_element(m->val, p.obj_count, cm->val, c.obj_count);
        }
    }
    p.member_list.swap(c.member_list);
    p.hm.swap(c.hm);
    p.swapType(c);
    std::swap(p.obj_count, c.obj_count);
    std::swap(p.valid, c.valid);
    std::swap(p.sb_bytes, c.sb_bytes);
    std::swap(p.sb, c.sb);
}

void qore_list_private::takeConverted(QoreListNode& l, QoreListNode& converted) noexcept {
    assert(&l != &converted);
    QoreWeakReadGuard guard(true);
    qore_list_private& p = *l.priv;
    qore_list_private& c = *converted.priv;
    for (size_t i = 0, e = std::min(p.length, c.length); i < e; ++i) {
        qore_take_converted_element(p.entry[i], p.obj_count, c.entry[i], c.obj_count);
    }
    std::swap(p.entry, c.entry);
    std::swap(p.length, c.length);
    std::swap(p.allocated, c.allocated);
    std::swap(p.obj_count, c.obj_count);
    p.complexTypeInfo.swap(c.complexTypeInfo);
    std::swap(p.valid, c.valid);
    std::swap(p.sb, c.sb);
}

const TypedHashDecl* qore_hash_private::getInheritingHashDecl(const TypedHashDecl* a, const TypedHashDecl* b) {
    // a specialization of a generic hashdecl inherits the specialization of its parent with the same type arguments
    const typed_hash_decl_private* ap = typed_hash_decl_private::get(*a);
    const typed_hash_decl_private* bp = typed_hash_decl_private::get(*b);
    if (ap->isDescendantOf(*bp)) {
        return a;
    }
    if (bp->isDescendantOf(*ap)) {
        return b;
    }
    return nullptr;
}

void qore_hash_private::clear(ExceptionSink* xsink) {
    // if no value's release can run code, the members are deleted as when the hash is freed
    bool runs_code = false;
    for (const HashMember* m : member_list) {
        if (!freeRunsNoCode(m->val)) {
            runs_code = true;
            break;
        }
    }
    if (!runs_code) {
        freeMembersOutOfLine(xsink);
        return;
    }

    // the first phase: the values that the hash has now are freed in order: each is taken, and its member deleted,
    // before it is freed, so that no member or iterator is held while code runs; their
    // destructors can read the values not freed yet and save values, which are added at the end.  The number of
    // values freed here is that of the members when it starts, so that it ends
    for (size_t n = size(); n && !member_list.empty(); --n) {
        takeFreeMemberForClear(xsink);
    }

    // the second phase: the values saved in the first are freed in the same way, while nothing can be saved, so
    // that no value is left
    {
        struct RefuseSavesHelper {
            qore_hash_private& h;
            bool old;

            RefuseSavesHelper(qore_hash_private& h) : h(h), old(h.refuse_saves) {
                h.refuse_saves = true;
            }

            ~RefuseSavesHelper() {
                h.refuse_saves = old;
            }
        } rsh(*this);
        while (!member_list.empty()) {
            takeFreeMemberForClear(xsink);
        }
    }

    // no member is left; this resets the accounting of the hash
    freeMembersOutOfLine(xsink);
}


void qore_hash_private::freeMembersOutOfLine(ExceptionSink* xsink) {
    freeMembers(xsink);
}

#ifdef DEBUG
std::atomic<qore_dbg_hash_release_step_hook_t> qore_dbg_hash_release_step_hook{nullptr};

void qore_hash_private::dbgReleaseStep() {
    assert(releasing);
    if (qore_dbg_hash_release_step_hook_t hook = qore_dbg_hash_release_step_hook.load()) {
        hook(this);
    }
}

std::atomic<qore_dbg_hash_access_hook_t> qore_dbg_hash_access_hook{nullptr};

void qore_hash_private::dbgAccess() const {
    if (qore_dbg_hash_access_hook_t hook = qore_dbg_hash_access_hook.load(std::memory_order_relaxed)) {
        hook(this);
    }
}
#endif

bool qore_hash_private::freeRunsNoCode(const QoreValue& v) {
    if (!v.hasNode()) {
        return true;
    }
    // an opaque reference can hold the last reference to an object
    if (v.isOpaque()) {
        return false;
    }
    switch (v.getType()) {
        case NT_STRING:
        case NT_DATE:
        case NT_BINARY:
        case NT_NUMBER:
        case NT_NULL:
            return true;
    }
    return false;
}

void qore_hash_private::takeFreeMemberForClear(ExceptionSink* xsink) {
    assert(!member_list.empty());
    HashMember* m = member_list.front();
    QoreValue v = m->val;
    // the member is removed from the key map before it is deleted
    hm.erase(m);
    member_list.unlink(m);
    sbRemove(m);
    delete m;
    // the scan count is not decreased: it is reset when the release ends (freeMembers()), and a count that is too
    // high only makes the collector look at the hash
    // code can run now: the member is gone from the key map and the member list, and no iterator is held
    v.discard(xsink);
}

int qore_hash_private::checkClearingSave(ExceptionSink* xsink) const {
    if (refuse_saves) {
        xsink->raiseException("DESTRUCTOR-ERROR", "illegal save of thread-local data while the values saved during "
            "the release of thread-local data are freed");
        return -1;
    }
    return 0;
}

#ifdef DEBUG
//! the debug hook of a failed allocation (dbg_fail_allocation(); qore#7466), in each way to create a member
#define QORE_DBG_HASH_MEMBER_FAILS() if (qore_dbg_hash_member_fails()) throw std::bad_alloc()
#else
#define QORE_DBG_HASH_MEMBER_FAILS()
#endif

// the bodies of createMemberKnownAbsent(const qore_hash_lookup_key&) and addMemberKnownAbsent(), always inlined into
// the find-or-create functions but findCreateMember(const char*): GCC inlines a function not declared inline by a limit
// (max-inline-insns-auto) that this body exceeds, so that the member's creation was a call of its own in each of them
// (qore#7763)
QORE_HASH_ALWAYS_INLINE HashMember* qore_hash_private::addMemberKnownAbsentInline(HashMember* m) {
    assert(m->val.isNothing());
    assert(!findMember(qore_hash_lookup_key(m->key.c_str(), m->key.size())));
#ifdef DEBUG
    // a member stores the unseeded hash of its key (qore#7557), also when it is created with a hash computed before
    // the run (JIT and AOT keys); only the test function dbg_hash_insert_with_hash_of() stores another
    assert(m->hash == qore_hash_member_map::hashOf(m->key.data(), m->key.size())
        || qore_dbg_hash_foreign_member_hash());
#endif
    // only the key map can fail to take the member (when its buckets grow); the member is deleted then
    std::unique_ptr<HashMember> holder(m);
    hm.insert(m);
    holder.release();
    member_list.push_back(m);
    sbAdd(m);
    return m;
}

QORE_HASH_ALWAYS_INLINE HashMember* qore_hash_private::createMemberKnownAbsentInline(
        const qore_hash_lookup_key& key) {
    QORE_DBG_HASH_MEMBER_FAILS();
    return addMemberKnownAbsentInline(new HashMember(key));
}

// the creation is not inlined here: this is the find-or-create of the AST interpreter's lvalues (getLValue()) and of
// object members, and a fourth inline copy of it made GCC give up inlining elsewhere in the single compilation unit
// (the key's std::string constructor here, std::vector::reserve() in the AST's remove; bench-lvalue rh/dh ast +12)
HashMember* qore_hash_private::findCreateMember(const char* key) {
    qore_hash_lookup_key k(key);
    HashMember* om = findMember(k);
    return om ? om : createMemberKnownAbsent(k);
}

HashMember* qore_hash_private::findCreateMember(const char* key, bool& created) {
    qore_hash_lookup_key k(key);
    HashMember* om = findMemberForCreate(k);
    if (om) {
        created = false;
        return om;
    }

    created = true;
    return createMemberKnownAbsentInline(k);
}

HashMember* qore_hash_private::findCreateMemberFor(const char* key, QoreValue value, ExceptionSink* xsink,
        bool& created) {
    qore_hash_lookup_key k(key);
    HashMember* om = findMemberForCreate(k);
    if (om) {
        created = false;
        return om;
    }
    created = true;
    try {
        return createMemberKnownAbsentInline(k);
    } catch (...) {
        discardUnstoredValue(value, xsink);
        throw;
    }
}

HashMember* qore_hash_private::createMemberKnownAbsentFor(const char* key, QoreValue value, ExceptionSink* xsink) {
    try {
        return createMemberKnownAbsent(key);
    } catch (...) {
        discardUnstoredValue(value, xsink);
        throw;
    }
}

HashMember* qore_hash_private::findCreateMemberPrehashed(const char* key, size_t hash) {
    qore_hash_lookup_key k(key, strlen(key), hash);
    HashMember* om = findMemberForCreate(k);
    return om ? om : createMemberKnownAbsentInline(k);
}

HashMember* qore_hash_private::createMemberKnownAbsent(const char* key) {
    QORE_DBG_HASH_MEMBER_FAILS();
    return addMemberKnownAbsent(new HashMember(qore_hash_lookup_key(key)));
}

HashMember* qore_hash_private::createMemberKnownAbsent(const qore_hash_lookup_key& key) {
    return createMemberKnownAbsentInline(key);
}

HashMember* qore_hash_private::addMemberKnownAbsent(HashMember* m) {
    return addMemberKnownAbsentInline(m);
}

// the insert limit, which also tells a hardened map, takes the half of the old 64-bit mask, so that a hash is as large
// as before qore#7557: a larger private part of a hash takes another allocation size, which changes the cost of the
// allocations of hashes
static_assert(sizeof(void*) != 8 || sizeof(qore_hash_member_map) == 24, "the key map of a hash must stay 24 bytes");

void qore_hash_member_map::reserve(size_t n) {
    // a map has at most MaxBuckets buckets and members; tested first, so that bucketsFor() is never given more
    if (n > MaxBuckets) {
        throw std::bad_alloc();
    }
    if (n > bucket_count()) {
        size_t b = bucketsFor(n);
        if (!buckets) {
            // the first buckets of a map, which has no members and is not hardened: nothing to move
            if (b > MaxBuckets) {
                throw std::bad_alloc();
            }
            buckets = new HashMember*[b]();
            setMaskLimit(static_cast<uint32_t>(b - 1), static_cast<uint32_t>(b));
            return;
        }
        // rehash() refuses more than MaxBuckets
        rehash(b);
        return;
    }
    // a map that is not hardened and has no members has an insert limit of 0 (erase()); the members that follow may
    // be linked by insertCopy(), which does not set it, so it is set here
    if (buckets && !limit && !isHardened()) {
        assert(!count);
        limit = getMask() + 1;
    }
}

namespace {
//! the secret key of the keyed hash of hardened key maps (qore#7557); created once, by the first hardening
uint64_t qore_hash_process_key[2] = {0, 0};
//! the keys of the keyed folded-multiply hash (qore_keyed_fold64()), derived from the process key when it is created
uint64_t qore_hash_fold_key[4] = {0, 0, 0, 0};
//! true once the key was created (qore_hash_ensure_process_key())
std::atomic<bool> qore_hash_process_key_ready{false};
//! serializes the creation of the key
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_hash_process_key_lock_storage;
std::mutex& qore_hash_process_key_lock = qore_hash_process_key_lock_storage.value;
//! acquires the lock of the key before fork() and releases it after it (qore#7750), so that a child created while
//! another thread stores the key does not wait for the lock forever; registered once, at library initialization.
//! Its holder only stores the key, and it can be taken under any lock of the library (a hash insert can create the
//! key), so it ranks after them
QoreNeverDestroyed<QoreForkStdMutex> qore_hash_process_key_fork_handler(qore_hash_process_key_lock,
    QFLR_HASH_PROCESS_KEY, "hash_process_key");

//! fills \a buf with \a len random bytes from the operating system, or from OpenSSL's generator if that fails or
//! (Linux) the kernel's pool is not ready yet
/** @throw std::runtime_error if no source of random bytes works; the key is then not created, and a later
    hardening tries again
*/
void qore_hash_random_bytes(unsigned char* buf, size_t len) {
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) \
        || defined(__DragonFly__)
    arc4random_buf(buf, len);
    return;
#else
#if defined(__linux__)
    size_t done = 0;
    while (done < len) {
        // not blocking: before the kernel's pool is ready (early in a boot), OpenSSL's generator gives the bytes
        ssize_t rc = getrandom(buf + done, len - done, GRND_NONBLOCK);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        done += static_cast<size_t>(rc);
    }
    if (done == len) {
        return;
    }
#endif
    if (RAND_bytes(buf, static_cast<int>(len)) != 1) {
        ERR_clear_error();
        throw std::runtime_error("no random bytes for the key of the keyed hash of hash members");
    }
#endif
}

#ifdef DEBUG
//! debug builds: reads the key from QORE_DBG_HASH_KEY (32 hexadecimal digits: the 16 bytes of the key), so that
//! the layout of hardened key maps can be reproduced; returns false if the variable is not set
bool qore_hash_dbg_key(unsigned char* key) {
    const char* env = getenv("QORE_DBG_HASH_KEY");
    if (!env) {
        return false;
    }
    if (strlen(env) != 32) {
        fprintf(stderr, "QORE_DBG_HASH_KEY must have 32 hexadecimal digits\n");
        abort();
    }
    for (size_t i = 0; i < 16; ++i) {
        unsigned v = 0;
        for (size_t j = 0; j < 2; ++j) {
            char c = env[i * 2 + j];
            unsigned d;
            if (c >= '0' && c <= '9') {
                d = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                d = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                d = c - 'A' + 10;
            } else {
                fprintf(stderr, "QORE_DBG_HASH_KEY must have 32 hexadecimal digits\n");
                abort();
            }
            v = (v << 4) | d;
        }
        key[i] = static_cast<unsigned char>(v);
    }
    return true;
}
#endif

//! makes a candidate for the secret key in \a k, without a lock (qore#7750: the random source is not read with the
//! lock of the key held)
void qore_hash_make_process_key(uint64_t* k) {
    unsigned char key[16];
#ifdef DEBUG
    if (!qore_hash_dbg_key(key))
#endif
    {
        qore_hash_random_bytes(key, sizeof key);
    }
    k[0] = k[1] = 0;
    for (size_t i = 0; i < 16; ++i) {
        k[i / 8] |= static_cast<uint64_t>(key[i]) << (8 * (i % 8));
    }
}

//! creates the secret key if it does not exist yet; thread-safe
/** a failed creation throws and leaves no key, and a later call tries again (std::call_once is not used, as an
    exception from it has hung later calls with some C++ runtimes).  The candidate key is made before the lock is
    taken, so that the lock, which the fork handlers acquire, is only held to store the key; threads that make
    candidates at the same time store the first one
*/
void qore_hash_ensure_process_key() {
    if (qore_hash_process_key_ready.load(std::memory_order_acquire)) {
        return;
    }
    uint64_t k[2];
    try {
        qore_hash_make_process_key(k);
    } catch (...) {
        // another thread may have stored a key while this one failed to make one
        if (qore_hash_process_key_ready.load(std::memory_order_acquire)) {
            return;
        }
        throw;
    }
    std::lock_guard<std::mutex> guard(qore_hash_process_key_lock);
    if (!qore_hash_process_key_ready.load(std::memory_order_relaxed)) {
        qore_hash_process_key[0] = k[0];
        qore_hash_process_key[1] = k[1];
        // the keys of the folded-multiply hash: derived with SipHash, so that they tell nothing of the process key
        // (qore#7750)
        qore_hash_fold_key[0] = qore_siphash13_u64(k[0], k[1], 0x6b2d646c6f662d30ull);
        qore_hash_fold_key[1] = qore_siphash13_u64(k[0], k[1], 0x6b2d646c6f662d31ull);
        // the factors of qore_keyed_fold64() that depend only on the keys, computed once
        qore_hash_fold_key[2] = qore_hash_fold_key[1] ^ QORE_KEYED_FOLD_C1;
        qore_hash_fold_key[3] = (qore_hash_fold_key[0] ^ QORE_KEYED_FOLD_C2) | 1;
        qore_hash_process_key_ready.store(true, std::memory_order_release);
    }
}

#ifdef DEBUG
//! the debug registry of the sites of keyed containers (QORE_KEYED_HASH_SITE()): site -> the hash of the probe
std::map<std::string, uint64_t>* qore_dbg_keyed_hash_sites = nullptr;
//! the lock of qore_dbg_keyed_hash_sites
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_dbg_keyed_hash_sites_lock_storage;
std::mutex& qore_dbg_keyed_hash_sites_lock = qore_dbg_keyed_hash_sites_lock_storage.value;
QoreNeverDestroyed<QoreForkStdMutex> qore_dbg_keyed_hash_sites_fork_handler(qore_dbg_keyed_hash_sites_lock,
    QFLR_KEYED_HASH_SITES, "dbg_keyed_hash_sites");
#endif
}

const uint64_t* qore_intern_hash_process_key() {
    qore_hash_ensure_process_key();
    return qore_hash_process_key;
}

const uint64_t* qore_intern_hash_fold_key() {
    qore_hash_ensure_process_key();
    return qore_hash_fold_key;
}

int qore_intern_hash_process_key_check(ExceptionSink* xsink) {
    try {
        qore_hash_ensure_process_key();
    } catch (const std::exception& e) {
        xsink->raiseException("HASH-SECRET-KEY-ERROR", "cannot create the secret key of the keyed hashes: %s",
            e.what());
        return -1;
    }
    return 0;
}

#ifdef DEBUG
void qore_intern_dbg_keyed_hash_site(const char* site, uint64_t probe) noexcept {
    std::lock_guard<std::mutex> guard(qore_dbg_keyed_hash_sites_lock);
    // called from constructors: an allocation failure only leaves the site unrecorded
    try {
        if (!qore_dbg_keyed_hash_sites) {
            qore_dbg_keyed_hash_sites = new std::map<std::string, uint64_t>;
        }
        auto i = qore_dbg_keyed_hash_sites->insert({site, probe});
        // every container of a site hashes with the same key
        assert(i.first->second == probe);
        (void)i;
    } catch (const std::bad_alloc&) {
    }
}

std::map<std::string, uint64_t> qore_dbg_get_keyed_hash_sites() {
    std::lock_guard<std::mutex> guard(qore_dbg_keyed_hash_sites_lock);
    return qore_dbg_keyed_hash_sites ? *qore_dbg_keyed_hash_sites : std::map<std::string, uint64_t>();
}
#endif

size_t qore_hash_keyed_bytes(const char* str, size_t len) {
    assert(qore_hash_process_key_ready.load(std::memory_order_relaxed));
    // the key was created before the first map was hardened (harden()), and a thread reads a hardened map only
    // after it was made visible to it, which orders the creation of the key before this read
    return static_cast<size_t>(qore_siphash13(qore_hash_process_key[0], qore_hash_process_key[1], str, len));
}

HashMember* qore_hash_member_map::findSlow(const char* str, size_t len) const {
    assert(!fastFind());
    return count ? findKeyed(str, len) : nullptr;
}

HashMember* qore_hash_member_map::findSlow(const char* str) const {
    assert(!fastFind());
    return count ? findKeyed(str, strlen(str)) : nullptr;
}

HashMember* qore_hash_member_map::findKeyed(const char* str, size_t len) const {
    assert(isHardened() && count);
    // the bucket is given by the keyed hash; the members keep their member hashes, so the keys are compared
    for (HashMember* m = buckets[qore_hash_keyed_bytes(str, len) & getMask()]; m; m = m->bucket_next) {
        if (qore_key_equal(m->key.data(), m->key.size(), str, len)) {
            return m;
        }
    }
    return nullptr;
}

size_t qore_hash_member_map::keyedBucket(const HashMember* m) const {
    assert(isHardened());
    return qore_hash_keyed_bytes(m->key.data(), m->key.size()) & getMask();
}

void qore_hash_member_map::eraseHardened(HashMember* m) {
    assert(count && isHardened());
    HashMember** p = &buckets[keyedBucket(m)];
    while (*p != m) {
        assert(*p);
        p = &(*p)->bucket_next;
    }
    *p = m->bucket_next;
    --count;
}

void qore_hash_member_map::insertSlow(HashMember* m) {
    // a hardened map grows here (its limit is 0, so insert() does not grow it)
    if (count >= bucket_count()) {
        grow();
    }
    if (!isHardened()) {
        HashMember* first = buckets[m->hash & getMask()];
        if (!first || !chainFull(first) || !tryHarden()) {
            // the map is not hardened: the member keeps its member hash
            m->bucket_next = first;
            buckets[m->hash & getMask()] = m;
            ++count;
            return;
        }
    }
    // a hardened map: the member keeps the member hash of its key (a debug function can have given it another
    // hash), and its bucket is given by the keyed hash
    m->hash = qore_hash_lookup_key::hashBytes(m->key.data(), m->key.size());
    HashMember*& b = buckets[keyedBucket(m)];
    m->bucket_next = b;
    b = m;
    ++count;
}

bool qore_hash_member_map::tryHarden() {
    try {
        harden();
        return true;
    } catch (const std::exception&) {
        // nothing was changed: the map stays as it was, and the next insert that would make a chain too long tries
        // again
        return false;
    }
}

void qore_hash_member_map::harden() {
    assert(!isHardened() && buckets);
    // the key is created once, by the first hardening of the process
    qore_hash_ensure_process_key();
#ifdef DEBUG
    // test hook: the allocation of the new bucket array fails
    if (qore_dbg_hash_harden_alloc_must_fail()) {
        throw std::bad_alloc();
    }
#endif
    size_t n = bucket_count();
    HashMember** nb = new HashMember*[n]();
    // nothing can fail from here on; the members keep the member hashes of their keys (a debug function can have
    // given them other hashes), and their buckets are given by the keyed hashes
    uint32_t bmask = getMask();
    for (size_t b = 0; b < n; ++b) {
        for (HashMember* m = buckets[b]; m;) {
            HashMember* next = m->bucket_next;
            m->hash = qore_hash_lookup_key::hashBytes(m->key.data(), m->key.size());
            HashMember*& nbucket = nb[qore_hash_keyed_bytes(m->key.data(), m->key.size()) & bmask];
            m->bucket_next = nbucket;
            nbucket = m;
            m = next;
        }
    }
    delete[] buckets;
    buckets = nb;
    // every insert into a hardened map takes the slow path, and its searches are made by findSlow()
    mask |= HardenedBit;
    limit = 0;
}

size_t qore_hash_member_map::maxChain() const {
    size_t rv = 0;
    for (size_t b = 0, e = bucket_count(); b < e; ++b) {
        size_t n = 0;
        for (const HashMember* m = buckets[b]; m; m = m->bucket_next) {
            ++n;
        }
        if (n > rv) {
            rv = n;
        }
    }
    return rv;
}

void qore_hash_member_map::grow() {
    if (!buckets) {
        // the first buckets of a map, which has no members and is not hardened: nothing to move, and the number is
        // below MaxBuckets
        buckets = new HashMember*[MinBuckets]();
        setMaskLimit(MinBuckets - 1, MinBuckets);
        return;
    }
    rehash(bucket_count() << 1);
}

void qore_hash_member_map::rehash(size_t n) {
    assert(n && !(n & (n - 1)));
    assert(n >= count);
    // the mask and the limit are 32 bits wide
    if (n > MaxBuckets) {
        throw std::bad_alloc();
    }
    HashMember** nb = new HashMember*[n]();
    uint32_t nmask = static_cast<uint32_t>(n - 1);
    // a hardened map keeps its hardened bit and its limit of 0
    bool set_limit = !isHardened();
    if (buckets) {
        if (set_limit) {
            for (size_t b = 0, e = bucket_count(); b < e; ++b) {
                for (HashMember* m = buckets[b]; m;) {
                    HashMember* next = m->bucket_next;
                    HashMember*& nbucket = nb[m->hash & nmask];
                    m->bucket_next = nbucket;
                    nbucket = m;
                    m = next;
                }
            }
        } else {
            // the bucket of a member of a hardened map is given by the keyed hash of its key
            for (size_t b = 0, e = bucket_count(); b < e; ++b) {
                for (HashMember* m = buckets[b]; m;) {
                    HashMember* next = m->bucket_next;
                    HashMember*& nbucket = nb[qore_hash_keyed_bytes(m->key.data(), m->key.size()) & nmask];
                    m->bucket_next = nbucket;
                    nbucket = m;
                    m = next;
                }
            }
        }
        delete[] buckets;
    }
    buckets = nb;
    // a map that is not hardened takes inserts on the fast path until it has as many members as buckets (n is at
    // most MaxBuckets, so the limit is not 0); a hardened map keeps its limit of 0
    setMaskLimit(set_limit ? nmask : (nmask | HardenedBit), set_limit ? static_cast<uint32_t>(n) : 0);
}

QoreValue qore_hash_private::takeKeyValueIntern(const char* key, qore_object_private* obj) {
    assert(key);

    HashMember* om = findMember(key);
    if (!om) {
        return QoreValue();
    }

    QoreValue rv = om->val;
    internDeleteKey(om);

    if (needs_scan(rv)) {
        if (obj) {
            assert(is_obj);
            obj->incScanCount(-1);
        } else {
            assert(!is_obj);
            incScanCount(-1);
        }
    }

    return rv;
}

QoreValue qore_hash_private::takeKeyValueIfExists(const char* key, qore_object_private* o, bool& exists) {
    assert(key);
    assert(o);
    assert(is_obj);

    HashMember* om = findMember(key);
    if (!om) {
        exists = false;
        return QoreValue();
    }
    exists = true;

    QoreValue rv = om->val;
    internDeleteKey(om);

    if (needs_scan(rv)) {
        o->incScanCount(-1);
    }
    return rv;
}

QoreListNode* qore_hash_private::getKeys() const {
    assertNotReleasing();
    QoreWeakReadGuard guard(weak_holders);
    ReferenceHolder<QoreListNode> list(new QoreListNode(stringTypeInfo), nullptr);
    qore_list_private::get(**list)->reserve(size());

    for (auto& i : member_list) {
        list->push(new QoreStringNode(i->key), nullptr);
    }
    return list.release();
}

QoreListNode* qore_hash_private::getValues() const {
    assertNotReleasing();
    QoreWeakReadGuard guard(weak_holders);
    ReferenceHolder<QoreListNode> list(new QoreListNode(getValueTypeInfo()), nullptr);
    qore_list_private* l = qore_list_private::get(**list);
    l->reserve(size());

    for (auto& i : member_list) {
        // the hash's values have the type of the list's elements already, so they are not converted again: a
        // reference would otherwise be resolved to check the type of its lvalue, which needs an exception sink, and
        // the values of an untyped hash are only stripped of complex types, as for any untyped list
        l->pushWithoutTypeConversion(i->val.refSelf(), nullptr);
    }
    return list.release();
}

QoreHashNode* qore_hash_private::getSlice(const QoreListNode* value_list, ExceptionSink* xsink) const {
    // the values are checked against the type of the slice, which can take the lock of a referenced variable
    ReferenceHolder<QoreHashNode> self_copy(copyIfDesignated(), xsink);
    if (self_copy) [[unlikely]] {
        return self_copy->priv->getSlice(value_list, xsink);
    }
    ReferenceHolder<QoreHashNode> rv(getCopy(), xsink);

    QoreWeakReadSnapshot<QoreListNode, qore_list_private> keys(value_list, xsink);
    ConstListIterator li(*keys);
    while (li.next()) {
        // the key in the default encoding; a key with a NUL character raises HASH-KEY-ERROR
        QoreHashKeyHelper key(li.getValue(), xsink);
        if (*xsink) {
            return nullptr;
        }

        if (checkKey(key.c_str(), xsink)) {
            return nullptr;
        }
        bool exists;
        ValueHolder v(getReferencedKeyValueIntern(key.c_str(), exists), xsink);
        if (!exists) {
            continue;
        }
        qore_hash_private::get(*rv)->setKeyValue(key.c_str(), v.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

int qore_hash_private::swapMergedValue(const char* key, const QoreValue& val, QoreSharedCopies& shared,
        QoreValue& old, ExceptionSink* xsink) {
    assert(storesPlainValues());
    // without an exception sink the merge cannot say that it ended early
    if (xsink && val.isPointer() && has_complex_type(val.getPtr())
            && qore_check_walk_limits(xsink, "hash merge", 1)) {
        return -1;
    }
    // made before the member: a std::bad_alloc here leaves the hash as it was
    QoreValue v = copy_strip_complex_types(val, shared);
    bool created;
    HashMember* om = findCreateMemberFor(key, v, xsink, created);
    hash_assignment_priv ha(*this, om, created);
    old = ha.swap(v);
    return 0;
}

int qore_hash_private::mergeMember(const char* key, const QoreValue& val, QoreSharedCopies& shared,
        SafeDerefHelper& sdh, ExceptionSink* xsink) {
    if (!storesPlainValues()) {
        setKeyValue(key, val.refSelf(), sdh, xsink);
        return 0;
    }
    QoreValue old;
    if (swapMergedValue(key, val, shared, old, xsink)) {
        return -1;
    }
    sdh.deref(old);
    return 0;
}

int qore_hash_private::mergeMember(const char* key, const QoreValue& val, QoreSharedCopies& shared,
        SafeDerefHelper& sdh, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    // the policy is about conversions to the type of the hash
    if (storesPlainValues()) {
        return mergeMember(key, val, shared, sdh, xsink);
    }
    setKeyValue(key, val.refSelf(), sdh, xsink, policy);
    return 0;
}

void qore_hash_private::merge(const qore_hash_private& h, ExceptionSink* xsink) {
    // a hash freed under a weak reference cannot be changed (qore#7199)
    if (checkValid(xsink)) {
        return;
    }
    // the values are converted and replace others meanwhile, which can run code
    ReferenceHolder<QoreHashNode> src_copy(h.copyIfDesignated(), xsink);
    const qore_hash_private* src = src_copy ? src_copy->priv : &h;
    QoreSharedCopies shared;
    size_t count = 0;
    for (auto& i : src->member_list) {
        if (++count % 100 == 0 && qore_check_cancel(xsink, "hash merge")) {
            return;
        }
        if (!storesPlainValues()) {
            setKeyValue(i->key, i->val.refSelf(), xsink);
            continue;
        }
        QoreValue old;
        if (swapMergedValue(i->key.c_str(), i->val, shared, old, xsink)) {
            return;
        }
        old.discard(xsink);
    }
}

void qore_hash_private::mergeNative(const qore_hash_private& h, ExceptionSink* xsink) {
    // a hash freed under a weak reference cannot be changed (qore#7199)
    if (checkValid(xsink)) {
        return;
    }
    // the values are converted and replace others meanwhile, which can run code
    ReferenceHolder<QoreHashNode> src_copy(h.copyIfDesignated(), xsink);
    const qore_hash_private* src = src_copy ? src_copy->priv : &h;
    QoreSharedCopies shared;
    for (auto& i : src->member_list) {
        hash_assignment_priv ha(*this, i->key.c_str());
        // no limits are checked: the operators that copy values without their complex types use merge()
        if (storesPlainValues()) {
            ha.swap(copy_strip_complex_types(i->val, shared)).discard(xsink);
        } else {
            ha.assignNative(i->val.refSelf(), xsink);
        }
    }
}

void qore_hash_private::merge(const qore_hash_private& h, SafeDerefHelper& sdh, ExceptionSink* xsink) {
    // a hash freed under a weak reference cannot be changed (qore#7199)
    if (checkValid(xsink)) {
        return;
    }
    // the values are converted and replace others meanwhile, which can run code
    ReferenceHolder<QoreHashNode> src_copy(h.copyIfDesignated(), xsink);
    const qore_hash_private* src = src_copy ? src_copy->priv : &h;
    if (src_copy) {
        // released after the locks: it can hold the last reference to a value that was replaced meanwhile
        sdh.add(*src_copy);
        src_copy.release();
    }
    QoreSharedCopies shared;
    size_t count = 0;
    for (auto& i : src->member_list) {
        if (++count % 100 == 0 && qore_check_cancel(xsink, "hash merge")) {
            return;
        }
        if (mergeMember(i->key.c_str(), i->val, shared, sdh, xsink)) {
            return;
        }
    }
}

void qore_hash_private::merge(const qore_hash_private& h, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    // a hash freed under a weak reference cannot be changed (qore#7199)
    if (checkValid(xsink)) {
        return;
    }
    // the values are converted and replace others meanwhile, which can run code
    ReferenceHolder<QoreHashNode> src_copy(h.copyIfDesignated(), xsink);
    const qore_hash_private* src = src_copy ? src_copy->priv : &h;
    if (src_copy) {
        // released after the locks: it can hold the last reference to a value that was replaced meanwhile
        sdh.add(*src_copy);
        src_copy.release();
    }
    QoreSharedCopies shared;
    size_t count = 0;
    for (auto& i : src->member_list) {
        if (++count % 100 == 0 && qore_check_cancel(xsink, "hash merge")) {
            return;
        }
        if (mergeMember(i->key.c_str(), i->val, shared, sdh, xsink, policy)) {
            return;
        }
    }
}

int qore_hash_private::getLValue(const char* key, LValueHelper& lvh, bool for_remove, ExceptionSink* xsink) {
    if (checkValid(xsink)) {
        return -1;
    }

    const QoreTypeInfo* memTypeInfo = nullptr;

    if (hashdecl) {
        const HashDeclMemberInfo* m = typed_hash_decl_private::get(*hashdecl)->findMember(key);
        if (!m) {
            checkLValueKey(key, xsink);
            lvh.clearPtr();
            return -1;
        }

        memTypeInfo = m->getTypeInfo();
    } else if (complexTypeInfo) {
        memTypeInfo = QoreTypeInfo::getUniqueReturnComplexHash(complexTypeInfo);
    }

    HashMember* m = findMember(key);
    if (!m) {
        if (for_remove) {
            return -1;
        }
        m = findCreateMember(key);
        // the key was created for this assignment; a rejected assignment removes it again.  A hashdecl member is
        // declared by the hashdecl and must stay, even when the hash did not hold it yet
        if (!hashdecl) {
            lvh.trackVivifiedKey(this, key);
        }
    }

    //printd(5, "qore_hash_private::getLValue() this: %p hd: %p ct: %p key: '%s' type: '%s'\n", this, hashdecl,
    //    complexTypeInfo, key, QoreTypeInfo::getName(memTypeInfo));

    lvh.resetValue(m->val, memTypeInfo);
    if (memTypeInfo) {
        lvh.setHashKey(m->key.c_str(), hashdecl);
    }
    return 0;
}

int qore_hash_private::parseInitHashInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
        QoreParseListNode* args, QoreValue& arg, int& err) {
    assert(!parse_context.typeInfo);

    if (!args || args->empty()) {
        return -1;
    }

    if (args->hasNamedArgs()) {
        parseException(*loc, "PARSE-TYPE-ERROR", "named arguments are not supported for typed hash initialization");
        err = -1;
        return -1;
    }

    if (args->size() > 1) {
        parse_error(*loc, "illegal arguments to typed hash initialization; a single hash argument is expected; %d " \
            "arguments supplied instead", (int)args->size());
        err = -1;
        return -1;
    }

    // initialize argument
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);
    if (parse_init_value(args->getReference(0), parse_context) && !err) {
        err = -1;
        return -1;
    }
    arg = args->get(0);

    if (!err && !QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_HASH)) {
        parse_error(*loc, "illegal argument to typed hash initialization; a single hash argument is expected; got " \
            "type '%s' instead", QoreTypeInfo::getName(parse_context.typeInfo));
        if (!err) {
            err = -1;
        }
        return -1;
    }

    return 0;
}

int qore_hash_private::parseInitComplexHashInitialization(const QoreProgramLocation* loc,
        QoreParseContext& parse_context, QoreParseListNode* args) {
    //int lvids = 0;
    //const QoreTypeInfo* argTypeInfo = nullptr;
    QoreValue arg{};
    const QoreTypeInfo* ti = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    int err = 0;
    if (!parseInitHashInitialization(loc, parse_context, args, arg, err)) {
        if (parseCheckComplexHashInitialization(loc, ti, parse_context.typeInfo, arg, "initialize", true) && !err) {
            err = -1;
        }
    }
    return err;
}

int qore_hash_private::parseCheckComplexHashInitialization(const QoreProgramLocation* loc,
        const QoreTypeInfo* valueTypeInfo, const QoreTypeInfo* argTypeInfo, QoreValue exp, const char* context_action,
        bool strict_check) {
    const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(argTypeInfo);
    if (hd) {
        return typed_hash_decl_private::get(*hd)->parseCheckComplexHashAssignment(loc, valueTypeInfo);
    }

    const QoreTypeInfo* vti2 = QoreTypeInfo::getUniqueReturnComplexHash(argTypeInfo);
    if (vti2) {
        if (!QoreTypeInfo::hasType(vti2)) {
            switch (exp.getType()) {
                case NT_HASH: {
                    ConstHashIterator i(exp.get<const QoreHashNode>());
                    while (i.next()) {
                        const QoreTypeInfo* eti = i.get().getFullTypeInfo();
                        if (!QoreTypeInfo::parseAccepts(valueTypeInfo, eti)) {
                            parse_error(*loc, "cannot %s 'hash<string, %s>' from a hash typed with incompatible "
                                "value type '%s' assigned to key '%s'",
                                context_action, QoreTypeInfo::getName(valueTypeInfo), QoreTypeInfo::getName(eti),
                                i.getKey());
                            return -1;
                        }
                    }
                }
            }
        } else if (!QoreTypeInfo::parseAccepts(valueTypeInfo, vti2)) {
            parse_error(*loc, "cannot %s 'hash<string, %s>' from a hash typed with incompatible value type '%s'",
                context_action, QoreTypeInfo::getName(valueTypeInfo),
            QoreTypeInfo::getName(vti2));
            return -1;
        }
    } else {
        return parseCheckTypedAssignment(loc, exp, valueTypeInfo, context_action, strict_check);
    }

    return 0;
}

int qore_hash_private::parseCheckTypedAssignment(const QoreProgramLocation* loc, QoreValue arg,
        const QoreTypeInfo* vti, const char* context_action, bool strict_check) {
    int err = 0;
    switch (arg.getType()) {
        case NT_HASH: {
            ConstHashIterator i(arg.get<const QoreHashNode>());
            while (i.next()) {
                const QoreTypeInfo* kti = i.get().getTypeInfo();
                bool may_not_match = false;
                qore_type_result_e res = QoreTypeInfo::parseAccepts(vti, kti, may_not_match);
                if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                    continue;
                parse_error(*loc, "cannot %s 'hash<string, %s>' from key '%s' of a hash with incompatible value " \
                    "type '%s'", context_action, QoreTypeInfo::getName(vti), i.getKey(), QoreTypeInfo::getName(kti));
                if (!err) {
                    err = -1;
                }
            }
            break;
        }
        case NT_PARSE_HASH: {
            const QoreParseHashNode* phn = arg.get<const QoreParseHashNode>();
            const QoreParseHashNode::nvec_t& keys = phn->getKeys();
            const QoreParseHashNode::tvec_t& vtypes = phn->getValueTypes();
            assert(keys.size() == vtypes.size());

            for (unsigned i = 0; i < vtypes.size(); ++i) {
                const QoreTypeInfo* vti2 = vtypes[i];
                bool may_not_match = false;
                qore_type_result_e res = QoreTypeInfo::parseAccepts(vti, vti2, may_not_match);
                if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                    continue;
                QoreValue kn = keys[i];
                if (kn.getType() == NT_STRING) {
                    QoreStringValueHelper key(kn);
                    parse_error(*loc, "cannot %s 'hash<string, %s>' from key '%s' of a hash with incompatible " \
                        "value type '%s'", context_action, QoreTypeInfo::getName(vti), key->c_str(),
                        QoreTypeInfo::getName(vti2));
                } else {
                    parse_error(*loc, "cannot %s 'hash<string, %s>' from element value %d/%d of a hash with " \
                        "incompatible value type '%s'", context_action, QoreTypeInfo::getName(vti), (int)(i + 1),
                        (int)vtypes.size(), QoreTypeInfo::getName(vti2));
                }
                if (!err) {
                    err = -1;
                }
            }
            break;
        }
        default:
            break;
    }
    return err;
}

QoreHashNode* qore_hash_private::newComplexHash(const QoreTypeInfo* typeInfo, const QoreParseListNode* args,
        ExceptionSink* xsink) {
    assert(!args || args->empty() || args->size() == 1);

    QoreHashNode* init = nullptr;

    if (args && !args->empty()) {
        ValueEvalOptimizedRefHolder a(args->get(0), xsink);
        if (*xsink)
            return nullptr;

        if (a->getType() != NT_HASH) {
            xsink->raiseException("HASH-INIT-ERROR", "typed hash initializer value must be a hash; got type '%s' "
                "instead", a->getTypeName());
            return nullptr;
        }

        init = a.takeReferencedNode<QoreHashNode>();
    }

    return makeNewValid(newComplexHashFromHash(typeInfo, init, xsink, true));
}

QoreHashNode* qore_hash_private::newComplexHash(const QoreTypeInfo* typeInfo, const QoreParseListNode* args,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    assert(!args || args->empty() || args->size() == 1);

    QoreHashNode* init = nullptr;

    if (args && !args->empty()) {
        ValueEvalOptimizedRefHolder a(args->get(0), xsink);
        if (*xsink)
            return nullptr;

        if (a->getType() != NT_HASH) {
            xsink->raiseException("HASH-INIT-ERROR", "typed hash initializer value must be a hash; got type '%s' "
                "instead", a->getTypeName());
            return nullptr;
        }

        init = a.takeReferencedNode<QoreHashNode>();
    }

    return makeNewValid(newComplexHashFromHash(typeInfo, init, xsink, true, policy));
}

QoreHashNode* qore_hash_private::newComplexHashFromHash(const QoreTypeInfo* typeInfo, QoreHashNode* init_hash,
        ExceptionSink* xsink, bool coerce_values) {
    return newComplexHashFromHashImpl<false>(typeInfo, init_hash, xsink, coerce_values, {});
}

QoreHashNode* qore_hash_private::newComplexHashFromHash(const QoreTypeInfo* typeInfo, QoreHashNode* init_hash,
        ExceptionSink* xsink, bool coerce_values, LexicalSemanticPolicy policy) {
    return newComplexHashFromHashImpl<true>(typeInfo, init_hash, xsink, coerce_values, policy);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreHashNode* qore_hash_private::newComplexHashFromHashImpl(const QoreTypeInfo* typeInfo, QoreHashNode* init_hash,
        ExceptionSink* xsink, bool coerce_values, LexicalSemanticPolicy policy) {
    ReferenceHolder<QoreHashNode> init(init_hash, xsink);
    // the hash converted, if weak references designate it
    ReferenceHolder<QoreHashNode> designated(xsink);

    if (QoreTypeInfo::isRefused(typeInfo)) [[unlikely]] {
        qore_raise_type_limit_error(xsink, "make", "hash", typeInfo);
        return nullptr;
    }
    // the weak references are tested before the count (see q_apply_no_narrow_hash_type())
    const bool weak = init && weakShared(**init);
    if (!init) {
        init = new QoreHashNode;
    } else if (!init->is_unique()) {
        init = init->copy();
    } else if (weak) [[unlikely]] {
        // they can change it while it is converted (see takeConverted())
        designated = init.release();
        init = designated->copy();
    }
    // mark new hash with new type
    assert(init->is_unique());

    if (coerce_values || !init->priv->valid) {
        if (!init->priv->hashdecl && init->priv->complexTypeInfo
                && QoreTypeInfo::acceptsInputUnchecked(typeInfo, init->priv->complexTypeInfo)) {
            // a hash whose value type is accepted unchecked already has values of the target value type (qore#10115)
            coerce_values = false;
        } else if (!init->priv->valid && (init->priv->hashdecl || !init->priv->complexTypeInfo
                || !QoreTypeInfo::equal(get_or_nothing_type_check(init->priv->complexTypeInfo),
                    get_or_nothing_type_check(typeInfo)))) {
            // the hash converted to another type is a new hash, which can be changed also when the hash it was
            // converted from was freed under a weak reference (qore#7199; see copyFreedState()); a hash that keeps its
            // type, also as the or-nothing type of an or-nothing cast (qore#6174), is the same hash
            init->priv->valid = true;
        }
    }
    init->priv->complexTypeInfo = typeInfo;
    // Clear any hashdecl binding - complex hash types use complexTypeInfo, not hashdecl
    if (init->priv->hashdecl) {
        init->priv->setHashDecl(nullptr);
    }

    // Apply value type coercion if the hash has a typed value type
    // (e.g. hash<string, softint> converts "23" -> 23).  Use the same
    // assignment path as normal hash stores so hashdecl and complex-hash
    // metadata is preserved instead of being collapsed to the base NT_HASH.
    const QoreTypeInfo* vti = coerce_values ? QoreTypeInfo::getReturnComplexHashOrNothing(typeInfo) : nullptr;
    if (QoreTypeInfo::hasType(vti)) {
        QorePlainElementCopies copies(vti);
        HashIterator i(*init);
        while (i.next()) {
            HashAssignmentHelper hah(i);
            QoreValue qv(hash_assignment_priv::get(hah)->swap(QoreValue()));
            if (copies.convert(qv, xsink)) {
                hash_assignment_priv::get(hah)->swap(qv);
                return nullptr;
            }
            bool accepted;
            if constexpr (Lexical) {
                accepted = QoreTypeInfo::retypeValue(qv, vti, xsink, policy);
            } else {
                accepted = QoreTypeInfo::retypeValue(qv, vti, xsink);
            }
            if (!accepted) {
                hash_assignment_priv::get(hah)->swap(qv);
                return nullptr;
            }
            if constexpr (Lexical) {
                QoreTypeInfo::acceptInputKey(vti, i.getKey(), qv, xsink, policy);
            } else {
                QoreTypeInfo::acceptInputKey(vti, i.getKey(), qv, xsink);
            }
            hash_assignment_priv::get(hah)->swap(qv);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    if (designated) [[unlikely]] {
        takeConverted(**designated, **init);
        return designated.release();
    }
    return init.release();
}

int qore_hash_private::checkLValueKey(const char* key, ExceptionSink* xsink) const {
    if (hashdecl && !typed_hash_decl_private::get(*hashdecl)->findMember(key)) {
        xsink->raiseException("INVALID-MEMBER", "'%s' is not a registered member of hashdecl '%s'", key,
            hashdecl->getName());
        return -1;
    }

    return 0;
}

int qore_hash_private::checkKey(const char* key, ExceptionSink* xsink) const {
    if (hashdecl && !typed_hash_decl_private::get(*hashdecl)->findMember(key)) {
        xsink->raiseException("INVALID-MEMBER", "error accessing unknown member '%s' of hashdecl '%s'", key,
            hashdecl->getName());
        return -1;
    }

    return 0;
}

QoreValue qore_hash_private::getKeyValueExistence(const char* key, bool& exists, ExceptionSink* xsink) const {
    assert(key);

    if (checkKey(key, xsink)) {
        exists = false;
        return QoreValue();
    }

    return getKeyValueExistenceIntern(key, exists);
}

QoreValue qore_hash_private::getKeyValueExistenceIntern(const char* key, bool& exists) const {
    const HashMember* m = findMember(key);

    if (m) {
        exists = true;
        return m->val;
    }

    exists = false;
    return QoreValue();
}

QoreValue qore_hash_private::getKeyValueIntern(const char* key) const {
    const HashMember* m = findMember(key);
    return m ? m->val : QoreValue();
}

QoreValue qore_hash_private::getKeyValuePrehashed(const char* key, size_t hash, ExceptionSink* xsink) const {
    bool exists;
    return getKeyValueExistencePrehashed(key, hash, exists, xsink);
}

QoreValue qore_hash_private::getKeyValueExistencePrehashed(const char* key, size_t hash,
        bool& exists, ExceptionSink* xsink) const {
    if (checkKey(key, xsink)) {
        exists = false;
        return QoreValue();
    }
    return getKeyValueExistencePrehashedIntern(key, hash, exists);
}

QoreValue qore_hash_private::getKeyValueExistencePrehashedIntern(const char* key, size_t hash,
        bool& exists) const {
    const HashMember* m = findMemberPrehashed(key, hash);
    if (m) {
        exists = true;
        return m->val;
    }
    exists = false;
    return QoreValue();
}

#ifdef DEBUG
//! the number of hashes that the current thread has created; see q_get_hash_create_count()
static thread_local int64 hash_create_count = 0;

int64 q_get_hash_create_count() {
    return hash_create_count;
}
#endif

QoreHashNode::QoreHashNode() : AbstractQoreNode(NT_HASH, true, false), priv(new qore_hash_private) {
#ifdef DEBUG
    ++hash_create_count;
#endif
}

QoreHashNode::QoreHashNode(const TypedHashDecl* hd, ExceptionSink* xsink) : QoreHashNode() {
    priv->setHashDecl(hd);
    // C++ code can create a hash of another Program's own hashdecl (see typed_hash_decl_private::needsInitEntry())
    const typed_hash_decl_private* hdp = typed_hash_decl_private::get(*hd);
    QoreDeclaringProgramHelper src_pgm_helper;
    if (hdp->enterSourceProgramsForApi(src_pgm_helper, nullptr, nullptr, xsink)) {
        return;
    }
    try {
        hdp->initHash(this, nullptr, xsink);
    } catch (...) {
        // memory that cannot be allocated for a member (std::bad_alloc) leaves the members created before it; the
        // delegated constructor has completed, so the destructor runs when the exception leaves this constructor,
        // and it frees no members: they are released here (qore#8743)
        ExceptionSink local_xsink;
        priv->clear(xsink ? xsink : &local_xsink);
        throw;
    }
}

QoreHashNode::QoreHashNode(const QoreTypeInfo* valueTypeInfo) : QoreHashNode() {
    if (valueTypeInfo == autoTypeInfo) {
        priv->complexTypeInfo = autoHashTypeInfo;
    } else if (QoreTypeInfo::hasType(valueTypeInfo)) {
        priv->complexTypeInfo = qore_get_complex_hash_type(valueTypeInfo);
    }
}

QoreHashNode::~QoreHashNode() {
#ifdef DEBUG
    qore_debug_check_freed_node_not_opaque_target(this);
#endif
    delete priv;
}

QoreHashNode* QoreHashNode::realCopy() const {
    return copy();
}

QoreValue QoreHashNode::getKeyValue(const char* key) const {
    return priv->getKeyValueIntern(key);
}

QoreValue QoreHashNode::getKeyValueExistence(const char* key, bool& exists, ExceptionSink* xsink) const {
    return priv->getKeyValueExistence(key, exists, xsink);
}

QoreValue QoreHashNode::getKeyValueExistence(const char* key, bool& exists) const {
    return priv->getKeyValueExistenceIntern(key, exists);
}

QoreValue QoreHashNode::getKeyValue(const char* key, ExceptionSink* xsink) const {
    bool exists;
    return getKeyValueExistence(key, exists, xsink);
}

void QoreHashKeyHelper::setupSlow(const QoreString& str, ExceptionSink* xsink) {
    tmp.reset(str.convertEncoding(QCS_DEFAULT, xsink));
    if (!tmp) {
        assert(*xsink);
        valid = false;
        return;
    }
    key = tmp->c_str();
    len = tmp->size();
    checkNul(xsink);
}

void QoreHashKeyHelper::setupSlow(const QoreValue& n, ExceptionSink* xsink) {
    QoreStringValueHelper str(n, QCS_DEFAULT, xsink);
    if (*xsink) {
        valid = false;
        return;
    }
    assert(str);
    assert((*str)->getEncoding() == QCS_DEFAULT || usableAsIs(**str));
    if (str.is_temp()) {
        tmp.reset(str.giveString());
        key = tmp->c_str();
        len = tmp->size();
    } else {
        // the string belongs to the value, which outlives this object
        key = (*str)->c_str();
        len = (*str)->size();
    }
    checkNul(xsink);
}

int QoreHashKeyHelper::getConstKey(const QoreValue& n, std::string& name) {
    ExceptionSink xsink;
    QoreHashKeyHelper key(n, &xsink);
    if (xsink) {
        // the key is evaluated at runtime instead, where the error is raised in the code's context
        xsink.clear();
        return -1;
    }
    name.assign(key.c_str(), key.size());
    return 0;
}

QoreStringNode* QoreHashKeyHelper::getConstKeyNulError(const QoreValue& n) {
    // the string can be held in the value itself, also as the base value of an enum value; a value that is not a string
    // gives no string
    QoreStringDataHelper str(n);
    return str && strlen(str.c_str()) != str.size() ? getNulKeyDesc(str.c_str(), str.size()) : nullptr;
}

void QoreHashKeyHelper::concatEscapedKey(QoreString& str, const char* key, size_t len) {
    // the key is shown with at most its first 64 characters, with control characters, quotes and backslashes
    // escaped, so that the NUL character and where it is can be seen
    static constexpr size_t max_chars = 64;
    bool invalid = false;
    size_t show = QCS_DEFAULT->getByteLen(key, key + len, max_chars, invalid);
    if (invalid || show > len) {
        show = len < max_chars ? len : max_chars;
    }
    for (size_t i = 0; i < show; ++i) {
        unsigned char c = static_cast<unsigned char>(key[i]);
        if (c < 0x20 || c == 0x7f) {
            str.sprintf("\\x%02x", c);
        } else if (c == '"' || c == '\\') {
            str.concat('\\');
            str.concat(static_cast<char>(c));
        } else {
            str.concat(static_cast<char>(c));
        }
    }
    if (show < len) {
        str.concat("...");
    }
}

QoreStringNode* QoreHashKeyHelper::getNulKeyDesc(const char* key, size_t len) {
    const char* nul = static_cast<const char*>(memchr(key, '\0', len));
    assert(nul);
    size_t offset = nul - key;
    QoreStringNode* desc = new QoreStringNode("key \"");
    concatEscapedKey(*desc, key, len);
    desc->sprintf("\" contains a NUL character at byte offset %zu; a hash key or object member name cannot contain a "
        "NUL character", offset);
    return desc;
}

int QoreHashNode::checkKey(const char* key, size_t len, ExceptionSink* xsink) {
    assert(xsink);
    // the key need not be NUL-terminated (ex: a std::string_view into a buffer)
    if (!memchr(key, '\0', len)) {
        return 0;
    }
    xsink->raiseException("HASH-KEY-ERROR", QoreHashKeyHelper::getNulKeyDesc(key, len));
    return -1;
}

int QoreHashNode::checkKey(const char* key, size_t len, const char* err, const char* what, ExceptionSink* xsink) {
    assert(xsink);
    assert(err && what);
    const char* nul = static_cast<const char*>(memchr(key, '\0', len));
    if (!nul) {
        return 0;
    }
    QoreStringNode* desc = new QoreStringNode;
    desc->sprintf("%s \"", what);
    QoreHashKeyHelper::concatEscapedKey(*desc, key, len);
    desc->sprintf("\" contains a NUL character at byte offset %zu, which a Qore hash key cannot hold",
        static_cast<size_t>(nul - key));
    xsink->raiseException(err, desc);
    return -1;
}

QoreValue QoreHashNode::getKeyValueExistence(const QoreString& key, bool& exists, ExceptionSink* xsink) const {
    QoreHashKeyHelper tmp(key, xsink);
    if (*xsink) {
        exists = false;
        return QoreValue();
    }
    return getKeyValueExistence(tmp.c_str(), exists, xsink);
}

QoreValue qore_hash_private::getReferencedKeyValue(const QoreString& key, ExceptionSink* xsink) const {
    QoreHashKeyHelper tmp(key, xsink);
    return *xsink ? QoreValue() : getReferencedKeyValue(tmp.c_str(), xsink);
}

QoreValue QoreHashNode::getKeyValue(const QoreString& key, ExceptionSink* xsink) const {
    QoreHashKeyHelper tmp(key, xsink);
    return *xsink ? QoreValue() : getKeyValue(tmp.c_str(), xsink);
}

// performs a lexical compare, return -1, 0, or 1 if the "this" value is less than, equal, or greater than
// the "val" passed
//DLLLOCAL virtual int compare(const AbstractQoreNode* val) const;
// the type passed must always be equal to the current type
bool QoreHashNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    if (!v || v->getType() != NT_HASH) {
        return false;
    }

    return !compareSoft(reinterpret_cast<const QoreHashNode*>(v), xsink);
}

bool QoreHashNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    if (!v || v->getType() != NT_HASH) {
        return false;
    }

    return !compareHard(reinterpret_cast<const QoreHashNode*>(v), xsink);
}

const char* QoreHashNode::getTypeName() const {
    return qore_hash_type_name;
}

const char* QoreHashNode::getFirstKey() const  {
    return priv->getFirstKey();
}

const char* QoreHashNode::getLastKey() const {
    return priv->getLastKey();
}

// deprecated
int64 QoreHashNode::getKeyAsBigInt(const char* key, bool &found) const {
    return priv->getKeyAsBigInt(key, found);
}

// deprecated
bool QoreHashNode::getKeyAsBool(const char* key, bool &found) const {
    return priv->getKeyAsBool(key, found);
}

void QoreHashNode::deleteKey(const QoreString* key, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    QoreHashKeyHelper tmp(*key, xsink);
    if (*xsink) {
        return;
    }

    priv->deleteKey(tmp.c_str(), xsink);
}

QoreValue qore_hash_private::takeRemovedKey(const char* key, ExceptionSink* xsink) {
    bool exists;
    QoreValue rv = takeKeyValueIntern(key, exists);
    if (!exists) {
        checkRemovalValid(xsink);
    }
    return rv;
}

QoreValue QoreHashNode::takeKeyValue(const char* key) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    return priv->takeKeyValueIntern(key);
}

void QoreHashNode::removeKey(const QoreString* key, ExceptionSink* xsink) {
   assert(reference_count() == 1 || priv->weakChangeAllowed());
   QoreHashKeyHelper tmp(*key, xsink);
   if (*xsink)
      return;

   priv->removeKey(tmp.c_str(), xsink);
}

int QoreHashNode::setKeyValue(const char* key, QoreValue value, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    // see QoreListNode::setEntry(): a hash whose last reference was released cannot be changed
    if (!priv->valid) {
        if (xsink) {
            priv->checkValid(xsink);
        }
        value.discard(xsink);
        return -1;
    }
    // the value is released if its member cannot be created (qore#7763)
    bool created;
    HashMember* om = priv->findCreateMemberFor(key, value, xsink, created);
    hash_assignment_priv ha(*priv, om, created);
    // report the outcome of THIS assignment; deriving it from the sink state would report a spurious failure
    // whenever the caller's sink already held an unrelated exception
    return ha.assignNative(value, xsink);
}

int qore_hash_private::setKeyValueCanonical(QoreHashNode& hash, const char* key, QoreValue value, ExceptionSink* xsink) {
    qore_hash_private* hp = qore_hash_private::get(hash);
    assert(hash.reference_count() == 1 || hp->weakChangeAllowed());
    // see QoreListNode::setEntry(): a hash whose last reference was released cannot be changed
    if (!hp->valid) {
        if (xsink) {
            hp->checkValid(xsink);
        }
        value.discard(xsink);
        return -1;
    }
    // the value is released if its member cannot be created (qore#7763)
    bool created;
    HashMember* om = hp->findCreateMemberFor(key, value, xsink, created);
    hash_assignment_priv ha(*hp, om, created);
    // report the outcome of THIS assignment; deriving it from the sink state would report a spurious failure
    // whenever the caller's sink already held an unrelated exception
    QoreValue old;
    int rc = ha.assignTakeOld(value, old, xsink);
    // last, also a value that was not assigned: a destructor that this runs can remove the member
    old.discard(xsink);
    return rc;
}

int qore_hash_private::setKeyValueCanonicalBorrowed(QoreHashNode& hash, const char* key, const QoreValue& value,
        ExceptionSink* xsink, QoreValue* res) {
    qore_hash_private* hp = qore_hash_private::get(hash);
    assert(hash.reference_count() == 1 || hp->weakChangeAllowed());
    // see QoreListNode::setEntry(): a hash whose last reference was released cannot be changed
    if (!hp->valid) {
        if (xsink) {
            hp->checkValid(xsink);
        }
        return -1;
    }
    // the member is created before the reference is taken: a std::bad_alloc from its creation leaves the value to
    // the caller, and assign() takes the reference into a holder first, which releases it on any later failure
    // (qore#7466)
    hash_assignment_priv ha(*hp, key);
    QoreValue old;
    int rc = ha.assignTakeOld(value.refSelf(), old, xsink, QLVTS_Hash);
    if (!rc && res) {
        *res = (*ha).refSelf();
    }
    // last, also a value that was not assigned: a destructor that this runs can remove the member
    old.discard(xsink);
    return rc;
}

int qore_hash_private::setKeyValueKeepType(QoreHashNode& hash, const char* key, const QoreValue& value,
        const QoreTypeInfo* common_type, QoreValue& stored, ExceptionSink* xsink) {
    qore_hash_private* hp = qore_hash_private::get(hash);
    // no other code can see the hash
    assert(hash.reference_count() == 1);
    assert(hp->valid);
    // see setKeyValueCanonicalBorrowed()
    hash_assignment_priv ha(*hp, key);
    // released last, after the type is kept, which can fail to allocate memory
    ValueHolder old(xsink);
    if (ha.assignTakeOld(value.refSelf(), *old, xsink, QLVTS_Hash)) {
        return -1;
    }
    stored = *ha;
    if (!old->isNothing()) {
        hp->keepCommonType(common_type);
    }
    return 0;
}

int qore_hash_private::setKeyValueLexical(QoreHashNode& hash, const char* key, QoreValue value, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    assert(hash.reference_count() == 1 || hash.priv->weakChangeAllowed());
    // see QoreListNode::setEntry(): a hash whose last reference was released cannot be changed
    if (!hash.priv->valid) {
        if (xsink) {
            hash.priv->checkValid(xsink);
        }
        value.discard(xsink);
        return -1;
    }
    SafeDerefHelper sdh(xsink);
    // the value is released if its member cannot be created (qore#7763)
    bool created;
    HashMember* om = hash.priv->findCreateMemberFor(key, value, xsink, created);
    hash_assignment_priv ha(*hash.priv, om, created);
    // report the outcome of THIS assignment; deriving it from the sink state would report a spurious failure
    // whenever the caller's sink already held an unrelated exception
    return ha.assign(value, sdh, xsink, policy);
}

//! the body of setMappedKeyValue() and setLiteralKeyValue(); \a stored is nullptr if the value stored is not needed
template <bool Lexical>
static QORE_INTERN_ALWAYS_INLINE int qore_hash_set_key_value_keep_type(QoreHashNode& hash, const char* key,
        QoreValue value, const QoreTypeInfo* common_type, QoreValue* stored, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    qore_hash_private* hp = qore_hash_private::get(hash);
    // no other code can see the hash
    assert(hash.reference_count() == 1);
    assert(hp->valid);
    // the value is released if its member cannot be created (qore#7763)
    bool created;
    HashMember* om = hp->findCreateMemberFor(key, value, xsink, created);
    hash_assignment_priv ha(*hp, om, created);
    if constexpr (Lexical) {
        // before the assignment, which releases a value that cannot raise an exception at once
        if (!created) {
            ValueHolder val(value, xsink);
            hp->keepCommonType(common_type);
            value = val.release();
        }
        SafeDerefHelper sdh(xsink);
        if (ha.assign(value, sdh, xsink, policy)) {
            return -1;
        }
        if (stored) {
            *stored = *ha;
        }
    } else if (created) {
        // the common case: no value is replaced
        QoreValue old;
        if (ha.assignTakeOld(value, old, xsink)) {
            // the value that was refused
            old.discard(xsink);
            return -1;
        }
        assert(old.isNothing());
        if (stored) {
            *stored = *ha;
        }
    } else {
        // released last, after the type is kept, which can fail to allocate memory
        ValueHolder old(xsink);
        if (ha.assignTakeOld(value, *old, xsink)) {
            return -1;
        }
        if (stored) {
            *stored = *ha;
        }
        hp->keepCommonType(common_type);
    }
    return 0;
}

template <bool Lexical>
int qore_hash_private::setMappedKeyValue(QoreHashNode& hash, const char* key, QoreValue value,
        const QoreTypeInfo* common_type, QoreValue& stored, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    return qore_hash_set_key_value_keep_type<Lexical>(hash, key, value, common_type, &stored, xsink, policy);
}

template <bool Lexical>
int qore_hash_private::setLiteralKeyValue(QoreHashNode& hash, const char* key, QoreValue value,
        const QoreTypeInfo* common_type, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    return qore_hash_set_key_value_keep_type<Lexical>(hash, key, value, common_type, nullptr, xsink, policy);
}

template int qore_hash_private::setMappedKeyValue<false>(QoreHashNode& hash, const char* key, QoreValue value,
    const QoreTypeInfo* common_type, QoreValue& stored, ExceptionSink* xsink, LexicalSemanticPolicy policy);
template int qore_hash_private::setMappedKeyValue<true>(QoreHashNode& hash, const char* key, QoreValue value,
    const QoreTypeInfo* common_type, QoreValue& stored, ExceptionSink* xsink, LexicalSemanticPolicy policy);
template int qore_hash_private::setLiteralKeyValue<false>(QoreHashNode& hash, const char* key, QoreValue value,
    const QoreTypeInfo* common_type, ExceptionSink* xsink, LexicalSemanticPolicy policy);
template int qore_hash_private::setLiteralKeyValue<true>(QoreHashNode& hash, const char* key, QoreValue value,
    const QoreTypeInfo* common_type, ExceptionSink* xsink, LexicalSemanticPolicy policy);

int qore_hash_private::setKeyValueAsStored(QoreHashNode& hash, const char* key, QoreValue value,
        ExceptionSink* xsink) {
    // a deleted object is no value for the member's type, which would refuse it (qore#7760, qore#7779): it is kept
    // as the object that the runtime API was given; any object is stored without the member's type check, as its
    // state can change between a check of it and the assignment, which checks it again (another thread can delete
    // it); any other value is assigned as usual
    if (value.getType() == NT_OBJECT) {
        bool created;
        HashMember* om = hash.priv->findCreateMemberFor(key, value, xsink, created);
        hash_assignment_priv ha(*hash.priv, om, created);
        // a value that the member had is released as an assignment releases it
        ValueHolder old(ha.swap(value), xsink);
        return 0;
    }
    return hash.setKeyValue(key, value, xsink);
}

void qore_hash_private::discardUnstoredValue(QoreValue value, ExceptionSink* xsink) {
    if (xsink) {
        value.discard(xsink);
        return;
    }
    ExceptionSink xs;
    value.discard(&xs);
}

QoreHashNode* qore_hash_private::copyStripped() const {
    assertNotReleasing();
    QoreWeakReadGuard guard(weak_holders);
    QoreHashNode* h = new QoreHashNode;
    qore_hash_private& hp = *h->priv;
    try {
        bool copy_layout = hp.reserveForCopy(*this);
        // one for all members: they can share their values
        QoreSharedCopies shared;
        // copy all members to new object
        for (const HashMember* i : member_list) {
            HashMember* om = hp.createMemberKnownAbsent(*i, copy_layout);
            hp.setNewMemberValue(om, copy_strip_complex_types(i->val, shared));
        }
    } catch (...) {
        releaseFailedCopy(h);
        throw;
    }
    copyFreedState(hp);
    return h;
}

void qore_hash_private::copyInternOrRelease(QoreHashNode* h) const {
    try {
        copyIntern(*h->priv);
    } catch (...) {
        releaseFailedCopy(h);
        throw;
    }
}

void qore_hash_private::releaseFailedCopy(QoreHashNode* h) {
    // the members hold references of their own to the values of the hash copied
    ExceptionSink xsink;
    h->deref(&xsink);
}

int QoreHashNode::setKeyValue(const QoreString& key, QoreValue value, ExceptionSink* xsink) {
    assert(xsink);
    QoreHashKeyHelper tmp(key, xsink);
    if (*xsink) {
        value.discard(xsink);
        return -1;
    }

    return setKeyValue(tmp.c_str(), value, xsink);
}

QoreValue& QoreHashNode::getKeyValueReference(const char* key) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    return priv->getValueRef(key);
}

// retrieve keys in order they were inserted
QoreListNode* QoreHashNode::getKeys() const {
   return priv->getKeys();
}

// retrieve values in order they were inserted
QoreListNode* QoreHashNode::getValues() const {
   return priv->getValues();
}

// adds all elements (and references them) from the hash passed, leaves the
// hash passed alone
// order is maintained
void QoreHashNode::merge(const QoreHashNode* h, ExceptionSink* xsink) {
    priv->mergeNative(*h->priv, xsink);
}

#ifdef DEBUG
namespace {
//! the number of hashes and lists copied in the current thread; see q_get_container_copy_count()
thread_local int64 container_copy_count = 0;
}

int64 q_get_container_copy_count() {
    return container_copy_count;
}

void q_inc_container_copy_count() {
    ++container_copy_count;
}
#endif

// returns the same order
QoreHashNode* QoreHashNode::copy() const {
#ifdef DEBUG
    q_inc_container_copy_count();
#endif
    return priv->copy();
}

QoreHashNode* QoreHashNode::hashRefSelf() const {
    ref();
    return const_cast<QoreHashNode*>(this);
}

// returns a hash with the same order
QoreValue QoreHashNode::evalImpl(bool &needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    if (value) {
        needs_deref = false;
        return const_cast<QoreHashNode*>(this);
    }

    return priv->evalImpl(xsink);
}

// does a "soft" compare (values of different types are converted if necessary and then compared)
// 0 = equal, 1 = not equal
bool QoreHashNode::compareSoft(const QoreHashNode* h, ExceptionSink* xsink) const {
    return !QoreLogicalEqualsOperatorNode::softEqualNative(QoreValue(this), QoreValue(h), xsink);
}

//! QoreHashNode::compareHard() if weak references designate one of the hashes (see qore_hash_private::isDesignated())
static QORE_INTERN_NOINLINE __attribute__((cold)) bool compare_hard_designated(const QoreHashNode* hash,
        const QoreHashNode* h, ExceptionSink* xsink) {
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> other(h, xsink);
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> self(hash, xsink);
    return self->compareHard(*other, xsink);
}

// does a "hard" compare (types must be exactly the same)
// 0 = equal, 1 = not equal
bool QoreHashNode::compareHard(const QoreHashNode* h, ExceptionSink* xsink) const {
    if (qore_weak_ever_pinned.load(std::memory_order_seq_cst) && !(xsink && *xsink)) [[unlikely]] {
        int rc = qore_weak_compare_hashes(this, h);
        if (rc >= 0) {
            return !rc;
        }
    }
    // the members can run code when they are compared, so the hashes must not change meanwhile (qore#9670)
    if (h->priv->isDesignated() || priv->isDesignated()) [[unlikely]] {
        return compare_hard_designated(this, h, xsink);
    }
    if (h->priv->size() != priv->size()) {
        return 1;
    }
    // comparing recurses with the nesting of the hashes, which is unbounded
    if (xsink && q_check_stack(xsink)) {
        return 1;
    }

    // an exception raised before makes the first member unequal, also when the inline comparison compares it
    if (xsink && !priv->empty() && *xsink) {
        return 1;
    }
    // the members are compared in the order of this hash, as a lookup of each of its keys in the other hash does
    // (qore#7266)
    return !priv->membersEqual(*h->priv, [xsink](const QoreValue& lv, const QoreValue& rv) -> bool {
        // two ints or two floats compare as QoreValue::isEqualHard() compares them (a NaN is not equal to itself)
        if (lv.isInt()) {
            if (rv.isInt()) {
                return lv.getInt() == rv.getInt();
            }
        } else if (lv.isFloat() && rv.isFloat()) {
            return lv.getDouble() == rv.getDouble();
        }
        // the sink is optional in this API: without one, an exception means that the hashes are not equal
        if (xsink) {
            return lv.isEqualHard(rv, xsink) && !*xsink;
        }
        return lv.isEqualHard(rv);
    });
}

bool QoreHashNode::derefImpl(ExceptionSink* xsink) {
    // a hash that was already freed was referenced again through a weak reference; see QoreListNode::derefImpl()
    if (priv->freed) {
        priv->derefImpl(xsink);
        // the last reference of a freed hash: its weak holders released theirs (qore#7163; see QoreContainerWeakRefs)
        assert(!priv->weakRefs.reference_count());
        return true;
    }
    // taken before the members are freed, directly or by free_nested_containers(): a destructor of a member can take
    // a reference to the hash through a weak holder (qore#7163; see QoreContainerWeakRefs)
    if (priv->weakRefs.hasHolders()) [[unlikely]] {
        priv->weak_hold = true;
        ref();
#ifdef DEBUG
        // the free of a hash that has weak holders starts; see dbg_hold_container_free()
        if (qore_dbg_container_free_hook_t hook = qore_dbg_container_free_hook.load()) {
            hook("hash");
        }
#endif
    }
#ifdef DEBUG
    // no code can access the members until the release ends in finishFreeMembers(), on both paths: freeMembers() or
    // freeNextMember() from free_nested_containers(), which can run in the constructor of the helper (qore#7569)
    priv->releasing = true;
#endif
    qore_container_free_helper cfh(this, xsink);
    if (cfh.freeEntries()) {
        priv->freeMembers(xsink);
        qore_hash_private::finishFreeMembers(*this);
    }
    return false;
}

void QoreHashNode::deleteKey(const char* key, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    priv->deleteKey(key, xsink);
}

void QoreHashNode::removeKey(const char* key, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    return priv->removeKey(key, xsink);
}

size_t QoreHashNode::size() const {
    return priv->size();
}

bool QoreHashNode::empty() const {
    return priv->empty();
}

bool QoreHashNode::existsKey(const char* key) const {
    return priv->existsKey(key);
}

bool QoreHashNode::existsKeyValue(const char* key) const {
    return priv->existsKeyValue(key);
}

//! formats the members of \a h: a hash that does not change meanwhile (see QoreHashNode::getAsString())
static QORE_INTERN_ALWAYS_INLINE int format_hash(const QoreHashNode* h, QoreString& str, int foff,
        QoreFormatBoundsHelper& fbh, ExceptionSink* xsink) {
    const size_t elements = h->size();
    // the bytes that the elements add to the text
    QoreTextWork work(str);

    if (foff == FMT_YAML_SHORT) {
        str.concat('{');
        ConstHashIterator hi(h);
        size_t count = 0;
        while (hi.next()) {
            if (work.check(xsink)) {
                return -1;
            }
            if (fbh.elideElements(str, count, elements) || fbh.elideKey(str, hi.getKey(), true)) {
                break;
            }
            q_concat_yaml_key(str, hi.getKey());
            str.concat(": ");
            if (hi.get().getAsString(str, foff, xsink))
                return -1;
            if (!hi.last())
                str.concat(", ");
            ++count;
        }
        str.concat('}');
        return 0;
    }

    if (foff <= FMT_YAML_LONG) {
        // Multi-line YAML format; indent encoded as FMT_YAML_LONG - foff
        int indent = FMT_YAML_LONG - foff;
        if (!elements) {
            if (indent > 0)
                str.addch(' ', indent);
            str.concat("{}");
            return 0;
        }
        ConstHashIterator hi(h);
        size_t count = 0;
        while (hi.next()) {
            if (work.check(xsink)) {
                return -1;
            }
            if (fbh.elideElements(str, count, elements) || fbh.elideKey(str, hi.getKey(), true)) {
                break;
            }
            ++count;
            if (indent > 0)
                str.addch(' ', indent);
            q_concat_yaml_key(str, hi.getKey());
            str.concat(':');
            if (q_yaml_block_entry_value(str, hi.get(), foff - 2, xsink)) {
                return -1;
            }
            if (!hi.last())
                str.concat('\n');
        }
        return 0;
    }

    if (!elements) {
        qore_string_private::get(str)->concatAsciiName(EmptyHashString);
        return 0;
    }
    str.concat("hash: (");

    if (foff != FMT_NONE) {
        str.sprintf("%lu member%s)\n", elements, elements == 1 ? "" : "s");
    }

    ConstHashIterator hi(h);
    size_t count = 0;
    while (hi.next()) {
        if (work.check(xsink)) {
            return -1;
        }
        if (fbh.elideElements(str, count, elements) || fbh.elideKey(str, hi.getKey(), false)) {
            break;
        }
        ++count;
        if (foff != FMT_NONE) {
            if (xsink && foff > 0 && qore_sb_check_large_alloc(static_cast<size_t>(foff), xsink, "string formatting")) {
                return -1;
            }
            str.addch(' ', foff + 2);
        }

        str.sprintf("%s : ", hi.getKey());

        if (hi.get().getAsString(str, foff != FMT_NONE ? foff + 2 : foff, xsink))
            return -1;

        if (!hi.last()) {
            if (foff != FMT_NONE)
                str.concat('\n');
            else
                str.concat(", ");
        }
    }

    if (foff == FMT_NONE)
        str.concat(')');

    return 0;
}

//! format_hash() if weak references designate the hash (see qore_hash_private::isDesignated())
static QORE_INTERN_NOINLINE __attribute__((cold)) int format_hash_designated(const QoreHashNode* h, QoreString& str,
        int foff, QoreFormatBoundsHelper& fbh, ExceptionSink* xsink) {
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> snapshot(h, xsink);
    return format_hash(*snapshot, str, foff, fbh, xsink);
}

int QoreHashNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    // formatting recurses with the nesting of the value, which is unbounded
    if (xsink && q_check_stack(xsink)) {
        return -1;
    }

    // applies any format bounds active in this thread; when bounds are active, a recursive reference is rendered
    // as an alias to the anchor rendered with the container, so this check is made before the recursion check
    QoreFormatBoundsHelper fbh(str, this, empty() ? "{}" : "{...}");
    if (fbh.elided()) {
        return 0;
    }

    QoreContainerHelper cch(this);
    if (!cch) {
        str.sprintf("{ERROR: recursive reference to hash %p}", this);
        return 0;
    }

    // the values are formatted by code that can change the hash through a weak reference, as other threads can; the
    // recursion above is found by the address of the hash itself (qore#9670)
    return priv->isDesignated() ? format_hash_designated(this, str, foff, fbh, xsink)
        : format_hash(this, str, foff, fbh, xsink);
}

QoreString* QoreHashNode::getAsString(bool &del, int foff, ExceptionSink* xsink) const {
    del = false;
    size_t elements = size();
    if (!elements && foff != FMT_YAML_SHORT && foff > FMT_YAML_LONG)
        return &EmptyHashString;

    TempString rv(new QoreString);
    if (getAsString(*(*rv), foff, xsink))
        return nullptr;

    del = true;
    return rv.release();
}

int QoreHashNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    parse_context.typeInfo = priv->getTypeInfo();
    return 0;
}

bool QoreHashNode::getAsBoolImpl() const {
   // check if we should do perl-style boolean evaluation
   if (qore_get_native_semantic_policy().strictBoolean())
      return false;
   return !empty();
}

const TypedHashDecl* QoreHashNode::getHashDecl() const {
   return priv->getHashDecl();
}

const QoreTypeInfo* QoreHashNode::getValueTypeInfo() const {
   return priv->getValueTypeInfo();
}

const QoreTypeInfo* QoreHashNode::getTypeInfo() const {
   return priv->getTypeInfo();
}

void QoreHashNode::weakRef() {
    if (priv->weakRefs.refFromZero()) [[unlikely]] {
        // a freed hash whose weak holders released their reference, given a weak holder again by code that holds a
        // reference to it: the holders take a reference again (qore#7163; see QoreContainerWeakRefs)
        assert(priv->freed && priv->weak_hold);
        ref();
    }
}

namespace {
// releases the reference that the weak holders of a freed hash took (qore#7163; see QoreContainerWeakRefs)
QORE_INTERN_NOINLINE void release_hash_weak_hold(QoreHashNode* h) {
    ExceptionSink xsink;
    h->deref(&xsink);
}
}

bool QoreHashNode::weakDeref() {
    bool b = priv->weakDeref();
    if (b) {
        // the last weak reference, which a freed hash's weak holders release after the hash released its own: the
        // node is deleted by the release of its last reference (qore#7163; see QoreContainerWeakRefs)
        assert(priv->weak_hold);
        release_hash_weak_hold(this);
    }
    return b;
}

HashIterator::HashIterator(QoreHashNode* qh) : h(qh), priv(new qhi_priv()) {
}

HashIterator::HashIterator(QoreHashNode& qh) : h(&qh), priv(new qhi_priv()) {
}

HashIterator::~HashIterator() {
    delete priv;
}

QoreHashNode* HashIterator::getHash() const {
    return h;
}

QoreValue HashIterator::getReferenced() const {
    return !priv->valid() ? QoreValue() : priv->i->val.refSelf();
}

QoreString* HashIterator::getKeyString() const {
    return !priv->valid() ? nullptr : new QoreString(priv->i->key);
}

QoreStringNode* HashIterator::getKeyStringNode() const {
    return !priv->valid() ? nullptr : new QoreStringNode(priv->i->key);
}

bool HashIterator::next() {
#ifdef DEBUG
    if (h) {
        h->priv->assertNotReleasing();
    }
#endif
    return h ? priv->next(h->priv->member_list) : false;
}

bool HashIterator::prev() {
#ifdef DEBUG
    if (h) {
        h->priv->assertNotReleasing();
    }
#endif
    return h ? priv->prev(h->priv->member_list) : false;
}

const char* HashIterator::getKey() const {
    if (!priv->valid()) {
        return nullptr;
    }

    return priv->i->key.c_str();
}

QoreValue HashIterator::get() const {
    if (!priv->valid()) {
        return QoreValue();
    }

    return priv->i->val;
}

const QoreTypeInfo* HashIterator::getTypeInfo() const {
    if (!priv->valid()) {
        return nullptr;
    }

    return priv->i->val.getTypeInfo();
}

void HashIterator::deleteKey(ExceptionSink* xsink) {
    if (!priv->valid()) {
        return;
    }

    assert(h->is_unique());

    HashMember* m = priv->i;
    QoreValue v = m->val;
    if (needs_scan(v)) {
        h->priv->incScanCount(-1);
    }

    priv->prev(h->priv->member_list);

    // the member is deleted before the value is released, as releasing it can run code that changes the hash
    h->priv->internDeleteKey(m);
    v.discard(xsink);
}

int HashIterator::assign(QoreValue val, ExceptionSink* xsink) {
    if (!priv->valid()) {
        val.discard(xsink);
        return -1;
    }

    assert(h->is_unique());

    hash_assignment_priv ha(*h->priv, priv->i);
    // report the outcome of THIS assignment; see QoreHashNode::setKeyValue()
    return ha.assign(val, xsink);
}

QoreValue HashIterator::removeKeyValue() {
    if (!priv->valid())
        return QoreValue();

    assert(h->is_unique());

    QoreValue rv = priv->i->val;

    if (needs_scan(rv)) {
        h->priv->incScanCount(-1);
    }

    HashMember* m = priv->i;
    priv->prev(h->priv->member_list);

    h->priv->internDeleteKey(m);

    return rv;
}

bool HashIterator::last() const {
    if (!priv->valid())
        return false;

    return !priv->i->next;
}

bool HashIterator::first() const {
    if (!priv->valid())
        return false;

    return priv->i == h->priv->member_list.front();
}

bool HashIterator::empty() const {
    return h->empty();
}

bool HashIterator::valid() const {
    return priv->valid();
}

ReverseHashIterator::ReverseHashIterator(QoreHashNode* h) : HashIterator(h) {
}

ReverseHashIterator::ReverseHashIterator(QoreHashNode& h) : HashIterator(h) {
}

ReverseHashIterator::~ReverseHashIterator() {
}

bool ReverseHashIterator::last() const {
   return HashIterator::first();
}

bool ReverseHashIterator::first() const {
   return HashIterator::last();
}

bool ReverseHashIterator::next() {
   return HashIterator::prev();
}

bool ReverseHashIterator::prev() {
   return HashIterator::next();
}

ConstHashIterator::ConstHashIterator(const QoreHashNode* qh) : h(qh), priv(new qhi_priv()) {
}

ConstHashIterator::ConstHashIterator(const QoreHashNode& qh) : h(&qh), priv(new qhi_priv()) {
}

ConstHashIterator::ConstHashIterator(const ConstHashIterator& old) : h(old.h ? old.h->hashRefSelf() : nullptr),
        priv(new qhi_priv(*old.priv)) {
}

ConstHashIterator::~ConstHashIterator() {
   delete priv;
}

const QoreHashNode* ConstHashIterator::getHash() const {
   return h;
}

QoreValue ConstHashIterator::getReferenced() const {
    return !priv->valid() ? QoreValue() : priv->i->val.refSelf();
}

QoreString* ConstHashIterator::getKeyString() const {
   return !priv->valid() ? nullptr : new QoreString(priv->i->key);
}

QoreStringNode* ConstHashIterator::getKeyStringNode() const {
    return !priv->valid() ? nullptr : new QoreStringNode(priv->i->key);
}

bool ConstHashIterator::next() {
#ifdef DEBUG
    if (h) {
        h->priv->assertNotReleasing();
    }
#endif
    return h ? priv->next(h->priv->member_list) : false;
}

bool ConstHashIterator::prev() {
#ifdef DEBUG
    if (h) {
        h->priv->assertNotReleasing();
    }
#endif
    return h ? priv->prev(h->priv->member_list) : false;
}

const char* ConstHashIterator::getKey() const {
   if (!priv->valid())
      return 0;
   return priv->i->key.c_str();
}

const QoreValue ConstHashIterator::get() const {
    if (!priv->valid())
        return QoreValue();

    return priv->i->val;
}

const QoreTypeInfo* ConstHashIterator::getTypeInfo() const {
    if (!priv->valid())
        return nullptr;

    return priv->i->val.getTypeInfo();
}

bool ConstHashIterator::last() const {
   if (!priv->valid())
      return false;

   return !priv->i->next;
}

bool ConstHashIterator::first() const {
   if (!priv->valid())
      return false;

   return priv->i == h->priv->member_list.front();
}

bool ConstHashIterator::empty() const {
   return h->empty();
}

bool ConstHashIterator::valid() const {
   return priv->valid();
}

void ConstHashIterator::reset() {
   priv->reset();
}

ReverseConstHashIterator::ReverseConstHashIterator(const QoreHashNode* h) : ConstHashIterator(h) {
}

ReverseConstHashIterator::ReverseConstHashIterator(const QoreHashNode& h) : ConstHashIterator(h) {
}

ReverseConstHashIterator::~ReverseConstHashIterator() {
}

bool ReverseConstHashIterator::last() const {
    return ConstHashIterator::first();
}

bool ReverseConstHashIterator::first() const {
    return ConstHashIterator::last();
}

bool ReverseConstHashIterator::next() {
    return ConstHashIterator::prev();
}

bool ReverseConstHashIterator::prev() {
    return ConstHashIterator::next();
}

hash_assignment_priv::hash_assignment_priv(qore_hash_private& n_h, const char* key, bool must_already_exist,
        qore_object_private* obj) : h(n_h), o(obj) {
    // the member is looked up in the body, since created_member is initialized after om
    om = must_already_exist ? h.findMember(key) : h.findCreateMember(key, created_member);
}

hash_assignment_priv::hash_assignment_priv(QoreHashNode& n_h, const char* key, bool must_already_exist)
        : h(*n_h.priv) {
    om = must_already_exist ? h.findMember(key) : h.findCreateMember(key, created_member);
}

hash_assignment_priv::hash_assignment_priv(QoreHashNode& n_h, const std::string& key, bool must_already_exist)
        : h(*n_h.priv) {
    om = must_already_exist ? h.findMember(key.c_str()) : h.findCreateMember(key.c_str(), created_member);
}

hash_assignment_priv::hash_assignment_priv(ExceptionSink* xsink, QoreHashNode& n_h, const QoreString& key,
        bool must_already_exist) : h(*n_h.priv) {
    QoreHashKeyHelper k(key, xsink);
    if (*xsink)
        return;

    om = must_already_exist ? h.findMember(k.c_str()) : h.findCreateMember(k.c_str(), created_member);
}

hash_assignment_priv::hash_assignment_priv(ExceptionSink* xsink, QoreHashNode& n_h, const QoreString* key,
        bool must_already_exist) : h(*n_h.priv) {
    QoreHashKeyHelper k(*key, xsink);
    if (*xsink)
        return;

    om = must_already_exist ? h.findMember(k.c_str()) : h.findCreateMember(k.c_str(), created_member);
}

void hash_assignment_priv::reassign(const char* key, bool must_already_exist) {
    created_member = false;
    om = must_already_exist ? h.findMember(key) : h.findCreateMember(key, created_member);
}

const char* hash_assignment_priv::getKey() const {
    return om ? om->key.c_str() : nullptr;
}

QoreValue hash_assignment_priv::swapImpl(QoreValue v) {
    assert(om);
    // a weakly shared container is stored as a copy of its own (qore#7342)
    bool after = qore_store_needs_scan(v);
    QoreValue old = om->val;
    om->val = v;

    bool before = needs_scan(old);
    if (before) {
        if (!after) {
            if (o)
                o->incScanCount(-1);
            else
                h.incScanCount(-1);
        }
    } else if (after) {
        if (o)
            o->incScanCount(1);
        else
            h.incScanCount(1);
    }

    return old;
}

void hash_assignment_priv::removeMemberCreatedForAssignment() {
    // only a member created here and still without a value can belong to the rejected assignment
    if (!created_member || !om || !om->val.isNothing()) {
        return;
    }
    // a member declared by a hashdecl belongs to the hash even when this assignment created it
    if (h.hashdecl && typed_hash_decl_private::get(*h.hashdecl)->findMember(om->key.c_str())) {
        return;
    }
    std::string key = om->key;
    om = nullptr;
    created_member = false;
    bool exists;
    h.takeKeyValueIntern(key.c_str(), exists);
}

template <bool Native>
QORE_INTERN_ALWAYS_INLINE int hash_assignment_priv::assignTakeOldImpl(QoreValue v, QoreValue& old,
        ExceptionSink* xsink, q_lvalue_vts_e source) {
    ValueHolder val(v, xsink);
    if (h.hashdecl) {
        auto* hd = typed_hash_decl_private::get(*h.hashdecl);
        int rc;
        if constexpr (Native) rc = hd->runtimeAssignKey(om->key.c_str(), val, xsink, qore_get_native_semantic_policy());
        else rc = hd->runtimeAssignKey(om->key.c_str(), val, xsink);
        if (rc) {
            removeMemberCreatedForAssignment();
            old = val.release();
            return -1;
        }
    } else if (h.complexTypeInfo) {
        // the outcome must reflect only this type check; see ScopedTypeCheckSink.  This also allows the function
        // to be called with xsink = nullptr without dereferencing it
        ScopedTypeCheckSink ts(xsink);
        const QoreTypeInfo* value_type = QoreTypeInfo::getUniqueReturnComplexHash(h.complexTypeInfo);
        if constexpr (Native) {
            // Untyped native result builders do not need the invocation's conversion policy.
            if (QoreTypeInfo::hasType(value_type)) {
                QoreTypeInfo::acceptInputKey(value_type, om->key.c_str(), *val, *ts,
                    qore_get_native_semantic_policy());
            } else {
                QoreTypeInfo::acceptInputKey(value_type, om->key.c_str(), *val, *ts);
            }
        } else {
            // HashKeyStore assigns to an element. A literal initialized through the same helper is not an lvalue.
            QoreTypeInfo::acceptInputKey(value_type, om->key.c_str(), *val, *ts, source);
        }
        if (ts.raised()) {
            removeMemberCreatedForAssignment();
            old = val.release();
            return -1;
        }
    } else {
        // perform type stripping
        ValueHolder v(val.release(), xsink);
        val = copy_strip_complex_types(*v);
    }

    old = swapImpl(val.release());
    return 0;
}

template <bool Native>
QORE_INTERN_ALWAYS_INLINE int hash_assignment_priv::assignNativeImpl(QoreValue v, ExceptionSink* xsink) {
    QoreValue old;
    int rc = assignTakeOldImpl<Native>(v, old, xsink);
    // last, also a value that was not assigned: a destructor that this runs can remove the member
    old.discard(xsink);
    return rc;
}

int hash_assignment_priv::assignTakeOld(QoreValue v, QoreValue& old, ExceptionSink* xsink,
        q_lvalue_vts_e source) {
    return assignTakeOldImpl<false>(v, old, xsink, source);
}

int hash_assignment_priv::assign(QoreValue v, ExceptionSink* xsink) {
    return assignNativeImpl<false>(v, xsink);
}

int hash_assignment_priv::assignNative(QoreValue v, ExceptionSink* xsink) {
    return assignNativeImpl<true>(v, xsink);
}


template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int hash_assignment_priv::assignImpl(QoreValue v, SafeDerefHelper& sdh,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    ValueHolder val(v, xsink);
    if (h.hashdecl) {
        auto* hd = typed_hash_decl_private::get(*h.hashdecl);
        int rc;
        if constexpr (Lexical) {
            rc = hd->runtimeAssignKey(om->key.c_str(), val, xsink, policy);
        } else {
            rc = hd->runtimeAssignKey(om->key.c_str(), val, xsink);
        }
        if (rc) {
            removeMemberCreatedForAssignment();
            return -1;
        }
    } else if (h.complexTypeInfo) {
        // see the same block in the overload above
        ScopedTypeCheckSink ts(xsink);
        if constexpr (Lexical) {
            QoreTypeInfo::acceptInputKey(QoreTypeInfo::getUniqueReturnComplexHash(h.complexTypeInfo), om->key.c_str(),
                *val, *ts, policy);
        } else {
            QoreTypeInfo::acceptInputKey(QoreTypeInfo::getUniqueReturnComplexHash(h.complexTypeInfo), om->key.c_str(),
                *val, *ts);
        }
        if (ts.raised()) {
            removeMemberCreatedForAssignment();
            return -1;
        }
    } else {
        // perform type stripping
        ValueHolder v(val.release(), xsink);
        val = copy_strip_complex_types(*v);
    }

    sdh.deref(swapImpl(val.release()));
    return 0;
}

int hash_assignment_priv::assign(QoreValue v, SafeDerefHelper& sdh, ExceptionSink* xsink) {
    return assignImpl<false>(v, sdh, xsink, {});
}

int hash_assignment_priv::assign(QoreValue v, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    return assignImpl<true>(v, sdh, xsink, policy);
}

QoreValue hash_assignment_priv::getImpl() const {
    // the member is removed when an assignment through this helper is rejected by the hash's type
    return om ? om->val : QoreValue();
}

HashAssignmentHelper::HashAssignmentHelper(QoreHashNode& h, const char* key, bool must_already_exist)
        : priv(new hash_assignment_priv(*h.priv, key, must_already_exist)) {
}

HashAssignmentHelper::HashAssignmentHelper(QoreHashNode& h, const std::string& key, bool must_already_exist)
        : priv(new hash_assignment_priv(*h.priv, key.c_str(), must_already_exist)) {
}

HashAssignmentHelper::HashAssignmentHelper(ExceptionSink* xsink, QoreHashNode& h, const QoreString& key,
        bool must_already_exist) : priv(0) {
    QoreHashKeyHelper k(key, xsink);
    if (*xsink)
        return;

    priv = new hash_assignment_priv(*h.priv, k.c_str(), must_already_exist);
}

HashAssignmentHelper::HashAssignmentHelper(ExceptionSink* xsink, QoreHashNode& h, const QoreString* key,
        bool must_already_exist) : priv(0) {
    QoreHashKeyHelper k(*key, xsink);
    if (*xsink)
        return;

    priv = new hash_assignment_priv(*h.priv, k.c_str(), must_already_exist);
}

HashAssignmentHelper::HashAssignmentHelper(HashIterator &hi)
        : priv(new hash_assignment_priv(*hi.h->priv, hi.priv->i)) {
}

HashAssignmentHelper::~HashAssignmentHelper() {
    delete priv;
}

const char* HashAssignmentHelper::getKey() const {
    return priv->getKey();
}

void HashAssignmentHelper::reassign(const char* key, bool must_already_exist) {
    priv->reassign(key);
}

void HashAssignmentHelper::reassign(const std::string& key, bool must_already_exist) {
    priv->reassign(key.c_str());
}

HashAssignmentHelper::operator bool() const {
    return priv;
}

void HashAssignmentHelper::assign(QoreValue v, ExceptionSink* xsink) {
    assert(priv);
    priv->assignNative(v, xsink);
}

QoreValue HashAssignmentHelper::swap(QoreValue v, ExceptionSink* xsink) {
    assert(priv);
    return priv->swap(v);
}

QoreValue HashAssignmentHelper::get() const {
    assert(priv);
    return **priv;
}

QoreValue HashAssignmentHelper::operator*() const {
    assert(priv);
    return (**priv);
}

void QoreParseHashNode::doDuplicateWarning(const QoreProgramLocation* newloc, const char* key) {
    qore_program_private::makeParseWarning(getProgram(), *newloc, QP_WARN_DUPLICATE_HASH_KEY, "DUPLICATE-HASH-KEY",
        "hash key '%s' has already been given in this hash; the value given in the last occurrence will be " \
        "assigned to the hash; to avoid seeing this warning, remove the extraneous key definitions or turn off the " \
        "warning by using '%%disable-warning duplicate-hash-key' in your code", key);
}

int QoreParseHashNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("expression hash with %d member%s", (int)keys.size(), keys.size() == 1 ? "" : "s");
    return 0;
}

QoreString* QoreParseHashNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

const char* QoreParseHashNode::getTypeName() const {
    return "hash";
}
