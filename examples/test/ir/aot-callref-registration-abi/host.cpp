/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    host.cpp

    Copyright (C) 2026 Qore Technologies, s.r.o.

    A C++ host for AOTCallRefRegistrationAbi.qtest: it calls the functions with which the constructor and destructor
    functions of an AOT image register and unregister the image's table of call-reference entries (qore#5578), as an
    image built by a qcc of each format would, and reports that each call returned.

    usage: host <scenario>

    scenarios:
    - v1-register-bounds, v1-unregister-bounds: a table of 40-byte records (format v54: no captured values) given to
      qore_aot_register_callref_entries_v1() / qore_aot_unregister_callref_entries_v1(); the table ends where an
      inaccessible page starts, so a runtime that reads the records with another stride faults
    - v1-register-captures: a table of 40-byte records whose first record has a nonzero byte at the offset where a
      48-byte record has its number of captured values, followed by a record whose standard entry is the address 16:
      a runtime that reads the records as 48-byte records takes that address as the array of the captured variables'
      names and faults reading it
    - v2: a table of 48-byte records (format v55: with captured values) given to
      qore_aot_register_callref_entries_v2() and qore_aot_unregister_callref_entries_v2(); the table ends where an
      inaccessible page starts

    The functions are looked up with dlsym(), so that the host runs with a library that lacks one ("<name>: missing").
    Each step prints a line; the host exits with 0 if every step ran.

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

#include <qore/Qore.h>

#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <new>

namespace {
//! the number of parameter kinds in a record (QORE_AOT_CALLREF_MAX_PARAMS in both formats)
constexpr unsigned MaxParams = 15;
//! the kind of a native int parameter or return value (BatchCalleeParamKind::NativeInt)
constexpr uint8_t KindInt = 1;
//! the kind of a native float (BatchCalleeParamKind::NativeFloat)
constexpr uint8_t KindFloat = 2;
//! the kind of a native bool (BatchCalleeParamKind::NativeBool)
constexpr uint8_t KindBool = 3;

//! a record of format v54 (qcc of qore#5578 A1b): 40 bytes
struct EntryV54 {
    const void* fn;
    const void* cref_fn;
    uint32_t sig_code;
    uint8_t nparams;
    uint8_t kinds[MaxParams];
};
static_assert(sizeof(EntryV54) == 40, "a v54 record has 40 bytes");

//! a record of format v55 (qcc of qore#5578 A2): 48 bytes
struct EntryV55 {
    const void* fn;
    const void* cref_fn;
    uint32_t sig_code;
    uint8_t nparams;
    uint8_t kinds[MaxParams];
    uint8_t ncaptures;
    const char* const* capture_names;
};
static_assert(sizeof(EntryV55) == 48, "a v55 record has 48 bytes");
// the byte of a v54 record that a v55 record reads as its number of captured values, and the next v54 record's
// standard entry, which a v55 record reads as its array of names
static_assert(offsetof(EntryV55, ncaptures) == 36, "the number of captured values is at offset 36");
static_assert(offsetof(EntryV55, capture_names) == sizeof(EntryV54), "the names are where the next v54 record starts");

using table_fn_t = void (*)(const void* entries, int32_t num_entries);

//! the addresses that stand for the standard native entries and the adapters of the records
/** No variant has one of these as its native entry, so a registered record is never used for a call.
*/
char fake_code[64];

//! returns the signature code of the return kind and the kinds of the slots (qore_aot_callref_sig_code())
uint32_t sig_code(uint8_t ret_kind, const uint8_t* kinds, unsigned nslots) {
    uint32_t code = ret_kind & 3;
    for (unsigned i = 0; i < nslots; ++i) {
        code |= static_cast<uint32_t>(kinds[i] & 3) << (2 + 2 * i);
    }
    return code;
}

//! fills a well-formed v54 record of a function with one int parameter returning an int
void fill_v54(EntryV54& e, unsigned index) {
    memset(&e, 0, sizeof e);
    e.fn = &fake_code[2 * index];
    e.cref_fn = &fake_code[2 * index + 1];
    e.nparams = 1;
    e.kinds[0] = KindInt;
    e.sig_code = sig_code(KindInt, e.kinds, 1);
}

//! memory whose last bytes are followed by an inaccessible page; unmapped when destroyed
class GuardedMemory {
public:
    //! maps one page that can be read and written, followed by one that cannot be accessed
    GuardedMemory() {
        page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        void* p = mmap(nullptr, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED) {
            throw std::bad_alloc();
        }
        base = static_cast<char*>(p);
        if (mprotect(base + page, page, PROT_NONE)) {
            munmap(base, page * 2);
            throw std::bad_alloc();
        }
    }

    ~GuardedMemory() {
        munmap(base, page * 2);
    }

    GuardedMemory(const GuardedMemory&) = delete;
    GuardedMemory& operator=(const GuardedMemory&) = delete;

    //! returns zeroed memory of \a size bytes that ends where the inaccessible page starts
    void* tail(size_t size) {
        assert(size <= page);
        char* p = base + page - size;
        memset(p, 0, size);
        return p;
    }

private:
    size_t page = 0;
    char* base = nullptr;
};

//! returns the runtime function, or nullptr after printing that it is missing
table_fn_t find(const char* name) {
    table_fn_t f = reinterpret_cast<table_fn_t>(dlsym(RTLD_DEFAULT, name));
    if (!f) {
        printf("%s: missing\n", name);
    }
    return f;
}

//! a v54 table of 6 records that ends at an inaccessible page: read with a 48-byte stride, the sixth record starts
//! there
constexpr int32_t BoundsCount = 6;

//! a record that is well formed in both layouts: a v55 record of a function, whose first 40 bytes are a v54 record
/** It is registered through each function that the library has before an unregistration, so that the registry is
    not empty: a lookup in an empty registry need not read the record's standard entry.
*/
EntryV55 resident;

int v1_bounds(const char* name, const char* step, bool unregister) {
    table_fn_t f = find(name);
    if (!f) {
        return 1;
    }
    table_fn_t reg_v2 = nullptr;
    if (unregister) {
        memset(&resident, 0, sizeof resident);
        resident.fn = &fake_code[40];
        resident.cref_fn = &fake_code[41];
        resident.nparams = 1;
        resident.kinds[0] = KindInt;
        resident.sig_code = sig_code(KindInt, resident.kinds, 1);
        table_fn_t reg_v1 = find("qore_aot_register_callref_entries_v1");
        if (!reg_v1) {
            return 1;
        }
        reg_v1(&resident, 1);
        reg_v2 = reinterpret_cast<table_fn_t>(dlsym(RTLD_DEFAULT, "qore_aot_register_callref_entries_v2"));
        if (reg_v2) {
            reg_v2(&resident, 1);
        }
    }
    GuardedMemory mem;
    EntryV54* entries = static_cast<EntryV54*>(mem.tail(sizeof(EntryV54) * BoundsCount));
    for (int32_t i = 0; i < BoundsCount; ++i) {
        fill_v54(entries[i], static_cast<unsigned>(i));
    }
    f(entries, BoundsCount);
    printf("%s: returned\n", step);
    if (reg_v2) {
        table_fn_t unreg_v2 = find("qore_aot_unregister_callref_entries_v2");
        if (!unreg_v2) {
            return 1;
        }
        unreg_v2(&resident, 1);
    }
    return 0;
}

int v1_register_captures() {
    table_fn_t f = find("qore_aot_register_callref_entries_v1");
    if (!f) {
        return 1;
    }
    // zeroed beyond the two records that are given, so that a 48-byte stride reads nothing else that is not zero
    EntryV54 entries[4];
    memset(entries, 0, sizeof entries);
    fill_v54(entries[0], 0);
    fill_v54(entries[1], 1);
    // the byte after the kinds, which a v54 record does not use; a v55 record reads it as its number of captured
    // values, and takes the next record's standard entry as the array of their names
    reinterpret_cast<unsigned char*>(&entries[0])[offsetof(EntryV55, ncaptures)] = 1;
    entries[1].fn = reinterpret_cast<const void*>(static_cast<uintptr_t>(16));
    f(entries, 2);
    printf("v1-register-captures: returned\n");
    return 0;
}

int v2() {
    table_fn_t reg = find("qore_aot_register_callref_entries_v2");
    table_fn_t unreg = find("qore_aot_unregister_callref_entries_v2");
    if (!reg || !unreg) {
        return 1;
    }
    static const char* const names[] = {"a", "b"};
    constexpr int32_t count = 3;
    GuardedMemory mem;
    EntryV55* entries = static_cast<EntryV55*>(mem.tail(sizeof(EntryV55) * count));
    for (int32_t i = 0; i < count; ++i) {
        EntryV55& e = entries[i];
        e.fn = &fake_code[2 * i];
        e.cref_fn = &fake_code[2 * i + 1];
        e.nparams = 1;
        e.kinds[0] = KindInt;
        if (i == 1) {
            // a closure with two captured values, a float and a bool
            e.ncaptures = 2;
            e.kinds[1] = KindFloat;
            e.kinds[2] = KindBool;
            e.capture_names = names;
        }
        e.sig_code = sig_code(KindInt, e.kinds, e.nparams + e.ncaptures);
    }
    reg(entries, count);
    printf("v2-register: returned\n");
    unreg(entries, count);
    printf("v2-unregister: returned\n");
    return 0;
}

int run(const char* scenario) {
    if (!strcmp(scenario, "v1-register-bounds")) {
        return v1_bounds("qore_aot_register_callref_entries_v1", "v1-register-bounds", false);
    }
    if (!strcmp(scenario, "v1-unregister-bounds")) {
        return v1_bounds("qore_aot_unregister_callref_entries_v1", "v1-unregister-bounds", true);
    }
    if (!strcmp(scenario, "v1-register-captures")) {
        return v1_register_captures();
    }
    if (!strcmp(scenario, "v2")) {
        return v2();
    }
    fprintf(stderr, "unknown scenario '%s'\n", scenario);
    return 2;
}
}

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    qore_init(QL_GPL, "UTF-8", true);
    int rc;
    try {
        rc = run(argv[1]);
    } catch (const std::exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        rc = 3;
    }
    qore_cleanup();
    return rc;
}
