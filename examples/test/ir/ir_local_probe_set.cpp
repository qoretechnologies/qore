/* -*- mode: c++; indent-tabs-mode: nil -*- */
// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

// qore#7924: the table of the locals of a call that its caller instantiated (QoreIRLocalProbeSet, which the IR
// interpreter probes for each local of a call) is keyed by the locals' declaration numbers, not by their addresses,
// so that where a member lies, and what a lookup costs, is the same in every heap layout.  The cases build the table
// from (pointer, key) pairs: the same keys at other addresses and in another order give the same table; dense keys
// (a function's own params and locals) and keys from a span of 3n give a perfect table (one slot read per lookup);
// sparse keys fall back to linear probing and are still found; the negative cases are the empty set, null members,
// a non-member with a member's key (a copy of a LocalVar), members with equal keys and a very large set; an
// allocation that fails while a table is built leaves the previous one intact, in the table itself and in
// QoreIRLocalProbeSet::replaceSet(), with which QoreIRFunction::setCachedPreInstantiated() replaces its set of locals
// and their table together.  The test uses only the code of the header (QoreIR.h only declares LocalVar), so its
// locals are objects with a declaration number.

#include <qore/Qore.h>
#include <qore/intern/QoreIR.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

// the allocations of the armed thread fail after a countdown (global replacements of operator new and delete, which
// the code of the header compiled into this program uses); under valgrind, which replaces operator new in the program
// too, run it with --soname-synonyms=somalloc=nouserintercepts, or no allocation fails and the test says so
static std::atomic<bool> alloc_armed{false};
static pthread_t alloc_thread;
static long alloc_countdown = 0;
static unsigned alloc_failures = 0;
//! the thread of the test, whose live blocks are counted
static pthread_t test_thread;
static std::atomic<bool> test_thread_set{false};
//! the blocks that the test thread allocated less those it freed
static long live_blocks = 0;

static bool on_test_thread() {
    return test_thread_set.load(std::memory_order_acquire) && pthread_equal(pthread_self(), test_thread);
}

static bool alloc_should_fail() {
    if (!alloc_armed.load(std::memory_order_acquire) || !pthread_equal(pthread_self(), alloc_thread)) {
        return false;
    }
    if (alloc_countdown--) {
        return false;
    }
    alloc_armed.store(false, std::memory_order_relaxed);
    ++alloc_failures;
    return true;
}

static void* alloc_new(std::size_t size) {
    if (alloc_should_fail()) {
        throw std::bad_alloc();
    }
    void* p = std::malloc(size ? size : 1);
    if (!p) {
        throw std::bad_alloc();
    }
    if (on_test_thread()) {
        ++live_blocks;
    }
    return p;
}

static void alloc_free(void* p) {
    if (p && on_test_thread()) {
        --live_blocks;
    }
    std::free(p);
}

void* operator new(std::size_t size) {
    return alloc_new(size);
}

void* operator new[](std::size_t size) {
    return alloc_new(size);
}

void operator delete(void* p) noexcept {
    alloc_free(p);
}

void operator delete[](void* p) noexcept {
    alloc_free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    alloc_free(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    alloc_free(p);
}

//! arms the allocator: the allocation after \a skip more of this thread fails
static void arm_alloc_failure(long skip) {
    alloc_thread = pthread_self();
    alloc_countdown = skip;
    alloc_armed.store(true, std::memory_order_release);
}

//! disarms the allocator; returns true if the armed allocation failed
static bool disarm_alloc_failure(unsigned failures_before) {
    alloc_armed.store(false, std::memory_order_relaxed);
    return alloc_failures != failures_before;
}

using Member = QoreIRLocalProbeSet::Member;

static unsigned failed_checks = 0;

//! reports a failed check of the current case
static void fail(const char* case_name, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    fprintf(stderr, "FAIL: %s: ", case_name);
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    va_end(args);
    ++failed_checks;
}

//! returns the smallest table size of n members: a power of 2, at least max(8, 2n)
static size_t base_size(size_t n) {
    size_t size = QoreIRLocalProbeSet::MinSize;
    while (size < n * 2) {
        size *= 2;
    }
    return size;
}

//! objects at addresses of their own: n allocations of \a size bytes, or n objects in one buffer \a stride bytes
//! apart from \a offset
class Objects {
public:
    //! n allocations of \a size bytes each
    Objects(size_t n, size_t size) {
        for (size_t i = 0; i < n; ++i) {
            allocations.emplace_back(new char[size]);
            ptrs.push_back(allocations.back().get());
        }
    }

    //! n objects in one buffer, \a stride bytes apart from \a offset
    Objects(size_t n, size_t offset, size_t stride) : buffer(new char[offset + n * stride + 1]) {
        for (size_t i = 0; i < n; ++i) {
            ptrs.push_back(buffer.get() + offset + i * stride);
        }
    }

    const void* operator[](size_t i) const {
        return ptrs[i];
    }

private:
    std::vector<std::unique_ptr<char[]>> allocations;
    std::unique_ptr<char[]> buffer;
    std::vector<const void*> ptrs;
};

//! the members (objs[i], keys[i]), in the order of \a order
static std::vector<Member> members_of(const Objects& objs, const std::vector<uint64_t>& keys,
        const std::vector<size_t>& order) {
    std::vector<Member> rv;
    for (size_t i : order) {
        rv.push_back({objs[i], keys[i]});
    }
    return rv;
}

//! what a table looks like for the keys, independently of the addresses of its members
struct TableShape {
    size_t table_size;
    bool perfect;
    unsigned mult_index;
    size_t size;
    //! the slot of each member, in the order of the keys
    std::vector<size_t> slots;
    //! the probes of each member, in the order of the keys
    std::vector<size_t> probes;
    //! the probes of a non-member with each of the non-member keys
    std::vector<size_t> miss_probes;

    bool operator==(const TableShape& other) const {
        return table_size == other.table_size && perfect == other.perfect && mult_index == other.mult_index
            && size == other.size && slots == other.slots && probes == other.probes
            && miss_probes == other.miss_probes;
    }
};

static TableShape shape_of(const QoreIRLocalProbeSet& set, const Objects& objs, const std::vector<uint64_t>& keys,
        const void* non_member, const std::vector<uint64_t>& miss_keys) {
    TableShape rv{set.tableSize(), set.isPerfect(), set.multiplierIndex(), set.size(), {}, {}, {}};
    for (size_t i = 0; i < keys.size(); ++i) {
        rv.slots.push_back(set.slotOf(objs[i], keys[i]));
        rv.probes.push_back(set.probeCount(objs[i], keys[i]));
    }
    for (uint64_t key : miss_keys) {
        rv.miss_probes.push_back(set.probeCount(non_member, key));
    }
    return rv;
}

//! checks that every member is found and that \a non_member is not found with any of \a miss_keys
static bool check_membership(const char* case_name, const QoreIRLocalProbeSet& set, const Objects& objs,
        const std::vector<uint64_t>& keys, const void* non_member, const std::vector<uint64_t>& miss_keys) {
    bool ok = true;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (!set.contains(objs[i], keys[i])) {
            fail(case_name, "member %zu (key %llu) is not found", i, (unsigned long long)keys[i]);
            ok = false;
        }
    }
    for (uint64_t key : miss_keys) {
        if (set.contains(non_member, key)) {
            fail(case_name, "a non-member with key %llu is found", (unsigned long long)key);
            ok = false;
        }
    }
    return ok;
}

//! the same keys at other addresses (separate allocations, other alignments) and in other orders give the same table
static bool check_address_independence(const char* case_name, const std::vector<uint64_t>& keys,
        bool expect_perfect) {
    size_t n = keys.size();
    std::vector<size_t> forward(n), reversed(n), interleaved;
    for (size_t i = 0; i < n; ++i) {
        forward[i] = i;
        reversed[i] = n - 1 - i;
    }
    for (size_t i = 0; i < n; i += 2) {
        interleaved.push_back(i);
    }
    for (size_t i = 1; i < n; i += 2) {
        interleaved.push_back(i);
    }
    std::vector<uint64_t> miss_keys;
    std::mt19937_64 rnd(7924);
    for (unsigned i = 0; i < 64; ++i) {
        miss_keys.push_back(rnd());
    }
    // keys next to the members' keys
    for (uint64_t key : keys) {
        miss_keys.push_back(key + 1);
    }

    // the layouts: separate allocations of two sizes, and one buffer with odd offsets and strides
    std::vector<std::unique_ptr<Objects>> layouts;
    layouts.emplace_back(new Objects(n, 24));
    layouts.emplace_back(new Objects(n, 200));
    layouts.emplace_back(new Objects(n, 1, 40));
    layouts.emplace_back(new Objects(n, 3, 4096 + 8));
    layouts.emplace_back(new Objects(n, 7, 16));
    std::vector<const std::vector<size_t>*> orders = {&forward, &reversed, &interleaved, &reversed, &interleaved};
    char non_member_obj;

    bool ok = true;
    std::unique_ptr<TableShape> first;
    for (size_t l = 0; l < layouts.size(); ++l) {
        QoreIRLocalProbeSet set;
        set.build(members_of(*layouts[l], keys, *orders[l]));
        ok = check_membership(case_name, set, *layouts[l], keys, &non_member_obj, miss_keys) && ok;
        TableShape shape = shape_of(set, *layouts[l], keys, &non_member_obj, miss_keys);
        if (shape.perfect != expect_perfect) {
            fail(case_name, "layout %zu: the table is %sperfect", l, shape.perfect ? "" : "not ");
            ok = false;
        }
        if (!first) {
            first.reset(new TableShape(shape));
            continue;
        }
        if (!(shape == *first)) {
            size_t diff = 0;
            for (size_t i = 0; i < n; ++i) {
                if (shape.slots[i] != first->slots[i] || shape.probes[i] != first->probes[i]) {
                    ++diff;
                }
            }
            fail(case_name, "layout %zu gives another table than layout 0: size %zu/%zu, multiplier %u/%u, "
                "perfect %d/%d, %zu of %zu members in other slots or with other probe counts", l, shape.table_size,
                first->table_size, shape.mult_index, first->mult_index, (int)shape.perfect, (int)first->perfect,
                diff, n);
            ok = false;
        }
    }
    return ok;
}

static bool case_address_independence_dense() {
    // a function's params and locals (dense keys) with the shared argv and self of AOT code (old keys)
    std::vector<uint64_t> keys = {3, 7};
    for (uint64_t k = 1000; k < 1016; ++k) {
        keys.push_back(k);
    }
    return check_address_independence("address independence (dense keys)", keys, true);
}

static bool case_address_independence_sparse() {
    // sparse keys, which no combination of size and multiplier places in slots of their own
    std::vector<uint64_t> keys;
    std::mt19937_64 rnd(6627);
    for (unsigned i = 0; i < 300; ++i) {
        keys.push_back(rnd());
    }
    return check_address_independence("address independence (sparse keys)", keys, false);
}

//! returns the home slot of \a key in \a set
static size_t home_slot(const QoreIRLocalProbeSet& set, uint64_t key) {
    unsigned bits = 0;
    while ((static_cast<size_t>(1) << bits) < set.tableSize()) {
        ++bits;
    }
    if (!bits) {
        return 0;
    }
    return static_cast<size_t>((key * QoreIRLocalProbeSet::Multipliers[set.multiplierIndex()]) >> (64 - bits));
}

//! returns the slot of each member (in the order given) when the members are placed by linear probing in the order
//! of their keys with the first multiplier in a table of \a size slots
static std::vector<size_t> probe_placement(const std::vector<Member>& members, size_t size) {
    unsigned bits = 0;
    while ((static_cast<size_t>(1) << bits) < size) {
        ++bits;
    }
    std::vector<size_t> order(members.size());
    for (size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&members](size_t a, size_t b) -> bool {
        if (members[a].key != members[b].key) {
            return members[a].key < members[b].key;
        }
        return std::less<const void*>()(members[a].ptr, members[b].ptr);
    });
    std::vector<bool> used(size, false);
    std::vector<size_t> rv(members.size());
    for (size_t i : order) {
        size_t slot = static_cast<size_t>((members[i].key * QoreIRLocalProbeSet::Multipliers[0]) >> (64 - bits));
        while (used[slot]) {
            slot = (slot + 1) & (size - 1);
        }
        used[slot] = true;
        rv[i] = slot;
    }
    return rv;
}

//! shuffles \a v (Fisher-Yates, so that every standard library gives the same order)
static void shuffle(std::vector<uint64_t>& v, std::mt19937_64& rnd) {
    for (size_t i = v.size(); i > 1; --i) {
        std::swap(v[i - 1], v[rnd() % i]);
    }
}

static bool case_consecutive_keys_perfect() {
    const char* case_name = "consecutive keys are perfect";
    std::mt19937_64 rnd(1);
    bool ok = true;
    char non_member_obj;
    for (size_t n = 1; n <= 1024; ++n) {
        Objects objs(n, 1, 8);
        for (uint64_t base : {(uint64_t)1, (uint64_t)1 << 20, (uint64_t)0xdeadbeef12345ull,
                (uint64_t)(rnd() >> 24)}) {
            std::vector<uint64_t> keys;
            std::vector<Member> members;
            for (size_t i = 0; i < n; ++i) {
                keys.push_back(base + i);
                members.push_back({objs[i], base + i});
            }
            QoreIRLocalProbeSet set;
            set.build(members);
            if (!set.isPerfect() || set.tableSize() > base_size(n) << QoreIRLocalProbeSet::MaxGrowthShift
                    || set.size() != n) {
                fail(case_name, "n %zu base %llu: perfect %d, size %zu, members %zu", n, (unsigned long long)base,
                    (int)set.isPerfect(), set.tableSize(), set.size());
                ok = false;
                continue;
            }
            ok = check_membership(case_name, set, objs, keys, &non_member_obj, {base - 1, base + n, base + 2 * n})
                && ok;
            for (size_t i = 0; i < n; ++i) {
                if (set.slotOf(objs[i], keys[i]) != home_slot(set, keys[i])) {
                    fail(case_name, "n %zu: a member is not in the slot of its key", n);
                    ok = false;
                    break;
                }
            }
        }
    }
    return ok;
}

static bool case_span_keys_perfect() {
    const char* case_name = "keys spanning 3n are perfect";
    std::mt19937_64 rnd(2);
    bool ok = true;
    char non_member_obj;
    for (size_t n = 1; n <= 600; ++n) {
        Objects objs(n, 3, 8);
        for (unsigned trial = 0; trial < 3; ++trial) {
            uint64_t base = rnd() >> 20;
            std::vector<uint64_t> span;
            for (size_t i = 0; i < 3 * n; ++i) {
                span.push_back(base + i);
            }
            shuffle(span, rnd);
            std::vector<uint64_t> keys(span.begin(), span.begin() + n);
            std::vector<uint64_t> misses(span.begin() + n, span.end());
            std::vector<Member> members;
            for (size_t i = 0; i < n; ++i) {
                members.push_back({objs[i], keys[i]});
            }
            QoreIRLocalProbeSet set;
            set.build(members);
            if (!set.isPerfect() || set.tableSize() > base_size(n) << QoreIRLocalProbeSet::MaxGrowthShift) {
                fail(case_name, "n %zu trial %u: perfect %d, size %zu", n, trial, (int)set.isPerfect(),
                    set.tableSize());
                ok = false;
                continue;
            }
            ok = check_membership(case_name, set, objs, keys, &non_member_obj, misses) && ok;
        }
    }
    return ok;
}

static bool case_sparse_fallback() {
    const char* case_name = "sparse keys fall back to probing";
    std::mt19937_64 rnd(3);
    bool ok = true;
    char non_member_obj;
    // the keys of this seed give no perfect table in any combination (at least 2, 8 and 54 members collide in the
    // best one); random keys of 150 would give one in about 1.7% of the draws, so a change of the draws may need
    // another seed
    for (size_t n : {150, 300, 1000}) {
        Objects objs(n, 16);
        std::vector<uint64_t> keys;
        std::vector<Member> members;
        for (size_t i = 0; i < n; ++i) {
            keys.push_back(rnd());
            members.push_back({objs[i], keys[i]});
        }
        QoreIRLocalProbeSet set;
        set.build(members);
        if (set.isPerfect() || set.tableSize() != base_size(n) || set.multiplierIndex() != 0 || set.size() != n) {
            fail(case_name, "n %zu: perfect %d, size %zu, multiplier %u, members %zu", n, (int)set.isPerfect(),
                set.tableSize(), set.multiplierIndex(), set.size());
            ok = false;
        }
        // non-members with random keys and with the members' keys
        std::vector<uint64_t> misses = keys;
        for (unsigned i = 0; i < 200; ++i) {
            misses.push_back(rnd());
        }
        ok = check_membership(case_name, set, objs, keys, &non_member_obj, misses) && ok;
        // each member is where linear probing in the order of the keys with the first multiplier puts it, and is
        // found after as many probes as it is away from its home slot
        std::vector<size_t> expected = probe_placement(members, base_size(n));
        for (size_t i = 0; i < n; ++i) {
            size_t slot = set.slotOf(objs[i], keys[i]);
            size_t home = home_slot(set, keys[i]);
            size_t probes = ((slot + set.tableSize() - home) & (set.tableSize() - 1)) + 1;
            if (slot != expected[i] || set.probeCount(objs[i], keys[i]) != probes) {
                fail(case_name, "n %zu: member %zu is in slot %zu (expected %zu) with %zu probes (expected %zu)", n,
                    i, slot, expected[i], set.probeCount(objs[i], keys[i]), probes);
                ok = false;
                break;
            }
        }
    }
    return ok;
}

static bool case_empty() {
    const char* case_name = "an empty set";
    char obj;
    bool ok = true;
    QoreIRLocalProbeSet set;
    if (set.contains(&obj, 0) || set.contains(&obj, 12345) || set.size() || set.tableSize() != 1
            || !set.isPerfect()) {
        fail(case_name, "a default-constructed set is not empty");
        ok = false;
    }
    // built from no members, from null members only, and cleared after members
    std::vector<Member> none;
    set.build(none);
    if (set.contains(&obj, 1) || set.size()) {
        fail(case_name, "a set built from no members is not empty");
        ok = false;
    }
    std::vector<Member> nulls = {{nullptr, 1}, {nullptr, 2}};
    set.build(nulls);
    if (set.contains(&obj, 1) || set.size()) {
        fail(case_name, "a set built from null members is not empty");
        ok = false;
    }
    std::vector<Member> one = {{&obj, 5}};
    set.build(one);
    if (!set.contains(&obj, 5) || set.size() != 1) {
        fail(case_name, "a set of one member does not have it");
        ok = false;
    }
    set.build(none);
    if (set.contains(&obj, 5) || set.size() || set.tableSize() != 1) {
        fail(case_name, "a set rebuilt from no members still has a member");
        ok = false;
    }
    set.build(one);
    set.clear();
    if (set.contains(&obj, 5) || set.size() || set.tableSize() != 1) {
        fail(case_name, "a cleared set still has a member");
        ok = false;
    }
    return ok;
}

static bool case_null_member_skipped() {
    const char* case_name = "a null member is skipped";
    Objects objs(3, 32);
    std::vector<Member> members = {{objs[0], 10}, {nullptr, 11}, {objs[1], 12}, {nullptr, 10}, {objs[2], 13}};
    QoreIRLocalProbeSet set;
    set.build(members);
    bool ok = true;
    if (set.size() != 3) {
        fail(case_name, "%zu members instead of 3", set.size());
        ok = false;
    }
    if (!set.contains(objs[0], 10) || !set.contains(objs[1], 12) || !set.contains(objs[2], 13)) {
        fail(case_name, "a member is not found");
        ok = false;
    }
    return ok;
}

static bool case_copy_with_member_key() {
    const char* case_name = "a non-member with a member's key";
    Objects objs(4, 48);
    std::vector<Member> members = {{objs[0], 100}, {objs[1], 101}, {objs[2], 102}};
    QoreIRLocalProbeSet set;
    set.build(members);
    bool ok = true;
    // objs[3] is a copy of each member in turn: it has the member's key
    for (uint64_t key : {100, 101, 102}) {
        if (set.contains(objs[3], key)) {
            fail(case_name, "a non-member with key %llu is found", (unsigned long long)key);
            ok = false;
        }
    }
    if (!set.contains(objs[0], 100) || !set.contains(objs[1], 101) || !set.contains(objs[2], 102)) {
        fail(case_name, "a member is not found");
        ok = false;
    }
    return ok;
}

static bool case_equal_keys() {
    const char* case_name = "members with equal keys";
    bool ok = true;
    for (size_t extra : {0, 5, 40}) {
        Objects objs(extra + 3, 16);
        // an original and two copies (one key), with other members
        std::vector<Member> members = {{objs[0], 500}, {objs[1], 500}, {objs[2], 500}};
        for (size_t i = 0; i < extra; ++i) {
            members.push_back({objs[3 + i], 501 + i});
        }
        QoreIRLocalProbeSet set;
        set.build(members);
        if (set.isPerfect() || set.size() != extra + 3) {
            fail(case_name, "extra %zu: perfect %d, members %zu", extra, (int)set.isPerfect(), set.size());
            ok = false;
        }
        for (size_t i = 0; i < members.size(); ++i) {
            if (!set.contains(members[i].ptr, members[i].key)) {
                fail(case_name, "extra %zu: member %zu is not found", extra, i);
                ok = false;
            }
        }
        char other;
        if (set.contains(&other, 500)) {
            fail(case_name, "extra %zu: a non-member with the shared key is found", extra);
            ok = false;
        }
    }
    return ok;
}

static bool case_duplicate_member() {
    const char* case_name = "a member given twice";
    Objects objs(2, 16);
    std::vector<Member> members = {{objs[0], 9}, {objs[1], 8}, {objs[0], 9}};
    QoreIRLocalProbeSet set;
    set.build(members);
    bool ok = true;
    if (set.size() != 2 || !set.isPerfect() || !set.contains(objs[0], 9) || !set.contains(objs[1], 8)) {
        fail(case_name, "members %zu, perfect %d", set.size(), (int)set.isPerfect());
        ok = false;
    }
    return ok;
}

static bool case_very_large() {
    const char* case_name = "a very large set";
    const size_t n = 100000;
    bool ok = true;
    char non_member_obj;
    Objects objs(n, 0, 8);
    std::mt19937_64 rnd(4);
    // dense keys, and sparse keys, which fall back to probing
    for (bool dense : {true, false}) {
        std::vector<uint64_t> keys;
        std::vector<Member> members;
        for (size_t i = 0; i < n; ++i) {
            keys.push_back(dense ? 77 + i : rnd());
            members.push_back({objs[i], keys[i]});
        }
        QoreIRLocalProbeSet set;
        set.build(members);
        size_t cap = base_size(n) << QoreIRLocalProbeSet::MaxGrowthShift;
        if (set.tableSize() > cap || set.size() != n || set.isPerfect() != dense
                || (!dense && set.tableSize() != base_size(n))) {
            fail(case_name, "dense %d: size %zu (cap %zu), members %zu, perfect %d", (int)dense, set.tableSize(),
                cap, set.size(), (int)set.isPerfect());
            ok = false;
        }
        std::vector<uint64_t> misses;
        for (unsigned i = 0; i < 1000; ++i) {
            misses.push_back(dense ? 77 + n + i : rnd());
        }
        misses.push_back(keys[0]);
        misses.push_back(keys[n - 1]);
        ok = check_membership(case_name, set, objs, keys, &non_member_obj, misses) && ok;
    }
    return ok;
}

static bool case_bad_alloc_build() {
    const char* case_name = "an allocation failure while a table is built";
    bool ok = true;
    Objects old_objs(10, 16);
    std::vector<uint64_t> old_keys;
    std::vector<Member> old_members;
    for (size_t i = 0; i < 10; ++i) {
        old_keys.push_back(40 + i);
        old_members.push_back({old_objs[i], old_keys[i]});
    }
    // the new set: dense keys, which grow the table, and sparse ones, which fall back to probing
    std::mt19937_64 rnd(5);
    Objects new_objs(200, 16);
    std::vector<uint64_t> new_keys;
    std::vector<Member> new_members;
    for (size_t i = 0; i < 200; ++i) {
        new_keys.push_back(i < 100 ? 5000 + i : rnd());
        new_members.push_back({new_objs[i], new_keys[i]});
    }
    char non_member_obj;
    std::vector<uint64_t> no_misses;

    QoreIRLocalProbeSet set;
    set.build(old_members);
    TableShape old_shape = shape_of(set, old_objs, old_keys, &non_member_obj, no_misses);
    unsigned failed_builds = 0;
    for (long skip = 0; ; ++skip) {
        unsigned before = alloc_failures;
        bool threw = false;
        arm_alloc_failure(skip);
        try {
            set.build(new_members);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        bool fired = disarm_alloc_failure(before);
        if (threw != fired) {
            fail(case_name, "skip %ld: the build threw %d, the allocation failed %d", skip, (int)threw, (int)fired);
            return false;
        }
        if (!threw) {
            break;
        }
        ++failed_builds;
        // the previous table is intact
        if (!(shape_of(set, old_objs, old_keys, &non_member_obj, no_misses) == old_shape)
                || !check_membership(case_name, set, old_objs, old_keys, &non_member_obj, {})) {
            fail(case_name, "skip %ld: the previous table was changed", skip);
            ok = false;
        }
        for (size_t i = 0; i < new_keys.size(); ++i) {
            if (set.contains(new_objs[i], new_keys[i])) {
                fail(case_name, "skip %ld: a new member is in the table after the build failed", skip);
                ok = false;
                break;
            }
        }
    }
    if (!failed_builds) {
        fail(case_name, "no allocation failed");
        ok = false;
    }
    // the build that did not fail replaced the table
    ok = check_membership(case_name, set, new_objs, new_keys, &non_member_obj, old_keys) && ok;
    for (size_t i = 0; i < old_keys.size(); ++i) {
        if (set.contains(old_objs[i], old_keys[i])) {
            fail(case_name, "an old member is in the new table");
            ok = false;
        }
    }
    return ok;
}

//! a local: only its declaration number
struct FakeLocal {
    std::string name;
    uint64_t decl_seq;
};

//! the key of a local
static uint64_t key_of(const FakeLocal* lv) {
    return lv->decl_seq;
}

using LocalSet = std::unordered_set<const FakeLocal*>;

//! the set and its table of a function (QoreIRFunction::cached_pre_instantiated and cached_pre_instantiated_probe)
struct CachedSet {
    const LocalSet* set = nullptr;
    QoreIRLocalProbeSet probe;

    ~CachedSet() {
        delete set;
    }

    //! as QoreIRFunction::setCachedPreInstantiated()
    void replace(LocalSet* n_set) {
        QoreIRLocalProbeSet::replaceSet(set, probe, n_set, key_of);
    }
};

//! a set of locals
static LocalSet* local_set(const std::vector<std::unique_ptr<FakeLocal>>& locals) {
    std::unique_ptr<LocalSet> rv(new LocalSet);
    for (const auto& lv : locals) {
        rv->insert(lv.get());
    }
    return rv.release();
}

//! the set and its table hold exactly \a locals
static bool check_cached(const char* case_name, const CachedSet& cached,
        const std::vector<std::unique_ptr<FakeLocal>>& locals, const std::vector<std::unique_ptr<FakeLocal>>& others) {
    bool ok = true;
    if (!cached.set || cached.set->size() != locals.size() || cached.probe.size() != locals.size()) {
        fail(case_name, "the set or its table does not have %zu members", locals.size());
        return false;
    }
    for (const auto& lv : locals) {
        if (!cached.set->count(lv.get()) || !cached.probe.contains(lv.get(), lv->decl_seq)) {
            fail(case_name, "local %s is not in the set or its table", lv->name.c_str());
            ok = false;
        }
    }
    for (const auto& lv : others) {
        if (cached.set->count(lv.get()) || cached.probe.contains(lv.get(), lv->decl_seq)) {
            fail(case_name, "local %s is in the set or its table", lv->name.c_str());
            ok = false;
        }
    }
    return ok;
}

static bool case_replace_set() {
    const char* case_name = "the replacement of a set of locals";
    bool ok = true;
    // dense declaration numbers, as for a function's params and locals, with an old one, as for the shared argv
    std::vector<std::unique_ptr<FakeLocal>> old_locals, new_locals;
    for (unsigned i = 0; i < 6; ++i) {
        old_locals.emplace_back(new FakeLocal{"old" + std::to_string(i), 300 + i});
    }
    new_locals.emplace_back(new FakeLocal{"argv", 2});
    for (unsigned i = 0; i < 40; ++i) {
        new_locals.emplace_back(new FakeLocal{"new" + std::to_string(i), 900 + i});
    }
    // copies of locals: other objects with the same declaration numbers
    std::vector<std::unique_ptr<FakeLocal>> copies;
    copies.emplace_back(new FakeLocal(*old_locals[0]));
    copies.emplace_back(new FakeLocal(*new_locals[1]));

    CachedSet cached;
    cached.replace(local_set(old_locals));
    ok = check_cached(case_name, cached, old_locals, new_locals) && ok;
    ok = check_cached(case_name, cached, old_locals, copies) && ok;
    const LocalSet* old_set = cached.set;

    unsigned failed_calls = 0;
    for (long skip = 0; ; ++skip) {
        // the new set is created before the allocator is armed: replaceSet() owns it and deletes it if it cannot
        // build its table
        long live_before = live_blocks;
        LocalSet* new_set = local_set(new_locals);
        unsigned before = alloc_failures;
        bool threw = false;
        arm_alloc_failure(skip);
        try {
            cached.replace(new_set);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        bool fired = disarm_alloc_failure(before);
        if (threw != fired) {
            fail(case_name, "skip %ld: the call threw %d, the allocation failed %d", skip, (int)threw, (int)fired);
            return false;
        }
        if (!threw) {
            break;
        }
        ++failed_calls;
        // the new set was deleted, and nothing that the call allocated is left
        if (live_blocks != live_before) {
            fail(case_name, "skip %ld: %ld blocks are left after the call failed", skip, live_blocks - live_before);
            ok = false;
        }
        // the previous set and its table are intact
        if (cached.set != old_set) {
            fail(case_name, "skip %ld: the set was replaced although its table could not be built", skip);
            return false;
        }
        ok = check_cached(case_name, cached, old_locals, new_locals) && ok;
    }
    if (!failed_calls) {
        fail(case_name, "no allocation failed");
        ok = false;
    }
    ok = check_cached(case_name, cached, new_locals, old_locals) && ok;
    ok = check_cached(case_name, cached, new_locals, copies) && ok;

    // no set: an empty table
    cached.replace(nullptr);
    if (cached.set || cached.probe.size() || cached.probe.contains(new_locals[0].get(), new_locals[0]->decl_seq)) {
        fail(case_name, "the set is not empty after it was removed");
        ok = false;
    }
    // a set with a null member
    std::unique_ptr<LocalSet> with_null(local_set(old_locals));
    with_null->insert(nullptr);
    cached.replace(with_null.release());
    if (cached.probe.size() != old_locals.size()) {
        fail(case_name, "the null member is in the table");
        ok = false;
    }
    for (const auto& lv : old_locals) {
        if (!cached.probe.contains(lv.get(), lv->decl_seq)) {
            fail(case_name, "a member of the set with a null member is not found");
            ok = false;
        }
    }
    return ok;
}

int main() {
    test_thread = pthread_self();
    test_thread_set.store(true, std::memory_order_release);
    unsigned cases = 0;
    unsigned failed_cases = 0;
    for (bool (*test_case)() : {case_address_independence_dense, case_address_independence_sparse,
            case_consecutive_keys_perfect, case_span_keys_perfect, case_sparse_fallback, case_empty,
            case_null_member_skipped, case_copy_with_member_key, case_equal_keys, case_duplicate_member,
            case_very_large, case_bad_alloc_build, case_replace_set}) {
        ++cases;
        if (!test_case()) {
            ++failed_cases;
        }
    }
    if (failed_cases || failed_checks) {
        printf("FAIL: %u of %u IR local probe set cases (%u checks)\n", failed_cases, cases, failed_checks);
        return 1;
    }
    printf("PASS: %u IR local probe set cases\n", cases);
    return 0;
}
