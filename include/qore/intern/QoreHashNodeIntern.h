/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHashNodeIntern.h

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

#ifndef _QORE_QOREHASHNODEINTERN_H

#define _QORE_QOREHASHNODEINTERN_H

#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreAllocFailure.h"
#include <atomic>
#include <iterator>
#include <limits>
#include <memory>

// returns 0 if the current code may delete the object, otherwise raises an exception and returns -1 (qore#6842); see
// QoreObjectIntern.h
DLLLOCAL int qore_check_object_delete(const QoreObject& obj, const char* action, ExceptionSink* xsink);

#include <unordered_map>
#include <vector>
#include "qore/intern/xxhash.h"
#include "qore/intern/qore_container_free.h"
#include "qore/intern/QoreKeyCompare.h"

//! A key to look up in the key map of a hash: the key, its length and its hash (qore#7194)
/** The hash is the member hash of the key (hashBytes()), so that a hash computed in advance (ex: by the JIT or qcc
    for a constant key) finds the key; a hardened key map gives the bucket of a key by its keyed hash instead
    (qore_hash_member_map, qore#7557).
*/
struct DLLLOCAL qore_hash_lookup_key {
    const char* str;
    size_t len;
    size_t hash;

    //! the tag of the constructor that takes the hash that a member of a key map keeps (HashMember::hash)
    struct stored_hash_t {
    };

    //! returns the member hash of the key of \a len bytes at \a str: the hash of the key in a key map that is not
    //! hardened, and the hash of the constant keys that the JIT and qcc compute in advance
    DLLLOCAL static size_t hashBytes(const char* str, size_t len) {
#if TARGET_BITS == 64
        return XXH64(str, len, 0);
#else
        return XXH32(str, len, 0);
#endif
    }

    DLLLOCAL explicit qore_hash_lookup_key(const char* str) : str(str), len(strlen(str)), hash(hashBytes(str, len)) {
    }

    DLLLOCAL qore_hash_lookup_key(const char* str, size_t len) : str(str), len(len), hash(hashBytes(str, len)) {
        assert(strlen(str) == len);
    }

    DLLLOCAL qore_hash_lookup_key(const char* str, size_t len, size_t hash) : str(str), len(len), hash(hash) {
        assert(strlen(str) == len);
        assert(hash == hashBytes(str, len));
    }

    //! a key with the hash that a member of a key map keeps, its member hash, without the check of the hash
    /** a debug function can give a member of a map that is not hardened another hash (dbg_hash_insert_with_hash_of())
    */
    DLLLOCAL qore_hash_lookup_key(const char* str, size_t len, size_t hash, stored_hash_t) : str(str), len(len),
            hash(hash) {
        assert(strlen(str) == len);
    }
};

//! returns the keyed hash of the key of \a len bytes at \a str, which gives the bucket of the key in a hardened key
//! map (qore#7557)
/** SipHash-1-3 (qore_siphash13()) with the secret key of the process; only called once the key exists (a key map is
    hardened only after qore_hash_member_map::harden() has created it)
*/
DLLLOCAL size_t qore_hash_keyed_bytes(const char* str, size_t len);

//! A member of a hash: its value, key and the links of the member list and of the key map, in one allocation
/** The member keeps the member hash of its key (qore_hash_member_map::hashOf()), so that the key
    map does not hash it again, and so that a copy of the hash inserts its keys without hashing them again
    (qore#7265).

    The member is the node of the member list (\c prev, \c next, in insertion order) and of the key map
    (\c bucket_next): a member costs one allocation, where a member, a node of a std::list and a node of a
    std::unordered_map cost three (qore#7272); a member keeps its address while it is in the hash, so that a pointer
    to it is a stable iterator of the hash.
*/
class DLLLOCAL HashMember {
public:
    //! the next member in the bucket of the key map (see qore_hash_member_map)
    HashMember* bucket_next = nullptr;
    //! the member hash of the key (qore_hash_member_map::hashOf()), in any key map
    size_t hash;
    QoreValue val{};
    std::string key;
    //! the previous and the next members in the order of the hash (see qhlist_t)
    HashMember* prev = nullptr;
    HashMember* next = nullptr;

    //! creates a member with the key and hash of \a k
    DLLLOCAL explicit HashMember(const qore_hash_lookup_key& k) : hash(k.hash), key(k.str, k.len) {
    }

    //! creates a member with the key \a n_key, whose hash is \a n_hash (ex: the key and hash of another member)
    /** the key map that takes the member checks that the hash is the hash of the key in that map
    */
    DLLLOCAL HashMember(const std::string& n_key, size_t n_hash) : hash(n_hash), key(n_key) {
    }

    DLLLOCAL HashMember(const HashMember&) = delete;
    DLLLOCAL HashMember& operator=(const HashMember&) = delete;

    //! returns true if the member has the key \a k
    DLLLOCAL bool matches(const qore_hash_lookup_key& k) const {
        return hash == k.hash && qore_key_equal(key.data(), key.size(), k.str, k.len);
    }
};

//! a function of the key map of a hash that is not inlined into its callers (qore#7272)
#if defined(__GNUC__) || defined(__clang__)
#define QORE_HASH_NOINLINE __attribute__((noinline))
#else
#define QORE_HASH_NOINLINE
#endif

//! a function of a hash that is always inlined into its callers, as the copy loops need it (qore#7557)
#if defined(__GNUC__) || defined(__clang__)
#define QORE_HASH_ALWAYS_INLINE __attribute__((always_inline))
#else
#define QORE_HASH_ALWAYS_INLINE
#endif

//! The members of a hash in their order: a list linked through the members themselves (qore#7272)
/** The list does not own its members; it allocates nothing, and none of its operations can fail.  An iterator is a
    pointer to a member, which stays valid until that member is removed from the list.
*/
class DLLLOCAL qhlist_t {
public:
    //! a forward iterator; end() is the null member
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = HashMember*;
        using difference_type = std::ptrdiff_t;
        using pointer = HashMember* const*;
        using reference = HashMember* const&;

        DLLLOCAL iterator() = default;
        DLLLOCAL explicit iterator(HashMember* m) : m(m) {
        }

        DLLLOCAL HashMember* const& operator*() const {
            return m;
        }

        DLLLOCAL iterator& operator++() {
            m = m->next;
            return *this;
        }

        DLLLOCAL bool operator==(const iterator& o) const {
            return m == o.m;
        }

        DLLLOCAL bool operator!=(const iterator& o) const {
            return m != o.m;
        }

    private:
        HashMember* m = nullptr;
    };
    using const_iterator = iterator;

    DLLLOCAL qhlist_t() = default;
    DLLLOCAL qhlist_t(const qhlist_t&) = delete;
    DLLLOCAL qhlist_t& operator=(const qhlist_t&) = delete;

    DLLLOCAL iterator begin() const {
        return iterator(head);
    }

    DLLLOCAL iterator end() const {
        return iterator();
    }

    DLLLOCAL bool empty() const {
        return !head;
    }

    //! the first member, or nullptr
    DLLLOCAL HashMember* front() const {
        return head;
    }

    //! the last member, or nullptr
    DLLLOCAL HashMember* back() const {
        return tail;
    }

    //! adds \a m, which is in no list, at the end
    DLLLOCAL void push_back(HashMember* m) {
        m->prev = tail;
        m->next = nullptr;
        if (tail) {
            tail->next = m;
        } else {
            head = m;
        }
        tail = m;
    }

    //! removes \a m from the list; its links are left as they were
    DLLLOCAL void unlink(HashMember* m) {
        if (m->prev) {
            m->prev->next = m->next;
        } else {
            assert(head == m);
            head = m->next;
        }
        if (m->next) {
            m->next->prev = m->prev;
        } else {
            assert(tail == m);
            tail = m->prev;
        }
    }

    //! moves \a m, which is in the list, to its end
    DLLLOCAL void moveToBack(HashMember* m) {
        if (m != tail) {
            unlink(m);
            push_back(m);
        }
    }

    //! forgets all members, which the caller deletes
    DLLLOCAL void reset() {
        head = tail = nullptr;
    }

    //! exchanges the members of two lists
    DLLLOCAL void swap(qhlist_t& other) noexcept {
        std::swap(head, other.head);
        std::swap(tail, other.tail);
    }

private:
    HashMember* head = nullptr;
    HashMember* tail = nullptr;
};

//! The key map of a hash: a hash table of its members, chained through the members themselves (qore#7272)
/** The table is an array of buckets, each the first member of a chain linked by HashMember::bucket_next; the bucket
    of a member is the hash of its key masked to the number of buckets, a power of 2 that is at least the number of
    members.  A search compares the hashes of the members of the bucket before their keys.

    A map hashes its keys with the member hash (qore_hash_lookup_key::hashBytes()), which the JIT and qcc also
    compute in advance for constant keys.  Keys chosen to share that hash would otherwise make the chain of their
    bucket, and so every search of it, as long as the number of keys; an insert that would make a chain longer than
    MaxChain therefore hardens the map instead (qore#7557): it gives the bucket of each key by a keyed hash
    (qore_hash_keyed_bytes()) whose key is secret and created once per process, for every key that it is given,
    ignoring a hash computed in advance, and compares the keys of a bucket without their hashes; the members keep
    their member hashes, so that they are found in any other map with them.  A search of a map that is not hardened never changes it, so
    that a hash can be searched by several threads at once; only an insert, which has the hash to itself, hardens it.

    The map does not own its members; only its bucket array is allocated, so inserting a member can fail
    (std::bad_alloc) only when the array grows, before anything is changed, and removing one cannot fail; a
    hardening that cannot allocate its array changes nothing, and the next insert that would make a chain longer than
    MaxChain tries it again.  The map reads the hash of the members of a bucket when it searches it, so a member is
    removed from the map before it is deleted; the release of a hash clears the map before it deletes the members,
    without reading them (qore#7194, qore#7265).
*/
class DLLLOCAL qore_hash_member_map {
public:
    //! the number of buckets that a map gets when its first member is inserted
    static constexpr size_t MinBuckets = 8;

    //! the longest chain of a bucket that an insert makes in a map that is not hardened (qore#7557)
    /** with keys that do not share hashes, a chain of this length is practically impossible at the load of the map
        (at most one member per bucket on average), so only such keys harden a map
    */
    static constexpr size_t MaxChain = 16;

    DLLLOCAL qore_hash_member_map() = default;
    DLLLOCAL qore_hash_member_map(const qore_hash_member_map&) = delete;
    DLLLOCAL qore_hash_member_map& operator=(const qore_hash_member_map&) = delete;

    //! exchanges the members of two maps
    DLLLOCAL void swap(qore_hash_member_map& other) noexcept {
        std::swap(buckets, other.buckets);
        std::swap(count, other.count);
        std::swap(mask, other.mask);
        std::swap(limit, other.limit);
    }

    DLLLOCAL ~qore_hash_member_map() {
        delete[] buckets;
    }

    DLLLOCAL size_t size() const {
        return count;
    }

    DLLLOCAL bool empty() const {
        return !count;
    }

    //! the number of buckets (0 before the first member is inserted)
    DLLLOCAL size_t bucket_count() const {
        return buckets ? static_cast<size_t>(getMask()) + 1 : 0;
    }

    //! true if the map gives the buckets of its keys by the keyed hash (qore#7557): bit 31 of its mask is set
    DLLLOCAL bool isHardened() const {
        return (mask & HardenedBit) != 0;
    }

    //! returns the hash that the member of the key of \a len bytes at \a str keeps: its member hash, in any map (a
    //! hardened map gives the bucket of a member by the keyed hash of its key, qore#7557)
    DLLLOCAL static size_t hashOf(const char* str, size_t len) {
        return qore_hash_lookup_key::hashBytes(str, len);
    }

    //! true if find() can search the map: it has members and is not hardened (its insert limit is not 0); else
    //! findSlow() searches it
    /** the test replaces the test of the member count that came before qore#7557, so that a search costs no test more;
        a map without members has an insert limit of 0, so that its key is not hashed
    */
    DLLLOCAL bool fastFind() const {
        return getLimit() != 0;
    }

    //! returns the member with the key \a k, or nullptr, in a map that has buckets and is not hardened (fastFind())
    DLLLOCAL HashMember* find(const qore_hash_lookup_key& k) const {
        assert(fastFind());
        for (HashMember* m = buckets[k.hash & mask]; m; m = m->bucket_next) {
            if (m->matches(k)) {
                return m;
            }
        }
        return nullptr;
    }

    //! returns the member with the key \a str of \a len bytes, or nullptr, in a map that find() cannot search: a map
    //! without buckets, which has no members, or a hardened map, which is searched with the keyed hash of the key
    QORE_HASH_NOINLINE DLLLOCAL HashMember* findSlow(const char* str, size_t len) const;

    //! as findSlow(const char*, size_t) for the key \a str, whose length is only computed if the map has members
    QORE_HASH_NOINLINE DLLLOCAL HashMember* findSlow(const char* str) const;

    //! inserts \a m, whose key the map does not have and whose hash is the member hash of its key (or, in a map that
    //! is not hardened, any hash: debug functions simulate shared hashes so); throws std::bad_alloc, with nothing
    //! changed, if the bucket array cannot grow
    /** The map is hardened if the insert would make the chain of the bucket of \a m longer than MaxChain; the
        bucket of \a m is given by the keyed hash of its key then, as in any hardened map.
    */
    DLLLOCAL void insert(HashMember* m) {
        // the test of the limit replaces the test of the number of buckets that came before qore#7557: the buckets
        // grow when the map has as many members as buckets, and an insert into a hardened map (whose limit is 0)
        // takes the slow path; the test of the first member of the chain is the only test more
        if (count >= getLimit()) [[unlikely]] {
            // a hardened map takes the slow path; a map without members (limit 0) gets its limit back, and a map
            // without buckets or with as many members as buckets grows
            if (isHardened()) {
                insertSlow(m);
                return;
            }
            if (buckets && !count) {
                // a map that had its members removed: all its chains are empty
                limit = mask + 1;
                m->bucket_next = nullptr;
                buckets[m->hash & mask] = m;
                count = 1;
                return;
            }
            grow();
        }
        HashMember*& b = buckets[m->hash & mask];
        HashMember* first = b;
        if (first) [[unlikely]] {
            if (chainFull(first)) {
                insertSlow(m);
                return;
            }
        }
        m->bucket_next = first;
        b = m;
        ++count;
    }

    //! inserts \a m, a copy of a member of a map of the same kind with no more buckets than this map, whose key
    //! this map does not have, without checking the length of its chain: the chain is not longer than the chain of
    //! the member in that map (qore#7557); throws std::bad_alloc, with nothing changed, if the bucket array cannot
    //! grow
    DLLLOCAL void insertCopy(HashMember* m) {
        // the map has buckets, is not hardened and has its insert limit (reserveForCopy() reserved the buckets)
        assert(buckets && !isHardened() && getLimit());
        if (count > mask) {
            grow();
        }
        HashMember*& b = buckets[m->hash & mask];
        m->bucket_next = b;
        b = m;
        ++count;
    }

    //! removes \a m, which is in the map
    DLLLOCAL void erase(HashMember* m) {
        assert(count);
        // a hardened map gives the bucket of m by the keyed hash; the test reads the mask, which the bucket index of
        // a map that is not hardened needs too
        uint32_t m_mask = mask;
        if (m_mask & HardenedBit) [[unlikely]] {
            eraseHardened(m);
            return;
        }
        HashMember** p = &buckets[m->hash & m_mask];
        while (*p != m) {
            assert(*p);
            p = &(*p)->bucket_next;
        }
        *p = m->bucket_next;
        // a map without members has an insert limit of 0, so that a search does not hash its key (fastFind())
        if (!--count) {
            limit = 0;
        }
    }

    //! forgets all members and frees the bucket array; reads no member; the map is not hardened after it
    DLLLOCAL void clear() {
        delete[] buckets;
        buckets = nullptr;
        mask = 0;
        limit = 0;
        count = 0;
    }

    //! makes room for \a n members without a rehash; throws std::bad_alloc, with nothing changed, if the bucket array
    //! cannot be allocated
    /** not inline, so that the code of its callers (ex: the IR interpreter's hash literals) stays small
    */
    QORE_HASH_NOINLINE DLLLOCAL void reserve(size_t n);

    //! makes this map, which has buckets but no members, hash its keys as \a src, which has members, does, for a
    //! copy of the members of \a src
    /** a copy of a hardened map is hardened

        @return true if this map has no fewer buckets than \a src, so that the chain of a copied member is not longer
        than in \a src and insertCopy() can take it; else the copied members take insert(), which checks the chains
        (and hashes the keys again in a hardened map)
    */
    DLLLOCAL bool copyKind(const qore_hash_member_map& src) {
        assert(!count && buckets && src.buckets);
        if (src.isHardened()) [[unlikely]] {
            // the copy of a hardened map is hardened; its inserts give the buckets by the keyed hash (insertSlow())
            mask |= HardenedBit;
            limit = 0;
            return false;
        }
        return mask >= src.mask;
    }

    //! returns the index of the bucket of \a m, which is in the map (for debug functions)
    DLLLOCAL size_t bucketIndex(const HashMember* m) const {
        assert(count);
        return isHardened() ? keyedBucket(m) : (m->hash & mask);
    }

    //! returns the length of the longest chain of a bucket (for debug functions)
    DLLLOCAL size_t maxChain() const;

    //! the largest number of buckets, and so of members (2^31): the mask and the insert limit are 32 bits wide, so
    //! that the map is as large as before qore#7557, when the mask took 64 bits, and so is a hash; an insert or a
    //! reserve beyond it throws std::bad_alloc (documented in @ref hash_max_size)
    static constexpr size_t MaxBuckets = static_cast<size_t>(1) << 31;

private:
    HashMember** buckets = nullptr;
    size_t count = 0;
    //! bit 31 of the mask: the map is hardened (qore#7557); there are at most MaxBuckets (2^31) buckets, so the bit is
    //! never part of the number of buckets - 1
    static constexpr uint32_t HardenedBit = static_cast<uint32_t>(1) << 31;

    //! the mask: the number of buckets - 1, if the array is allocated, and HardenedBit in a hardened map
    uint32_t mask = 0;
    //! the number of members from which an insert takes the slow path (qore#7557): the number of buckets in a map
    //! that is not hardened and has members, where the buckets grow then, and 0 in a map without members (whose next
    //! insert sets it again) and in a hardened map, whose inserts all take the slow path; a search of a map whose limit
    //! is 0 is made by findSlow()
    uint32_t limit = 0;

    //! the mask without the hardened bit: the number of buckets - 1, if the array is allocated
    DLLLOCAL uint32_t getMask() const {
        return mask & ~HardenedBit;
    }

    //! the insert limit
    DLLLOCAL uint32_t getLimit() const {
        return limit;
    }

    //! sets the mask and the insert limit
    DLLLOCAL void setMaskLimit(uint32_t new_mask, uint32_t new_limit) {
        mask = new_mask;
        limit = new_limit;
    }

    //! sets the insert limit
    DLLLOCAL void setLimit(uint32_t new_limit) {
        limit = new_limit;
    }

    //! the number of buckets for \a n members: the smallest power of 2 that is at least \a n and MinBuckets
    DLLLOCAL static size_t bucketsFor(size_t n) {
        // a power of 2 of at least n exists
        assert(n <= (std::numeric_limits<size_t>::max() >> 1) + 1);
        size_t b = MinBuckets;
        while (b < n) {
            b <<= 1;
        }
        return b;
    }

    //! true if the chain that starts with \a m has MaxChain members, so that another one would make it too long
    /** the loop is not unrolled: insert() is inlined into many callers, and an unrolled walk at each of them would
        take code size that the compiler's inlining budget then denies to other code (qore#7557)
    */
    DLLLOCAL static bool chainFull(const HashMember* m) {
        size_t n = 1;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#elif defined(__GNUC__)
#pragma GCC unroll 1
#endif
        for (m = m->bucket_next; m; m = m->bucket_next) {
            if (++n == MaxChain) {
                return true;
            }
        }
        return false;
    }

    //! doubles the buckets, or allocates the first ones; not inline, so that insert() stays small
    QORE_HASH_NOINLINE DLLLOCAL void grow();

    //! moves the members to a new bucket array of \a n buckets, a power of 2 that is at least the number of members,
    //! and sets the insert limit (the map stays hardened if it is); throws std::bad_alloc, with nothing changed, if
    //! the array cannot be allocated or \a n is more than MaxBuckets
    QORE_HASH_NOINLINE DLLLOCAL void rehash(size_t n);

    //! returns the member with the key of \a len bytes at \a str in a hardened map, or nullptr
    QORE_HASH_NOINLINE DLLLOCAL HashMember* findKeyed(const char* str, size_t len) const;

    //! returns the bucket of \a m in a hardened map: the keyed hash of its key masked to the number of buckets
    DLLLOCAL size_t keyedBucket(const HashMember* m) const;

    //! removes \a m from a hardened map
    QORE_HASH_NOINLINE DLLLOCAL void eraseHardened(HashMember* m);

    //! inserts \a m when the fast path of insert() cannot: a hardened map grows its buckets if needed and gives the
    //! bucket of \a m by the keyed hash of its key; a map that is not hardened whose chain of the bucket of \a m is full is
    //! hardened (tryHarden()), or, if it cannot be, takes \a m as it is; throws std::bad_alloc, with nothing changed,
    //! if the buckets cannot grow
    QORE_HASH_NOINLINE DLLLOCAL void insertSlow(HashMember* m);

    //! hardens the map (harden()); returns false, with nothing changed, if it cannot, so that a later insert tries
    //! again
    QORE_HASH_NOINLINE DLLLOCAL bool tryHarden();

    //! moves the members to a new bucket array of as many buckets by the keyed hashes of their keys; throws an
    //! exception, with nothing changed, if the array cannot be allocated or the secret key cannot be created
    DLLLOCAL void harden();
};

//! the searches of the key map of a hash are functions of their own with the map's search inlined (qore#7265)
/** The key to look up is passed to the map's search in registers, not in memory, and its hash and bytes are compared
    inline; the searches are not inlined into their callers, so that the code of their callers stays small
*/
#if defined(__GNUC__) || defined(__clang__)
#define QORE_HASH_FIND_INLINE __attribute__((noinline, flatten))
#else
#define QORE_HASH_FIND_INLINE
#endif

// QoreHashIterator private class
class DLLLOCAL qhi_priv {
public:
    //! the current member, if val is true
    HashMember* i = nullptr;
    bool val;

    DLLLOCAL qhi_priv() : val(false) {
    }

    DLLLOCAL qhi_priv(const qhi_priv& old) : i(old.i), val(old.val) {
    }

    DLLLOCAL bool valid() const {
        return val;
    }

    DLLLOCAL bool next(const qhlist_t& ml) {
        //printd(0, "qhi_priv::next() this: %p val: %d\n", this, val);
        i = val ? i->next : ml.front();
        val = i;
        return val;
    }

    DLLLOCAL bool prev(const qhlist_t& ml) {
        i = val ? i->prev : ml.back();
        val = i;
        return val;
    }

    DLLLOCAL void reset() {
        val = false;
    }

    DLLLOCAL static qhi_priv* get(HashIterator& i) {
        return i.priv;
    }
};

#ifdef DEBUG
//! the number of hashes that exist in the process (debug builds only: dbg_live_hash_count(); qore#7763)
DLLLOCAL extern std::atomic<int64> qore_dbg_live_hashes;
#endif

class DLLLOCAL qore_hash_private {
public:
    //! the members in their order
    qhlist_t member_list;
    //! the members by key
    qore_hash_member_map hm;
    // either hashdecl or complexTypeInfo can be set, but not both
    const TypedHashDecl* hashdecl = nullptr;
    //! the type of the container; holds a reference to a mortal derived type (issue #6419)
    QoreTypeRefSlot complexTypeInfo;
    unsigned obj_count = 0;
    //! set when a weak reference is made to the hash (or a copy-on-write copy of such a hash): it needs a scan
    //! whatever it holds (needsScan()), so that the counts of its holders do not change with the values stored in it
    //! through a weak reference, as the holders off the path of such a write are not known (qore#7318); never cleared
    std::atomic<bool> weak_pinned{false};
    //! set on a pinned hash that a registered object or a variable that a closure of a registered graph captured holds
    //! (or held): a write through a weak reference to it applies the rule of its owner, which the write does not
    //! resolve (see LValueHelper::lockWeakHash(), qore#8936); never cleared
    std::atomic<bool> weak_registered{false};
    //! set when a process-wide registration or a publication reaches the hash, or a weak reference to it is taken
    //! through one (see qore_container_mark_registered()): code that a sandbox governs cannot change it through a weak
    //! reference, which no check of the registered values sees (qore#6948); never cleared; unlike weak_registered,
    //! also set on a hash that no weak reference pinned, and a change through a weak reference is made in place, with
    //! the lock of these changes held; in the padding before weak_commits
    std::atomic<bool> registry_reached{false};
    //! set when a public member of an object with the rule of lent objects reaches the hash through a weak reference
    //! (see qore_container_mark_lent()): code that a sandbox governs cannot change it through a weak reference, which
    //! no check of the object sees (qore#9701); never cleared; unlike a hash with weak_registered, it is changed in
    //! place with the lock of the changes through weak references held; in the padding before weak_commits
    std::atomic<bool> lent_reached{false};
    //! the number of the commits of changes made to the hash through weak references while it is part of a registered
    //! graph (LValueHelper::commitWeakRegistered(), qore#8936), modulo 2^16: a commit that waited with the lvalue's lock
    //! released tells by it that another one was made meanwhile; in the padding before weak_holders
    std::atomic<uint16_t> weak_commits{0};
    //! the number of weak references (:=) that designate the hash: raised and released by the weak reference nodes
    //! only (not by the weak references of the collector and of serialization, see weakRefs); a share of a hash that
    //! has them gives the new holder a copy (qore#7342); a container that only holds such a hash is shared (David)
    //! (raised also by the hold of a weak assignment from a variable, QoreWeakSourceHold, while it makes its weak
    //! reference)
    //! the marks of the designation of the hash through a variable (QoreWeakSourceWord) are in the top bits; they are
    //! set only while the count is not zero and cleared with the release of the last one, so that the value is zero
    //! exactly when the count is, but for the mark of a pinned container (QoreWeakSourceWord::Pinned), which the inline
    //! test of JIT and AOT code leaves out (qore#9615, qore#9670)
    std::atomic<unsigned> weak_holders{0};
    QoreContainerWeakRefs weakRefs;
    //! the number of weak references that exist and designate the hash, without the counts that weak assignments hold
    //! before they have decided or made theirs (QoreWeakSourceHold), which weak_holders has too (qore#9670)
    /** Raised after weak_holders and released before it, so that it is never more than that.  The answer lasts only for
        a thread that holds a count in weak_holders (qore_weak_source_hold_counted())
    */
    std::atomic<unsigned> weak_designations{0};
#ifndef NDEBUG
    //! the number of lvalue helpers changing the container through a weak reference that it is designated by, which
    //! its other owners share (qore#7297): the assertions of uniqueness of its changes accept it then
    std::atomic<int> weak_change{0};

    //! also true for a hash that a weak reference designates or designated while the thread makes a change of a
    //! registered object in place (LValueHelper::lockMemberChange()): a thread that reads the hash through a weak
    //! reference, or that found it not registered yet, takes its reference to it without the lock
    DLLLOCAL bool weakChangeAllowed() const;
#endif
#ifdef DEBUG
    bool is_obj = false;
    //! true while the members are freed (freeMembers(), and the release of the hash from QoreHashNode::derefImpl()
    //! until finishFreeMembers()): no code can look up, change or iterate the members then (qore#7569)
    /** freeMembers() empties the key map and the member list before it deletes the members; a read through a weak
        reference gets an empty stand-in during the release (lockWeak()), so no access path reaches the hash then.  A
        new access path that did not would read a hash that loses its members: assertNotReleasing() makes it fail in
        debug builds; release builds have no flag.  It is asserted by
        the member lookups (findMember(), and so the lvalue helpers, hash_assignment_priv, findCreateMember()), the
        hash iterators, the copies (copy(), copyIntern(), evalImpl()), membersEqual(), getKeys(), getValues(), the
        first and last key and value accessors, and the JIT's hashdecl slot access.
    */
    bool releasing = false;
#endif
    //! false if the hash cannot be changed: it was freed, or it is a copy of a freed hash (see copyFreedState())
    bool valid = true;
    //! true once the hash has been freed (see QoreHashNode::derefImpl())
    bool freed = false;
    //! true if the weak holders of the hash hold one reference of their own since its free started (see
    //! QoreContainerWeakRefs)
    bool weak_hold = false;
    //! true while the values that were saved in a hash of thread-local data during its release are freed: nothing can
    //! be saved in it then (see clear() and checkClearingSave())
    bool refuse_saves = false;
    //! true while the hash keeps the declarations that the common type of its values names (see pinCommonType())
    bool common_type_pinned = false;
    //! true if nothing is left to be done to keep the current common type (see keepCommonType())
    bool common_type_kept = false;
    //! the estimated memory of the members (see sbMemberSize()); always kept, so that it is right when charged
    size_t sb_bytes = 0;
    //! the sandbox memory charge of the members (see design/sandbox-resource-limits.md); synced with sb_bytes
    QoreSandboxChargeRecord sb;

    DLLLOCAL qore_hash_private() {
#ifdef DEBUG
        qore_dbg_live_hashes.fetch_add(1, std::memory_order_relaxed);
#endif
    }

#ifdef DEBUG
    //! runs the hook that dbg_hash_access_during_release() arms, at each step of the release of a hash: at the start
    //! of freeMembers() and of each freeNextMember() call, while \c releasing is set (qore#7569)
    DLLLOCAL void dbgReleaseStep();

    //! runs the hook that dbg_watch_container() sets, at each access that assertNotReleasing() checks
    DLLLOCAL void dbgAccess() const;
#endif

    //! asserts that the members are not being freed (see \c releasing); nothing in a release build
    DLLLOCAL void assertNotReleasing() const {
#ifdef DEBUG
        assert(!releasing);
        dbgAccess();
#endif
    }

    //! the estimated memory of a member: the member (which is its node in the member list and in the key map), its
    //! key and its bucket in the key map (qore#7272)
    DLLLOCAL static size_t sbMemberSize(const HashMember* m) {
        return sizeof(HashMember) + m->key.size() + sizeof(HashMember*);
    }

    //! Accounts a member that was added
    DLLLOCAL void sbAdd(const HashMember* m) {
        sb_bytes += sbMemberSize(m);
        if (sb.charge || qore_sb_mem.charge) {
            sb.sync(sb_bytes);
        }
    }

    //! Accounts a member that is removed
    DLLLOCAL void sbRemove(const HashMember* m) {
        size_t size = sbMemberSize(m);
        sb_bytes = size > sb_bytes ? 0 : sb_bytes - size;
        if (sb.charge) {
            sb.sync(sb_bytes);
        }
    }

    //! Charges the members to the given charge if they are not charged; for the only holder of the hash
    DLLLOCAL void adoptCharge(QoreSandboxCharge* charge) {
        sb.adopt(charge, sb_bytes);
    }

    //! Accounts the removal of all members
    DLLLOCAL void sbClear() {
        sb_bytes = 0;
        sb.release();
    }

    // hashes should always be empty by the time they are deleted
    // because object destructors need to be run...
    DLLLOCAL ~qore_hash_private();

    //! Keeps the declarations that \a ti names instead of the ones kept before, until unpinCommonType() is called or
    //! the hash is freed, in this thread
    /** For the result of a hash map operator or a hash literal, whose state between two values is the common type of
        the values so far: a value that replaces the value of a key can release the last value of that type (see
        QoreTypeDeclPin).  The result is not visible to other code
        while it is built, and it is released on every path that leaves the operator before its end.  Nothing is
        allocated for a type that names no user declaration.

        A type that was read from a hash, a list or an object needs this only when the value leaves the hash, as the
        value itself keeps its type (see startCommonType() and keepCommonType()).
    */
    DLLLOCAL void pinCommonType(const QoreTypeInfo* ti);

    //! Starts the common type of the values with \a ti, the type of the first value \a v, which the hash has stored
    /** Nothing is allocated for a hash, a list or an object: keepCommonType() is called before such a value is
        replaced.  A weak reference and an enum value do not own the declaration that their type names.
    */
    DLLLOCAL void startCommonType(const QoreValue& v, const QoreTypeInfo* ti) {
        common_type_kept = false;
        if (!v.isEnum()) {
            constexpr uint64_t Keepers = (1ULL << NT_NOTHING) | (1ULL << NT_NULL) | (1ULL << NT_INT)
                | (1ULL << NT_FLOAT) | (1ULL << NT_BOOLEAN) | (1ULL << NT_STRING) | (1ULL << NT_NUMBER)
                | (1ULL << NT_DATE) | (1ULL << NT_BINARY) | (1ULL << NT_HASH) | (1ULL << NT_LIST)
                | (1ULL << NT_OBJECT);
            qore_type_t t = v.getType();
            if (t >= 0 && t < 64 && ((Keepers >> t) & 1)) {
                return;
            }
        }
        pinCommonType(ti);
    }

    //! Keeps the common type \a ti of the values before a value of the hash is released
    /** @param ti the common type of the values so far, or nullptr if there is none
    */
    DLLLOCAL void keepCommonType(const QoreTypeInfo* ti) {
        if (ti && !common_type_kept) {
            pinCommonType(ti);
        }
    }

    //! QoreTypeInfo::matchCommonType() for a value after the first one; keeps the common type if it changes, as it is
    //! then no longer the type of a value, and releases what is kept if there is no common type anymore
    DLLLOCAL bool matchCommonType(const QoreTypeInfo*& ctype, const QoreTypeInfo* vtype) {
        const QoreTypeInfo* old = ctype;
        if (!QoreTypeInfo::matchCommonType(ctype, vtype)) {
            unpinCommonType();
            return false;
        }
        if (ctype != old) {
            pinCommonType(ctype);
        }
        return true;
    }

    //! Releases what pinCommonType() keeps, if anything
    DLLLOCAL void unpinCommonType() {
        if (common_type_pinned) [[unlikely]] {
            releaseCommonTypePin();
        }
    }

    //! unpinCommonType() of a hash that keeps declarations; out of line, as only few hashes do
    DLLLOCAL void releaseCommonTypePin();

    DLLLOCAL static QoreHashNode* newHash(bool needs_eval) {
        QoreHashNode* h = new QoreHashNode;
        if (needs_eval) {
            h->value = false;
            h->needs_eval_flag = true;
        }
        return h;
    }

    DLLLOCAL static void clearNeedsEval(QoreHashNode& h) {
        h.value = true;
        h.needs_eval_flag = false;
    }

    DLLLOCAL static void setNeedsEval(QoreHashNode& h) {
        h.value = false;
        h.needs_eval_flag = true;
    }

    //! frees the members of a hash that has no other reference and that no code can reach (an object's members when
    //! the object is released)
    /** always inlined, as freeMembers(): its callers release every deleted object's members (qore_object_private::
        cleanup() and QoreInternalDataSet::releaseIntern()), and GCC called it out of line once it had two callers in
        two functions, which cost the deletion of every object 19 instructions (bench-internal.q:po, qore#6929)
    */
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((always_inline))
#endif
    DLLLOCAL static void clear(QoreHashNode& h, ExceptionSink* xsink, bool reverse = false) {
        assert(h.is_unique());
        h.priv->freeMembers(xsink, reverse);
    }

    DLLLOCAL int checkValid(ExceptionSink* xsink) {
        if (!valid) {
            // as qore_list_private::checkValid(): a caller can have no exception sink (the merge of the public API)
            if (xsink) {
                xsink->raiseException("HASH-ERROR", "Cannot modify a hash that has already gone out of scope");
            }
            return -1;
        }
        return 0;
    }

    //! returns the member with the key \a key, or nullptr
    /** A hash without members is not searched, so that its key is not hashed (qore#7194); neither is a hardened hash,
        whose search gives the bucket of the key by its keyed hash (qore_hash_member_map::findSlow(), qore#7557)
    */
    QORE_HASH_FIND_INLINE DLLLOCAL HashMember* findMember(const char* key) const {
        assertNotReleasing();
        // the miss path is only the call of findSlow(), which returns nullptr for a map without members, for the
        // same reason as in findMember(const char*, size_t)
        return hm.fastFind() ? hm.find(qore_hash_lookup_key(key)) : hm.findSlow(key);
    }

    //! returns the member with the key \a key of \a len bytes, or nullptr
    QORE_HASH_FIND_INLINE DLLLOCAL HashMember* findMember(const char* key, size_t len) const {
        assertNotReleasing();
        // the miss path is only the call of findSlow(), which returns nullptr for a map without members: a test of the
        // member count here makes GCC keep the arguments on the stack across the hash call of the fast path, as this
        // search is the one of object members (bench-member rows)
        return hm.fastFind() ? hm.find(qore_hash_lookup_key(key, len)) : hm.findSlow(key, len);
    }

    //! returns the member with the key \a key, or nullptr
    /** GCC passes the fields of the key in registers (an IPA-SRA clone) as long as each caller does nothing with
        its key but pass it to calls; the find-or-create functions that create the member of their key inline use
        findMemberForCreate() instead (qore#7763)
    */
    QORE_HASH_FIND_INLINE DLLLOCAL HashMember* findMember(const qore_hash_lookup_key& key) const {
        assertNotReleasing();
        return hm.fastFind() ? hm.find(key) : (hm.empty() ? nullptr : hm.findSlow(key.str, key.len));
    }

    //! findMember(const qore_hash_lookup_key&) for the find-or-create functions of QoreHashNode.cpp, which create the
    //! member of \a key inline when it is not found (createMemberKnownAbsentInline()), so that the other callers
    //! keep the search with the key in registers (qore#7763)
    QORE_HASH_FIND_INLINE DLLLOCAL HashMember* findMemberForCreate(const qore_hash_lookup_key& key) const {
        assertNotReleasing();
        return hm.fastFind() ? hm.find(key) : (hm.empty() ? nullptr : hm.findSlow(key.str, key.len));
    }

    //! returns the member with the key \a key, whose hash is \a hash, or nullptr
    QORE_HASH_FIND_INLINE DLLLOCAL HashMember* findMemberPrehashed(const char* key, size_t hash) const {
        assertNotReleasing();
        return hm.fastFind() ? hm.find(qore_hash_lookup_key(key, strlen(key), hash)) : (hm.empty() ? nullptr : hm.findSlow(key));
    }

    //! Returns true if each member of this hash has a member of \a other with the same key whose value is equal to
    //! its value by \a value_equal (qore#7266)
    /** Compares the members of two hashes of the same size for the equality operators.  It walks both member lists
        together while the keys of the members are the same (by length and inline, without hashing the key); from
        the first pair of members whose keys differ on, it looks each remaining key of this hash up in the key map of
        \a other.  The values are compared in the order of the members of this hash, with the value of this hash as
        the first argument of \a value_equal, as a lookup of every key in \a other does, so that the result, the
        exceptions raised and the order of the comparisons are the same.

        @param other the other hash; the caller has checked that it has as many members as this hash
        @param value_equal a function taking the value of a member of this hash and the value of the member of
        \a other with the same key, returning true if they are equal; the comparison ends with false as soon as it
        returns false

        @return true if every member of this hash has a member of \a other with the same key and an equal value
    */
    template <typename F>
    DLLLOCAL bool membersEqual(const qore_hash_private& other, F&& value_equal) const {
        assertNotReleasing();
        other.assertNotReleasing();
        assert(size() == other.size());
        const HashMember* m = member_list.front();
        // the hashes have as many members (the callers check it), so the walk ends at the end of both lists; it counts
        // the members instead of testing both lists' ends, which costs a test less per member (qore#7272)
        const HashMember* om = other.member_list.front();
        for (size_t n = size(); n; --n, m = m->next, om = om->next) {
            if (!qore_key_equal(m->key.data(), m->key.size(), om->key.data(), om->key.size())) [[unlikely]] {
                break;
            }
            // the keys are unique, so the member with the same key is the member at the same place
            if (!value_equal(m->val, om->val)) [[unlikely]] {
                return false;
            }
        }
        for (; m; m = m->next) {
            // the key is searched with the hash that the member keeps (qore#7265)
            const HashMember* found = other.findMember(qore_hash_lookup_key(m->key.data(), m->key.size(), m->hash));
            if (!found || !value_equal(m->val, found->val)) {
                return false;
            }
        }
        return true;
    }


    DLLLOCAL QoreValue getKeyValueIntern(const char* key) const;

    DLLLOCAL QoreValue getKeyValuePrehashed(const char* key, size_t hash, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue getKeyValueExistencePrehashed(const char* key, size_t hash,
            bool& exists, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue getKeyValueExistencePrehashedIntern(const char* key, size_t hash,
            bool& exists) const;

    DLLLOCAL QoreValue getKeyValueExistence(const char* key, bool& exists, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue getKeyValueExistenceIntern(const char* key, bool& exists) const;

    DLLLOCAL int checkKey(const char* key, ExceptionSink* xsink) const;

    // raises an INVALID-MEMBER exception if the key cannot be assigned in a hashdecl hash
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkLValueKey(const char* key, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue getReferencedKeyValueIntern(const char* key) const {
        bool exists;
        return getReferencedKeyValueIntern(key, exists);
    }

    DLLLOCAL QoreValue getReferencedKeyValueIntern(const char* key, bool& exists) const {
        assert(key);
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMember(key);
        if (m) {
            exists = true;
            return m->val.refSelf();
        }

        exists = false;
        return QoreValue();
    }

    //! returns the value of the key \a key of \a len bytes with a reference, or no value; \a exists is set if the
    //! key exists
    DLLLOCAL QoreValue getReferencedKeyValueIntern(const char* key, size_t len, bool& exists) const {
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMember(key, len);
        if (m) {
            exists = true;
            return m->val.refSelf();
        }

        exists = false;
        return QoreValue();
    }

    //! returns the value of the key with a reference, or no value; \a exists is set if the key exists
    DLLLOCAL QoreValue getReferencedKeyValueIntern(const qore_hash_lookup_key& key, bool& exists) const {
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMember(key);
        if (m) {
            exists = true;
            return m->val.refSelf();
        }

        exists = false;
        return QoreValue();
    }

    DLLLOCAL QoreValue getReferencedKeyValuePrehashedIntern(
            const char* key, size_t hash) const {
        assert(key);
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMemberPrehashed(key, hash);
        return m ? m->val.refSelf() : QoreValue();
    }

    //! returns the value of the key with a reference as getKeyValue() finds it: raises an exception if the hash is a
    //! hashdecl hash without such a member
    /** The value is found and referenced with the lock of the changes through weak references held, if one designates
        the hash (qore#9670): code that keeps or uses the value of a hash that other threads can change reads it so
    */
    DLLLOCAL QoreValue getReferencedKeyValue(const char* key, ExceptionSink* xsink) const {
        if (checkKey(key, xsink)) {
            return QoreValue();
        }
        return getReferencedKeyValueIntern(key);
    }

    //! as above, for a key in any encoding
    DLLLOCAL QoreValue getReferencedKeyValue(const QoreString& key, ExceptionSink* xsink) const;

    //! as above, for a key whose hash is known
    DLLLOCAL QoreValue getReferencedKeyValuePrehashed(const char* key, size_t hash, ExceptionSink* xsink) const {
        if (checkKey(key, xsink)) {
            return QoreValue();
        }
        return getReferencedKeyValuePrehashedIntern(key, hash);
    }

    DLLLOCAL int64 getKeyAsBigInt(const char* key, bool &found) const {
        assert(key);
        // a change through a weak reference empties the member before it stores the new value (qore#9670)
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMember(key);

        if (m) {
            found = true;
            return m->val.getAsBigInt();
        }

        found = false;
        return 0;
    }

    DLLLOCAL bool getKeyAsBool(const char* key, bool& found) const {
        assert(key);
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMember(key);

        if (m) {
            found = true;
            return m->val.getAsBool();
        }

        found = false;
        return false;
    }

    DLLLOCAL bool existsKey(const char* key) const {
        assert(key);
        QoreWeakReadGuard guard(weak_holders);
        return findMember(key) != nullptr;
    }

    DLLLOCAL bool existsKeyValue(const char* key) const {
        assert(key);
        QoreWeakReadGuard guard(weak_holders);
        const HashMember* m = findMember(key);
        return m && !m->val.isNothing();
    }

    //! returns the member of \a key, which is created if the hash does not have it
    /** The key is hashed once, for the search and for a new member; not inline, so that the key and its hash are
        not on the stack frames of its inline callers, such as the IR interpreter's (qore#7265)
    */
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    DLLLOCAL HashMember* findCreateMember(const char* key);

    // as above; "created" is set to true if the member did not exist and was created here
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    DLLLOCAL HashMember* findCreateMember(const char* key, bool& created);

    //! returns the member of \a key, whose hash is \a hash, which is created if the hash does not have it
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    DLLLOCAL HashMember* findCreateMemberPrehashed(const char* key, size_t hash);

    //! creates the member of the key \a key, which the hash does not have
    /** The functions that create members are not inline, so that their code is not copied into the inline code of
        their callers (qore#7265)
    */
    // not inline: the key and its hash would otherwise be on the stack frames of its inline callers, such as the IR
    // interpreter's (via setKeyValueKnownAbsent())
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    DLLLOCAL HashMember* createMemberKnownAbsent(const char* key);

    //! creates the member of the key \a key, which the hash does not have
    DLLLOCAL HashMember* createMemberKnownAbsent(const qore_hash_lookup_key& key);

    //! createMemberKnownAbsent(const qore_hash_lookup_key&), always inlined into the find-or-create functions of
    //! QoreHashNode.cpp (findCreateMember(const char*, bool&), findCreateMemberFor(), findCreateMemberPrehashed()),
    //! so that a new member costs no call more than its allocation, whatever the number of the callers (qore#7763);
    //! defined and used only in QoreHashNode.cpp
    QORE_HASH_ALWAYS_INLINE DLLLOCAL inline HashMember* createMemberKnownAbsentInline(const qore_hash_lookup_key& key);

    //! creates a member with the key of the member \a old of another hash, which this hash does not have, without
    //! hashing the key (qore#7265)
    /** @param old the member of the other hash, whose key map is of the same kind as the key map of this hash (see
        reserveForCopy())
        @param copy_layout the value that reserveForCopy() returned: true if the key map of this hash has no fewer
        buckets than the key map of the other hash, so that the chains of its buckets need no check (qore#7557)
    */
    /** inline (as before qore#7557, when the compiler inlined it into the copy loops), so that a copy of a hash
        calls no function per member but to allocate it
    */
    QORE_HASH_ALWAYS_INLINE DLLLOCAL HashMember* createMemberKnownAbsent(const HashMember& old, bool copy_layout) {
#ifdef DEBUG
        // the debug hook of a failed allocation (dbg_fail_allocation(); qore#7466), as in the other ways to create a
        // member (qore#7763)
        if (qore_dbg_hash_member_fails()) {
            throw std::bad_alloc();
        }
#endif
        if (!copy_layout) [[unlikely]] {
            // the key map of this hash has fewer buckets than that of the other hash, or is hardened: the insert
            // checks the chain, or gives the bucket by the keyed hash; the hash is the member hash that insert() takes
            return addMemberKnownAbsent(new HashMember(old.key, old.hash));
        }
        HashMember* m = new HashMember(old.key, old.hash);
        assert(m->hash == hm.hashOf(m->key.data(), m->key.size()));
        assert(!findMember(qore_hash_lookup_key(m->key.c_str(), m->key.size())));
        // only the key map can fail to take the member (when its buckets grow); the member is deleted then
        std::unique_ptr<HashMember> holder(m);
        hm.insertCopy(m);
        holder.release();
        member_list.push_back(m);
        sbAdd(m);
        return m;
    }

    //! adds the new member \a m, whose key the hash does not have, at the end of the hash; takes over \a m
    DLLLOCAL HashMember* addMemberKnownAbsent(HashMember* m);

    //! addMemberKnownAbsent(), always inlined into createMemberKnownAbsentInline() (qore#7763); defined and used
    //! only in QoreHashNode.cpp
    QORE_HASH_ALWAYS_INLINE DLLLOCAL inline HashMember* addMemberKnownAbsentInline(HashMember* m);

    //! sets the value of a new member \a om, which has no value, without type checks; takes over the reference of \a v
    //! stores a value that the hash shares with the container it is copied from in the new member \a om, without the
    //! share check of a member store (qore#7342)
    /** The hash is a new owner of a list or hash that it takes so, which is recorded (qore_weak_source_share(),
        qore#9615); the caller took the reference before
    */
    DLLLOCAL void setNewMemberValue(HashMember* om, QoreValue v) {
        assert(om->val.isNothing());
        om->val = v;
        if (needs_scan(v)) {
            incScanCount(1);
        }
        qore_weak_source_share(v);
    }

    DLLLOCAL QoreValue& getValueRef(const char* key) {
        return findCreateMember(key)->val;
    }

    //! removes the member \a om from the key map and the member list, and deletes it
    /** The value is not released: the caller takes it first and releases it after this call, as releasing it can
        run code that changes the hash
    */
    DLLLOCAL void internDeleteKey(HashMember* om) {
        hm.erase(om);
        member_list.unlink(om);
        sbRemove(om);
        delete om;
    }

    DLLLOCAL void deleteKey(const char* key, ExceptionSink *xsink) {
        assert(key);

        HashMember* om = findMember(key);
        if (!om) {
            return;
        }

        // an object is deleted only if the current code may delete it (not a system constant object); otherwise the
        // key is left as it is (qore#6842)
        if (om->val.getType() == NT_OBJECT
            && qore_check_object_delete(*om->val.get<const QoreObject>(), "delete", xsink)) {
            return;
        }
        // the value is taken and the member deleted before the value is released, as releasing it can run code
        // that changes the hash
        AbstractQoreNode* n = om->val.assignNothing();
        internDeleteKey(om);

        // dereference node if present
        if (n) {
            if (needs_scan(n))
                incScanCount(-1);

            if (n->getType() == NT_OBJECT)
                reinterpret_cast<QoreObject*>(n)->doDelete(xsink);
            n->deref(xsink);
        }
    }

    // removes the value and dereferences it, without performing a delete on it
    DLLLOCAL void removeKey(const char* key, ExceptionSink *xsink) {
        takeKeyValueIntern(key).discard(xsink);
    }

    DLLLOCAL QoreValue takeKeyValueIntern(const char* key, qore_object_private* obj = nullptr);

    //! Takes the value of a key for delete or remove (qore#7306)
    /** a hash freed under a weak reference and a copy of one (qore#7163) are empty: the key is not found, and
        HASH-ERROR is raised then, which costs nothing when the key is removed; the hash can be shared (the hash of a
        weak reference), so its uniqueness is not asserted

        @return the value of the key, or NOTHING if it does not exist or an exception was raised
    */
    DLLLOCAL QoreValue takeRemovedKey(const char* key, ExceptionSink* xsink);

    //! Raises HASH-ERROR for delete or remove that removes nothing from a hash freed under a weak reference or from a
    //! copy of one (qore#7163), which is empty; the removers call it only when they remove nothing (qore#7306)
    /** @return -1 if the hash cannot be changed and HASH-ERROR was raised, 0 if not
    */
    DLLLOCAL int checkRemovalValid(ExceptionSink* xsink) {
        // a hash whose last reference was released is empty, and so is a copy of it
        assert(valid || hm.empty());
        return checkValid(xsink);
    }

    DLLLOCAL QoreValue takeKeyValueIntern(const char* key, bool& exists) {
        assert(key);

        HashMember* om = findMember(key);
        if (!om) {
            exists = false;
            return QoreValue();
        }
        exists = true;

        QoreValue rv = om->val;
        internDeleteKey(om);

        if (needs_scan(rv))
            incScanCount(-1);

        return rv;
    }

    DLLLOCAL const char* getFirstKey() const  {
        assertNotReleasing();
        return member_list.empty() ? nullptr : member_list.front()->key.c_str();
    }

    DLLLOCAL const char* getLastKey() const {
        assertNotReleasing();
        return member_list.empty() ? nullptr : member_list.back()->key.c_str();
    }

    DLLLOCAL QoreListNode* getKeys() const;

    DLLLOCAL void merge(const qore_hash_private& h0, ExceptionSink* xsink);
    DLLLOCAL void mergeNative(const qore_hash_private& h, ExceptionSink* xsink);
    DLLLOCAL static int setKeyValueCanonical(QoreHashNode& hash, const char* key, QoreValue value,
        ExceptionSink* xsink);

    //! assigns a key as setKeyValueCanonical() does, taking a reference of its own to \a value, which the caller
    //! keeps, once the member exists: memory that cannot be allocated for the member or the assignment never leaks
    //! the value (qore#7466); \a res, if not nullptr, takes a reference to the value stored
    DLLLOCAL static int setKeyValueCanonicalBorrowed(QoreHashNode& hash, const char* key, const QoreValue& value,
        ExceptionSink* xsink, QoreValue* res = nullptr);

    DLLLOCAL static int setKeyValueLexical(QoreHashNode& hash, const char* key, QoreValue value,
        ExceptionSink* xsink, LexicalSemanticPolicy policy);

    //! assigns a key as setKeyValueCanonicalBorrowed() does and gives the value stored, which the hash holds, and which
    //! its value type can convert; for the result of a hash map operator in compiled code
    /** @param common_type the common type of the values of the hash so far, or nullptr if there is none; it is kept
        (see keepCommonType()) before a value of the key is released
        @param stored the value stored after a successful assignment, without a reference

        @return 0 for OK, -1 if the value was not stored
    */
    DLLLOCAL static int setKeyValueKeepType(QoreHashNode& hash, const char* key, const QoreValue& value,
        const QoreTypeInfo* common_type, QoreValue& stored, ExceptionSink* xsink);

    //! assigns a key of the result of a hash map operator of the AST interpreter as setKeyValueKeepType() does; takes
    //! the reference of \a value
    template <bool Lexical>
    DLLLOCAL static int setMappedKeyValue(QoreHashNode& hash, const char* key, QoreValue value,
        const QoreTypeInfo* common_type, QoreValue& stored, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    //! assigns a key of a hash literal as setMappedKeyValue() does; the value stored is not needed there
    template <bool Lexical>
    DLLLOCAL static int setLiteralKeyValue(QoreHashNode& hash, const char* key, QoreValue value,
        const QoreTypeInfo* common_type, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    // to be called when a lock is held to avoid dereferencing in the lock
    DLLLOCAL void merge(const qore_hash_private& h, SafeDerefHelper& sdh, ExceptionSink* xsink);

    DLLLOCAL void merge(const qore_hash_private& h, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    DLLLOCAL int getLValue(const char* key, LValueHelper& lvh, bool for_remove, ExceptionSink* xsink);

    DLLLOCAL void getTypeName(QoreString& str) const {
        if (hashdecl)
            str.sprintf("hash<%s>", hashdecl->getName());
        else if (complexTypeInfo)
            str.concat(QoreTypeInfo::getName(complexTypeInfo));
        else
            str.concat("hash");
    }

    // issue #3877: returns a typed list
    DLLLOCAL QoreListNode* getValues() const;

    DLLLOCAL QoreHashNode* getSlice(const QoreListNode* value_list, ExceptionSink* xsink) const;

    DLLLOCAL QoreHashNode* getCopy() const {
        QoreHashNode* h = new QoreHashNode;
        if (hashdecl) {
            h->priv->setHashDecl(hashdecl);
        } else if (complexTypeInfo) {
            h->priv->complexTypeInfo = complexTypeInfo;
        }
        return h;
    }

    DLLLOCAL QoreHashNode* getEmptyCopy(bool is_value) const {
        QoreHashNode* h = newHash(!is_value);
        if (hashdecl) {
            h->priv->setHashDecl(hashdecl);
        } else if (complexTypeInfo) {
            h->priv->complexTypeInfo = complexTypeInfo;
        }
        return h;
    }

    //! returns the hashdecl of the two that inherits the other, or nullptr if neither inherits the other
    DLLLOCAL static const TypedHashDecl* getInheritingHashDecl(const TypedHashDecl* a, const TypedHashDecl* b);

    //! returns a copy of the hash with the type of its sum with \a other (ex: <tt>h + other</tt>)
    DLLLOCAL QoreHashNode* copyCheckNewType(const qore_hash_private& other) const {
        QoreWeakReadGuard guard(weak_holders);
        // a new value, which can be changed also when this hash was freed (see copyFreedState())
        QoreHashNode* rv = getCopy();
        copyInternOrRelease(rv);
        if (hashdecl || other.hashdecl) {
            if (!hashdecl || !other.hashdecl || !hashdecl->equal(other.hashdecl)) {
                // issue #6023: if one hashdecl inherits the other, the result is a hash of the child, which declares
                // every key of both
                const TypedHashDecl* hd = hashdecl && other.hashdecl
                    ? getInheritingHashDecl(hashdecl, other.hashdecl)
                    : nullptr;
                if (!hd) {
                    rv->priv->setHashDecl(nullptr);
                    rv->priv->complexTypeInfo = autoHashTypeInfo;
                } else if (hd != hashdecl) {
                    rv->priv->setHashDecl(hd);
                }
            }
        } else {
            const QoreTypeInfo* orig_ctype, * ctype;
            orig_ctype = ctype = QoreTypeInfo::getUniqueReturnComplexHash(complexTypeInfo);
            const QoreTypeInfo* newElementType = QoreTypeInfo::getUniqueReturnComplexHash(other.complexTypeInfo);
            if ((!ctype || ctype == anyTypeInfo) && (!newElementType || newElementType == anyTypeInfo)) {
                rv->priv->complexTypeInfo = nullptr;
            } else if (QoreTypeInfo::matchCommonType(ctype, newElementType)) {
                rv->priv->complexTypeInfo = ctype == orig_ctype ? complexTypeInfo.get() : qore_get_complex_hash_type(ctype);
            } else {
                rv->priv->complexTypeInfo = autoHashTypeInfo;
            }
        }
        return rv;
    }

    //! returns a copy of the hash converted to another type: a new hash, which can be changed also when this hash was
    //! freed under a weak reference (qore#7199; see copyFreedState())
    DLLLOCAL QoreHashNode* copy(const QoreTypeInfo* newComplexTypeInfo) const {
        QoreWeakReadGuard guard(weak_holders);
        QoreHashNode* h = new QoreHashNode;
        h->priv->complexTypeInfo = newComplexTypeInfo;
        copyInternOrRelease(h);
        return h;
    }

    // strip = copy without type information
    DLLLOCAL QoreHashNode* copy(bool strip = false) const {
        QoreWeakReadGuard guard(weak_holders);
        // issue #2791: perform type stripping at the source
        if (!strip || (!complexTypeInfo && !hashdecl)) {
            QoreHashNode* h = getCopy();
            copyInternOrRelease(h);
            copyFreedState(*h->priv);
            return h;
        }
        return copyStripped();
    }

    //! returns true if a weak reference designates the hash, so that it can change whatever holds it (qore#9670)
    /** A function that recurses with the nesting of a value tests this and makes its copy (QoreWeakReadSnapshot) in a
        function of its own that is not inlined: the frames of the ordinary case then do not grow, so that a value can
        be nested as deeply as without weak references.  A container that is not designated here cannot be designated
        while its holders keep it (see QoreWeakReadGuard); the containers in it are tested when they are read.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool isDesignated() const {
        return weak_holders.load(std::memory_order_seq_cst);
    }

    //! returns a copy of the hash if a weak reference designates it, otherwise nullptr: for an operation that reads the
    //! hash while it can run other code, so that it cannot hold the lock of the changes through weak references
    //! (QoreWeakReadGuard, qore#9670)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreHashNode* copyIfDesignated() const {
        if (isDesignated()) [[unlikely]] {
            return copy();
        }
        return nullptr;
    }

    //! returns a copy without type information (copy() with \a strip); memory that cannot be allocated for a member
    //! releases the copy (qore#7763)
    DLLLOCAL QoreHashNode* copyStripped() const;

    //! releases a copy that could not be made (qore#7763)
    DLLLOCAL static void releaseFailedCopy(QoreHashNode* h) __attribute__((noinline, cold));

    //! copies the members to the new hash \a h as copyIntern() does; memory that cannot be allocated for a member
    //! releases \a h and the members copied before the exception goes on (qore#7763); out of line, so that the
    //! handler is not repeated in each caller of copy()
    DLLLOCAL void copyInternOrRelease(QoreHashNode* h) const;

    //! A copy of a freed hash cannot be changed either (qore#7163)
    /** A hash freed under weak references is held by its weak holders (see QoreContainerWeakRefs), so a new
        reference to it is never its only one, and changing the hash through that reference copies it; the copy reads
        as empty, as the hash does, and changing it raises \c HASH-ERROR, as changing the hash itself does.  A value
        computed from it (its sum with another hash) is a new hash, and so are its conversion to another hash type (a
        cast or the hash given to a variable or parameter of another type: getPlainHash(), newComplexHashFromHash())
        and a new expression made from it (makeNewValid()), which can be changed (qore#7199).

        The copy is not freed: it is freed as any other hash when its last reference is released.
    */
    DLLLOCAL void copyFreedState(qore_hash_private& h) const {
        if (!valid) {
            h.valid = false;
        }
    }

    //! returns a new hash with the members of this one, which can be changed also when this hash was freed
    /** For a value computed from the hash (ex: <tt>h - "key"</tt>, <tt>h + obj</tt>), which is a new hash, as the sum
        with another hash is (copyCheckNewType()); copy() keeps the freed state, for a copy that stands for the hash
        itself (qore#7199)

        @param strip true to copy without type information, as copy() does
    */
    DLLLOCAL QoreHashNode* copyValue(bool strip = false) const {
        QoreHashNode* h = copy(strip);
        h->priv->valid = true;
        return h;
    }

    //! copies the members to the new hash \a h, which has none
    /** always inline, as the compiler inlined it before qore#7557, so that a copy of a small hash costs no call more
    */
    QORE_HASH_ALWAYS_INLINE DLLLOCAL void copyIntern(qore_hash_private& h) const {
        assertNotReleasing();
        bool copy_layout = h.reserveForCopy(*this);
        // copy all members to new object; a copy is not a new holder of the values: a weakly designated container in
        // the hash is shared with the copy, without the share check of a member store (qore#7342)
        for (const HashMember* i : member_list) {
            // the member is created before the reference is taken: memory that cannot be allocated for it never
            // leaks the value (qore#7763)
            HashMember* om = h.createMemberKnownAbsent(*i, copy_layout);
            h.setNewMemberValue(om, i->val.refSelf());
        }
    }

    //! prepares this new hash, which has no members, for the members of \a src: the key map takes them without a
    //! rehash (qore#7265)
    /** the key map of a hash that grows from empty doubles its buckets from qore_hash_member_map::MinBuckets;
        reserved, it has as many buckets as the next power of 2 from the number of keys, which is not more; the key
        map hashes its keys as the key map of \a src does (it is hardened if that one is, qore#7557), so that it takes
        the hashes of the members of \a src

        @return true if the chains of the buckets of the copy need no check (createMemberKnownAbsent()): its key map
        has no fewer buckets than the key map of \a src, so that the chain of a member is not longer than in \a src
    */
    DLLLOCAL bool reserveForCopy(const qore_hash_private& src) {
        assert(member_list.empty());
        assert(hm.empty());
        // the copy is a new hash, so its map is not hardened (insertCopy())
        assert(!hm.isHardened());
        if (src.hm.empty()) {
            return true;
        }
        hm.reserve(src.hm.size());
        return hm.copyKind(src.hm);
    }

    DLLLOCAL QoreHashNode* plusEquals(const QoreHashNode* h, ExceptionSink* xsink) const {
        // issue #2791: perform type stripping at the source
        // issue #3429: maintain types unless we have a plain hash; convert to hash<auto> if the types are not compatible
        ReferenceHolder<QoreHashNode> rv(copyCheckNewType(*h->priv), xsink);
        rv->priv->merge(*h->priv, xsink);
        return *xsink ? nullptr : rv.release();
    }

    DLLLOCAL QoreHashNode* evalImpl(ExceptionSink* xsink) const {
        assertNotReleasing();
        QoreHashNodeHolder h(getCopy(), xsink);
        qore_hash_private& hp = *h->priv;
        bool copy_layout = hp.reserveForCopy(*this);
        size_t count = 0;
        for (const HashMember* i : member_list) {
            if (++count % 100 == 0 && qore_check_cancel(xsink, "hash expression evaluation")) {
                return nullptr;
            }
            ValueEvalOptimizedRefHolder value(i->val, xsink);
            if (*xsink) {
                return nullptr;
            }
            // the keys of this hash are unique, and the new hash has none of them; the member is created here, so a
            // rejected assignment removes it again
            hash_assignment_priv ha(hp, hp.createMemberKnownAbsent(*i, copy_layout), true);
            ha.assign(value.takeReferencedValue(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        return h.release();
    }

    //! finds or creates the member of \a key for the assignment of \a value, which the caller has handed over
    /** Memory that cannot be allocated for the member (std::bad_alloc) releases the value before the exception goes
        on, so that a setter that takes the reference to its value never leaks it (qore#7763); never inlined, as
        findCreateMember() is not, so that the setters that call it stay as small as before and are inlined as before
    */
    DLLLOCAL __attribute__((noinline)) HashMember* findCreateMemberFor(const char* key, QoreValue value,
        ExceptionSink* xsink, bool& created);

    //! creates the member of \a key, which the hash does not have, for the assignment of \a value, which the caller
    //! has handed over; see findCreateMemberFor()
    DLLLOCAL __attribute__((noinline)) HashMember* createMemberKnownAbsentFor(const char* key, QoreValue value,
        ExceptionSink* xsink);

    //! assigns \a value to the member \a key of a hash \a hash that no other code can see (a new one, or one that the
    //! caller holds the only reference to) as it is stored where a runtime API took it from:
    //! an object is stored as it is, without the member's type check, deleted or not (a deleted object is no value
    //! for a class type: see QoreTypeInfo::isDeadValue()), any other value is assigned as QoreHashNode::setKeyValue()
    //! assigns it
    /** for the objects that an operation was submitted with or that a queue held before they were deleted
        (qore#7779): the caller guarantees that the object is of the member's type, as it was when it was taken; it is
        not checked, as another thread can delete it between a check and the assignment.  The reference to \a value
        is taken over

        @return 0 if the value was stored, -1 if an exception was raised
    */
    DLLLOCAL static int setKeyValueAsStored(QoreHashNode& hash, const char* key, QoreValue value,
        ExceptionSink* xsink);

    //! releases a value whose member could not be created (qore#7763)
    DLLLOCAL static void discardUnstoredValue(QoreValue value, ExceptionSink* xsink) __attribute__((noinline, cold));

    DLLLOCAL void setKeyValue(const char* key, QoreValue val, SafeDerefHelper& sdh, ExceptionSink* xsink) {
        bool created;
        HashMember* om = findCreateMemberFor(key, val, xsink, created);
        hash_assignment_priv ha(*this, om, created);
        // in case of assigning keys to an initialized hashdecl, the key may already have a value
        ha.assign(val, sdh, xsink);
    }

    DLLLOCAL void setKeyValue(const std::string& key, QoreValue val, SafeDerefHelper& sdh, ExceptionSink* xsink) {
        setKeyValue(key.c_str(), val, sdh, xsink);
    }

    DLLLOCAL void setKeyValue(const char* key, QoreValue val, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) {
        bool created;
        HashMember* om = findCreateMemberFor(key, val, xsink, created);
        hash_assignment_priv ha(*this, om, created);
        ha.assign(val, sdh, xsink, policy);
    }

    DLLLOCAL void setKeyValueIntern(const char* key, QoreValue v) {
        bool created;
        HashMember* om = findCreateMemberFor(key, v, nullptr, created);
        hash_assignment_priv ha(*this, om, created);
        // in case of assigning keys to an initialized hashdecl, the key may already have a value
        // if the value is an object of a class that throws an exception in the destructor, then a crash will result
        ValueHolder old(ha.swap(v), nullptr);
    }

    //! Returns true if the hash has no type of its own, so that it stores its values without complex types
    DLLLOCAL bool storesPlainValues() const {
        return !hashdecl && !complexTypeInfo;
    }

    //! Stores a member of another hash or of an object in a merge with this hash, which has no type of its own
    /** The copy that is made without the complex types of the value is stored as it is.  The limits of the sandbox are
        checked before each copy of a list or a hash (see qore_check_walk_limits())

        @param key the name of the member
        @param val the value; the hash gets a reference of its own
        @param shared the copies that were made for the other members, which can share their values
        @param old the value replaced, which the caller releases
        @param xsink for an exception

        @return 0 for OK, -1 if an exception was raised for a limit
    */
    DLLLOCAL int swapMergedValue(const char* key, const QoreValue& val, class QoreSharedCopies& shared,
        QoreValue& old, ExceptionSink* xsink);

    //! Sets a member of another hash or of an object in a merge with this hash
    /** @return 0 to go on with the next member (also if the type of the hash refused the value), -1 if an exception was
        raised for a limit
    */
    DLLLOCAL int mergeMember(const char* key, const QoreValue& val, class QoreSharedCopies& shared,
        SafeDerefHelper& sdh, ExceptionSink* xsink);

    DLLLOCAL int mergeMember(const char* key, const QoreValue& val, class QoreSharedCopies& shared,
        SafeDerefHelper& sdh, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    DLLLOCAL void setKeyValue(const char* key, QoreValue val, ExceptionSink* xsink) {
        bool created;
        HashMember* om = findCreateMemberFor(key, val, xsink, created);
        hash_assignment_priv ha(*this, om, created);
        ha.assign(val, xsink);
    }

    DLLLOCAL void setKeyValueKnownAbsent(const char* key, QoreValue val, ExceptionSink* xsink) {
        // the member is created here, so a rejected assignment removes it again
        hash_assignment_priv ha(*this, createMemberKnownAbsentFor(key, val, xsink), true);
        ha.assign(val, xsink);
    }

    DLLLOCAL void setKeyValueKnownAbsentIntern(const char* key, QoreValue val) {
        HashMember* member = createMemberKnownAbsentFor(key, val, nullptr);
        bool scan = qore_store_needs_scan(val);
        member->val = val;
        if (scan) {
            incScanCount(1);
        }
    }

    //! sets a new key as setKeyValueKnownAbsentIntern() does, taking a reference of its own to \a val, which the
    //! caller keeps, once the member exists: of the values of a new hash, only those stored have a reference that
    //! the hash releases (qore#7763)
    DLLLOCAL void setKeyValueKnownAbsentInternBorrowed(const char* key, const QoreValue& val) {
        HashMember* member = createMemberKnownAbsent(key);
        QoreValue v = val.needsRef() ? val.refSelf() : val;
        bool scan = qore_store_needs_scan(v);
        member->val = v;
        if (scan) {
            incScanCount(1);
        }
    }

    DLLLOCAL void setKeyValue(const std::string& key, QoreValue val, ExceptionSink* xsink) {
        setKeyValue(key.c_str(), val, xsink);
    }

    DLLLOCAL void setKeyValue(const char* key, QoreValue val, qore_object_private* o, ExceptionSink* xsink) {
        bool created;
        HashMember* om = findCreateMemberFor(key, val, xsink, created);
        hash_assignment_priv ha(*this, om, created);
        ha.o = o;
        ha.assign(val, xsink);
    }

    //! Frees all members; the hash itself stays valid (see clear())
    /** Only for a hash that no code can reach any more, or whose values' release runs no code (see clear()).  The
        member list and the key map are emptied before the members are deleted, in one pass that reads no member, so
        that the hash never links a deleted member.  In debug builds \c releasing is set meanwhile, so that an access
        to the members fails (qore#7569)
    */
    // always inline, as before qore#7265, in the release of a hash and of an object's members
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((always_inline))
#endif
    DLLLOCAL void freeMembers(ExceptionSink* xsink, bool reverse = false) {
#ifdef DEBUG
        // restores the flag when the members are freed: it stays set in the release of the hash, until
        // finishFreeMembers()
        struct ReleasingHelper {
            qore_hash_private& h;
            bool old;

            ReleasingHelper(qore_hash_private& h) : h(h), old(h.releasing) {
                h.releasing = true;
            }

            ~ReleasingHelper() {
                h.releasing = old;
            }
        } releasing_helper(*this);
        dbgReleaseStep();
#endif
        HashMember* first = reverse ? member_list.back() : member_list.front();
        member_list.reset();
        hm.clear();
        if (reverse) {
            for (HashMember* m = first; m;) {
                HashMember* p = m->prev;
                m->val.discard(xsink);
                delete m;
                m = p;
            }
        } else {
            for (HashMember* m = first; m;) {
                HashMember* n = m->next;
                m->val.discard(xsink);
                delete m;
                m = n;
            }
        }

        obj_count = 0;
        sbClear();
    }

    //! Frees all members of a hash whose last reference was released, and marks it as freed
    /** A weak reference can keep the node allocated after this; \c freed then tells that it was freed.
    */
    DLLLOCAL bool derefImpl(ExceptionSink* xsink, bool reverse = false) {
        freeMembers(xsink, reverse);
        valid = false;
        freed = true;
        return true;
    }

    //! Frees the next member of a hash whose reference count has reached zero
    /** The member is removed from the member list before its value is freed.

        @return false if all members have been freed
    */
    DLLLOCAL static bool freeNextMember(QoreHashNode& h, ExceptionSink* xsink) {
        qore_hash_private* p = h.priv;
#ifdef DEBUG
        // set by QoreHashNode::derefImpl() for the whole release of the hash (qore#7569)
        assert(p->releasing);
        p->dbgReleaseStep();
#endif
        if (p->member_list.empty()) {
            return false;
        }
        HashMember* member = p->member_list.front();
        // removed from the key map too, so that the size of the hash stays that of its member list (qore#7272)
        p->hm.erase(member);
        p->member_list.unlink(member);
        qore_container_free_helper::freeEntry(member->val, xsink);
        delete member;
        return true;
    }

    //! Finishes freeing a hash after its members have been freed
    DLLLOCAL static void finishFree(QoreHashNode& h) {
        qore_hash_private* p = h.priv;
        assert(p->member_list.empty());
        p->hm.clear();
        p->obj_count = 0;
        p->sbClear();
        finishFreeMembers(h);
    }

    //! Finishes freeing a hash after its members have been freed and its member index cleared
    DLLLOCAL static void finishFreeMembers(QoreHashNode& h) {
        qore_hash_private* p = h.priv;
#ifdef DEBUG
        // the members are freed and the key map and the member list are empty: the release that
        // QoreHashNode::derefImpl() started has ended (qore#7569)
        assert(p->member_list.empty() && p->hm.empty());
        p->releasing = false;
#endif
        if (!p->weak_hold) {
            // no weak holder can take a reference to the hash (see QoreContainerWeakRefs)
            delete &h;
            return;
        }
        // its weak holders keep the node allocated, and read it as an empty hash
        p->valid = false;
        p->freed = true;
        h.weakDeref();
    }

    DLLLOCAL QoreValue swapKeyValueIfExists(const char* key, QoreValue val, qore_object_private* o, bool& exists) {
        hash_assignment_priv ha(*this, key, true, o);
        if (!ha.exists()) {
            exists = false;
            return QoreValue();
        }
        exists = true;
        return ha.swap(val);
    }

    //! Removes the key and returns its value, if the key exists; \a o is the object whose members this hash holds
    DLLLOCAL QoreValue takeKeyValueIfExists(const char* key, qore_object_private* o, bool& exists);

    DLLLOCAL QoreValue swapKeyValue(const char* key, QoreValue val, qore_object_private* o) {
        //printd(0, "qore_hash_private::swapKeyValue() this: %p key: %s val: %p (%s) deprecated API called\n", this, key, val, get_node_type(val));
        //assert(false);
        bool created;
        HashMember* om = findCreateMemberFor(key, val, nullptr, created);
        hash_assignment_priv ha(*this, om, created);
        ha.o = o;
        return ha.swap(val);
    }

    //! Empties a hash that stays in use (a thread's data)
    /** Unlike derefImpl(), the hash is not marked as freed: marking it made a hash that is used again, such as the
        thread-local data of a pooled thread, reject changes, and made its eventual release look like the release of
        a freed hash.

        Code that runs when a value is freed (a destructor) can read and change the hash (ex: thread-local data), in
        two phases (qore#7265):
        - first the values that the hash has when the clearing starts are freed in order: their destructors can read
          the values not freed yet and save values;
        - then the values saved in the first phase are freed in the same way, while nothing can be saved in the hash
          (checkClearingSave()): the clearing ends also when destructors save values again and again, as the release
          of thread_local variables does (see thread_local_vars_finalizing()).

        Each value is taken, and its member deleted (from the key map first), before the value is freed, as
        deleteKey() does, so that no member or iterator is held while code runs, and each member is visited once;
        nothing is allocated.  If no value's release can run code (freeRunsNoCode()), the members are deleted as
        when the hash is freed.

        Values saved through the C++ API (QoreProgram::getThreadData()) during the release are not refused: a module
        must not save thread-local data from code that runs when thread-local data is released.
    */
    DLLLOCAL void clear(ExceptionSink* xsink);

    //! raises \c DESTRUCTOR-ERROR and returns -1 if nothing can be saved in this hash of thread-local data now (see
    //! clear())
    DLLLOCAL int checkClearingSave(ExceptionSink* xsink) const;

    //! returns true if freeing \a v runs no code (a destructor): a value without a node, or a string, date, binary,
    //! number or null (see clear())
    DLLLOCAL static bool freeRunsNoCode(const QoreValue& v);

    //! freeMembers() for clear(), not inline, so that freeMembers() stays inline in its other callers (the release
    //! of a hash and of an object's members)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline))
#endif
    DLLLOCAL void freeMembersOutOfLine(ExceptionSink* xsink);


    //! takes the value of the first member, deletes the member and frees the value, which can run code that changes
    //! the hash (see clear())
    /** The member is deleted at once, before its value is freed, with every allocator (qore#7272).

        Before qore#7272, a member had a node of its own in the member list, which was left between the memory of one
        value and that of the next when the member was deleted; with glibc, freeing those nodes at once or in their
        order merged the memory freed into chunks that grew until glibc trimmed the heap at almost every free, so
        qore#7265 freed them at the end of the release in a scattered order (with glibc only).  A member is now its
        node in the list and in the key map, so nothing is left to free after the values.  Measured (Ir or
        instructions per value, delete_all_thread_data() of N objects (qo), of N objects whose destructors save a
        value each (qd) and of N strings and ints (qp)):
        - glibc 2.43 (canoe, callgrind, ast/jit/aot3): qd -2296/-2394/-3008, qo -1019/-1086/-1031, qp -850/-786/-859
          against the release of qore#7265; deleting the members at once measured qd -55/-189/+151 and qo
          -12/+39/-12 (ast/ir/jit) against deleting them in the scattered order of qore#7265 at the end, within the
          differences between the layouts of the heap;
        - musl (Alpine, callgrind, ast/ir/jit): qd -2167/-2195/-2420, qo -698/-748/-706, qp -598/-583/-610;
        - macOS (instructions retired, minimum of 9 runs, ast): qd -2852, qo -733, qp -761.
        Do not defer or reorder the deletes without measuring again on each allocator.
    */
    DLLLOCAL void takeFreeMemberForClear(ExceptionSink* xsink);

    //! the number of members: the members in the key map, which are those of the member list
    DLLLOCAL size_t size() const {
        assert(hm.empty() == member_list.empty());
        return hm.size();
    }

    DLLLOCAL bool empty() const {
        assert(hm.empty() == member_list.empty());
        return member_list.empty();
    }

    DLLLOCAL void incScanCount(int dt) {
        assert(!is_obj);
        assert(dt);
        assert(obj_count || dt > 0);
        //printd(5, "qore_hash_private::incScanCount() this: %p dt: %d: %d -> %d\n", this, dt, obj_count, obj_count + dt);
        obj_count += dt;
    }

    //! returns the type of the values of a typed hash; a hashdecl gives no single type to its members
    DLLLOCAL const QoreTypeInfo* getValueTypeInfo() const {
        return complexTypeInfo ? QoreTypeInfo::getComplexHashValueType(complexTypeInfo) : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        if (hashdecl)
            return hashdecl->getTypeInfo();
        if (complexTypeInfo)
            return complexTypeInfo;
        return hashTypeInfo;
    }

    DLLLOCAL const TypedHashDecl* getHashDecl() const {
        return hashdecl;
    }

    DLLLOCAL bool weakDeref() {
        if (weakRefs.ROdereference()) {
            return true;
        }
        return false;
    }

    DLLLOCAL void setHashDecl(const TypedHashDecl* hd);

    //! exchanges the types of the hash and of \a other
    DLLLOCAL void swapType(qore_hash_private& other) noexcept {
        std::swap(hashdecl, other.hashdecl);
        complexTypeInfo.swap(other.complexTypeInfo);
    }

    //! gives \a h, which weak references designate and which its only holder converts to another type, the contents and
    //! the type of \a converted, the converted copy of it, which gets the ones of \a h
    /** See qore_list_private::takeConverted()
    */
    DLLLOCAL static void takeConverted(QoreHashNode& h, QoreHashNode& converted) noexcept;

    //! Returns a new reference to a hash that a weak reference holds, or a new empty hash that cannot be changed if
    //! its last reference was released (qore#7198; see WeakHashReferenceNode::lock() and qore_list_private::lockWeak())
    DLLLOCAL static QoreHashNode* lockWeak(QoreHashNode& h) {
        // the reference is taken as QoreReferenceCounter::optRef() takes it, inline
        int count = h.references.load();
        while (count > 0) {
            if (h.references.compare_exchange_weak(count, count + 1)) {
                return !h.priv->weak_hold ? &h : lockWeakFreeing(h);
            }
        }
        return getFreedStandIn(h);
    }

    //! Releases the reference that lockWeak() took to a hash whose free has started, and returns a new empty hash
    //! (see qore_list_private::lockWeakFreeing())
    DLLLOCAL static __attribute__((noinline)) QoreHashNode* lockWeakFreeing(QoreHashNode& h) {
#ifdef DEBUG
        bool last =
#endif
        h.ROdereference();
        assert(!last);
        return getFreedStandIn(h);
    }

    //! Returns a new empty hash with the type of a hash whose last reference was released, which cannot be changed
    //! (qore#7198; see lockWeak())
    DLLLOCAL static __attribute__((noinline)) QoreHashNode* getFreedStandIn(const QoreHashNode& h) {
        QoreHashNode* rv = h.priv->getCopy();
        rv->priv->valid = false;
        return rv;
    }

    //! Returns the hash that a new expression gives (new hash<...>(h)): a new hash, which can be changed also when the
    //! hash it is made from was freed under a weak reference (qore#7199)
    /** @param h the hash made by the new expression, which the caller owns, or nullptr if an exception was raised;
        a hash that cannot be changed is the hash made from or a copy of it: it is copied if another holder shares it
    */
    DLLLOCAL static QoreHashNode* makeNewValid(QoreHashNode* h) {
        if (!h || h->priv->valid) [[likely]] {
            return h;
        }
        if (!h->is_unique()) {
            ReferenceHolder<QoreHashNode> holder(h, nullptr);
            h = h->priv->copy();
        }
        h->priv->valid = true;
        return h;
    }

    DLLLOCAL static QoreHashNode* getPlainHash(QoreHashNode* h) {
        if (!h->priv->hashdecl && !h->priv->complexTypeInfo) {
            return h;
        }
        // no exception is possible
        ReferenceHolder<QoreHashNode> holder(h, nullptr);
        // the hash converted to a plain hash is a new hash, which can be changed also when the hash was freed under
        // a weak reference (qore#7199; see copyFreedState())
        QoreHashNode* rv = h->priv->copy(true);
        rv->priv->valid = true;
        return rv;
    }

    DLLLOCAL static QoreHashNode* newHashDecl(const TypedHashDecl* hd) {
        QoreHashNode* rv = new QoreHashNode;
        rv->priv->setHashDecl(hd);
        return rv;
    }

    DLLLOCAL static qore_hash_private* get(QoreHashNode& h) {
        return h.priv;
    }

    DLLLOCAL static qore_hash_private* get(QoreHashNode* h) {
        return h ? h->priv : nullptr;
    }

    DLLLOCAL static const qore_hash_private* get(const QoreHashNode& h) {
        return h.priv;
    }

    DLLLOCAL static const qore_hash_private* get(const QoreHashNode* h) {
        return h ? h->priv : nullptr;
    }

    // returns -1 if no checks are needed or if an error is raised, 0 if OK to check
    DLLLOCAL static int parseInitHashInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            QoreParseListNode* args, QoreValue& arg, int& err);

    DLLLOCAL static int parseInitComplexHashInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            QoreParseListNode* args);

    DLLLOCAL static int parseCheckComplexHashInitialization(const QoreProgramLocation* loc,
            const QoreTypeInfo* valueTypeInfo, const QoreTypeInfo* argTypeInfo, QoreValue exp,
            const char* context_action, bool strict_check = true);

    DLLLOCAL static int parseCheckTypedAssignment(const QoreProgramLocation* loc, QoreValue arg,
            const QoreTypeInfo* vti, const char* context_action, bool strict_check = true);

    DLLLOCAL static QoreHashNode* newComplexHash(const QoreTypeInfo* typeInfo, const QoreParseListNode* args,
        ExceptionSink* xsink, LexicalSemanticPolicy policy);

    DLLLOCAL static QoreHashNode* newComplexHash(const QoreTypeInfo* typeInfo, const QoreParseListNode* args,
            ExceptionSink* xsink);

    DLLLOCAL static QoreHashNode* newComplexHashFromHash(const QoreTypeInfo* typeInfo, QoreHashNode* init,
            ExceptionSink* xsink, bool coerce_values = false);

    DLLLOCAL static QoreHashNode* newComplexHashFromHash(const QoreTypeInfo* typeInfo, QoreHashNode* init,
            ExceptionSink* xsink, bool coerce_values, LexicalSemanticPolicy policy);

    template <bool Lexical>
    DLLLOCAL static QoreHashNode* newComplexHashFromHashImpl(const QoreTypeInfo* typeInfo, QoreHashNode* init,
            ExceptionSink* xsink, bool coerce_values, LexicalSemanticPolicy policy);

    //! Returns the byte offset of \c valid in the private data (QoreValueLayout, qore#7850)
    DLLLOCAL static size_t validOffset() {
        QoreHashNode* c = new QoreHashNode;
        size_t off = reinterpret_cast<const char*>(&c->priv->valid) - reinterpret_cast<const char*>(c->priv);
        c->deref(nullptr);
        return off;
    }

    //! the offsets of the private data in the node and of weak_holders in it, for the inline weak share test of JIT and
    //! AOT code (QoreValueLayout, qore#7342)
    DLLLOCAL static void weakSharedOffsets(size_t& priv_off, size_t& holders_off) {
        QoreHashNode* c = new QoreHashNode;
        priv_off = reinterpret_cast<const char*>(&c->priv) - reinterpret_cast<const char*>(c);
        holders_off = reinterpret_cast<const char*>(&c->priv->weak_holders) - reinterpret_cast<const char*>(c->priv);
        c->deref(nullptr);
    }

    //! returns true if a share of the hash gives the new holder a copy (see weak_holders); sequentially consistent
    //! (see qore_weak_container_holders)
    DLLLOCAL static bool weakShared(const QoreHashNode& c) {
        return QoreWeakSourceWord::counted(c.priv->weak_holders);
    }

    //! raises (\a dt = 1) or releases (\a dt = -1) the count of the weak references that designate the hash
    /** The release of the last one also clears the marks of QoreWeakSourceWord in the same step, so that a mark is
        never seen without a count (qore#9615)
    */
    DLLLOCAL static void weakHolder(const QoreHashNode& c, int dt) {
        if (dt > 0) {
            QoreWeakSourceWord::add(c.priv->weak_holders);
            c.priv->weak_designations.fetch_add(1, std::memory_order_release);
        } else {
            assert(c.priv->weak_designations.load(std::memory_order_relaxed));
            c.priv->weak_designations.fetch_sub(1, std::memory_order_relaxed);
            QoreWeakSourceWord::release(c.priv->weak_holders);
        }
    }

    //! returns true if a weak reference that exists designates the hash; the caller holds a count in weak_holders
    DLLLOCAL static bool weakDesignated(const QoreHashNode& c) {
        return c.priv->weak_designations.load(std::memory_order_acquire);
    }

    //! returns the weak_holders word of the hash, for the designation of a weak assignment (QoreWeakSourceWord,
    //! qore#9615)
    DLLLOCAL static std::atomic<unsigned>& weakHoldersWord(const QoreHashNode& c) {
        return c.priv->weak_holders;
    }

    //! returns true if the hash needs a scan: it holds a value that needs one, or it is pinned (qore#7318)
    DLLLOCAL static bool needsScan(const QoreHashNode& h) {
        return h.priv->obj_count || h.priv->weak_pinned.load(std::memory_order_relaxed);
    }

    //! pins the hash (see weak_pinned)
    DLLLOCAL static void pin(const QoreHashNode& h) {
        h.priv->weak_pinned.store(true, std::memory_order_relaxed);
        // and in the word that the readers test (qore#9670)
        QoreWeakSourceWord::pin(h.priv->weak_holders);
    }

    //! returns true if the hash is pinned (see weak_pinned)
    DLLLOCAL static bool isPinned(const QoreHashNode& h) {
        return h.priv->weak_pinned.load(std::memory_order_relaxed);
    }

    //! marks the pinned hash as part of a registered graph (see weak_registered); release: a thread that sees the mark
    //! sees the registration that made it
    DLLLOCAL static void markWeakRegistered(const QoreHashNode& h) {
        assert(h.priv->weak_pinned.load(std::memory_order_relaxed));
        h.priv->weak_registered.store(true, std::memory_order_release);
    }

    //! returns true if the hash is part of a registered graph (see weak_registered)
    DLLLOCAL static bool isWeakRegistered(const QoreHashNode& h) {
        return h.priv->weak_registered.load(std::memory_order_acquire);
    }

    //! returns the count of the commits of changes made to the hash through weak references (see weak_commits)
    DLLLOCAL static uint16_t weakCommits(const QoreHashNode& h) {
        return h.priv->weak_commits.load(std::memory_order_acquire);
    }

    //! counts a commit of a change made to the hash through weak references (see weak_commits)
    DLLLOCAL static void noteWeakCommit(const QoreHashNode& h) {
        h.priv->weak_commits.fetch_add(1, std::memory_order_acq_rel);
    }

    //! gives \a h the members of \a c, a copy of \a h that a change made through a weak reference changed (the commit
    //! of LValueHelper::WeakRegisteredWrite, qore#8936), in place, as the change would have made them in \a h
    /** A member of \a h whose key \a c has takes the value of \a c and keeps its address (a stable iterator of the
        hash), a member whose key \a c lacks is removed, and the members of the keys that only \a c has are added in
        the order of \a c, after the others.  A member for which \a keep(<value in \a c>, <value in \a h>) returns
        true is left as it is: a list or hash that the change copied from the one that \a h holds under the same
        key, which the caller changes in place in turn, so \a h keeps holding it.  \a h takes references of its own
        to the other values of \a c, which keeps them (the value of the operation).  The
        values that \a h no longer holds are appended to \a released, which the caller releases with no lock held;
        \a released has room for every value of \a h.  May throw std::bad_alloc when a member is added
    */
    template <typename K>
    DLLLOCAL static void applyContents(QoreHashNode& h, const QoreHashNode& c, K&& keep,
            std::vector<QoreValue>& released) {
        qore_hash_private* a = h.priv;
        const qore_hash_private* b = c.priv;
        assert(a->hashdecl == b->hashdecl);
        assert(released.capacity() - released.size() >= a->size());
        int dt = 0;
        for (HashMember* m = a->member_list.front(); m;) {
            HashMember* next = m->next;
            if (const HashMember* cm = b->findMember(m->key.c_str(), m->key.size())) {
                const QoreValue nv = cm->val;
                if (nv.rawBits() != m->val.rawBits() && !keep(nv, m->val)) {
                    QoreValue old = m->val;
                    m->val = nv.needsRef() ? nv.refSelf() : nv;
                    dt += (needs_scan(m->val) ? 1 : 0) - (needs_scan(old) ? 1 : 0);
                    released.push_back(old);
                }
            } else {
                QoreValue old = m->val;
                m->val = QoreValue();
                if (needs_scan(old)) {
                    --dt;
                }
                a->internDeleteKey(m);
                released.push_back(old);
            }
            m = next;
        }
        if (dt) {
            a->incScanCount(dt);
            dt = 0;
        }
        for (const HashMember* cm : b->member_list) {
            if (a->findMember(cm->key.c_str(), cm->key.size())) {
                continue;
            }
            HashMember* m = a->createMemberKnownAbsent(cm->key.c_str());
            const QoreValue nv = cm->val;
            m->val = nv.needsRef() ? nv.refSelf() : nv;
            if (needs_scan(m->val)) {
                a->incScanCount(1);
            }
        }
    }

    //! counts the members of \a h that need a scan again
    /** For the original of a copy that applyContents() gives it: a member that both hold can have been pinned since the
        copy was made, which the write counted in the copy only (qore#9052)
    */
    DLLLOCAL static void recountScan(const QoreHashNode& h) {
        assert(!h.priv->is_obj);
        unsigned count = 0;
        for (const HashMember* m : h.priv->member_list) {
            if (needs_scan(m->val)) {
                ++count;
            }
        }
        h.priv->obj_count = count;
    }

    //! marks the hash as reached by a process-wide registration or a publication (see registry_reached)
    DLLLOCAL static void markRegistryReached(const QoreHashNode& h) {
        h.priv->registry_reached.store(true, std::memory_order_release);
    }

    //! returns true if the hash has the mark of markRegistryReached()
    DLLLOCAL static bool isRegistryReached(const QoreHashNode& h) {
        return h.priv->registry_reached.load(std::memory_order_acquire);
    }

    //! marks the hash as reached by a member of an object with the rule of lent objects (see lent_reached)
    DLLLOCAL static void markLentReached(const QoreHashNode& h) {
        h.priv->lent_reached.store(true, std::memory_order_release);
    }

    //! returns true if the hash has the mark of markLentReached()
    DLLLOCAL static bool isLentReached(const QoreHashNode& h) {
        return h.priv->lent_reached.load(std::memory_order_acquire);
    }

    DLLLOCAL static unsigned getScanCount(const QoreHashNode& h) {
        assert(!h.priv->is_obj);
        return h.priv->obj_count;
    }

    DLLLOCAL static void incScanCount(const QoreHashNode& h, int dt) {
        assert(!h.priv->is_obj);
        h.priv->incScanCount(dt);
    }

    //! returns the first or the last key, or nullptr if the hash is empty
    DLLLOCAL QoreStringNode* getEndKeyString(bool first) const {
        assertNotReleasing();
        QoreWeakReadGuard guard(weak_holders);
        if (member_list.empty()) {
            return nullptr;
        }
        return new QoreStringNode((first ? member_list.front() : member_list.back())->key);
    }

    //! returns the first or the last value, with a reference of its own
    DLLLOCAL QoreValue getReferencedEndValue(bool first) const {
        assertNotReleasing();
        QoreWeakReadGuard guard(weak_holders);
        if (member_list.empty()) {
            return QoreValue();
        }
        return (first ? member_list.front() : member_list.back())->val.refSelf();
    }
};

#endif
