/* -*- mode: c++; indent-tabs-mode: nil -*- */
// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <qore/Qore.h>
#include <qore/QoreAOT.h>
#include <qore/intern/LocalVar.h>
#include <qore/intern/QoreIR.h>
#include <qore/intern/QoreAOT.h>
#include <qore/intern/JITRuntime.h>

#include <atomic>
#include <barrier>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

//! Releases the reference of the owner of a context: a context is deleted only with its last reference
struct ContextReleaser {
    void operator()(QoreAOTContext* ctx) const {
        QoreAOTContext::release(ctx);
    }
};
typedef std::unique_ptr<QoreAOTContext, ContextReleaser> ContextPtr;

static bool check(QoreAOTContext* ctx, const char* path, int expected, bool concrete = true) {
    ExceptionSink xsink;
    QoreValue nothing;
    uint64_t bits;
    memcpy(&bits, &nothing, sizeof(bits));
    bits = concrete ? qore_rt_new_hash_decl_from_hash_by_concrete_path_cached(ctx, path, bits, 0, &xsink)
        : qore_rt_new_hash_decl_from_hash_by_path_cached(ctx, path, bits, 0, &xsink);
    QoreValue value;
    memcpy(&value, &bits, sizeof(value));
    ValueHolder result(value, &xsink);
    if (xsink || value.getType() != NT_HASH
            || value.get<QoreHashNode>()->getKeyValue("x").getAsBigInt() != expected) {
        fprintf(stderr, "hashdecl %s: expected x = %d\n", path, expected);
        xsink.handleExceptions();
        return false;
    }
    return true;
}

static bool missing(QoreAOTContext* ctx) {
    ExceptionSink xsink;
    QoreValue nothing;
    uint64_t bits;
    memcpy(&bits, &nothing, sizeof(bits));
    bits = qore_rt_new_hash_decl_from_hash_by_concrete_path_cached(ctx, "Missing", bits, 0, &xsink);
    QoreValue result;
    memcpy(&result, &bits, sizeof(result));
    bool ok = xsink && result.isNothing();
    result.discard(&xsink);
    xsink.clear();
    return ok;
}

static bool prepare(QoreProgram* pgm, int offset, ExceptionSink& xsink) {
    std::string source = "%modern\n";
    // More paths than either front cache can hold: includes collisions and fallback hits.
    for (int i = 0; i < 64; ++i) {
        source += "hashdecl H" + std::to_string(i) + " { int x = " + std::to_string(offset + i) + "; }\n";
    }
    pgm->parse(source.c_str(), "concrete-hashdecl-cache", &xsink);
    if (xsink) {
        xsink.handleExceptions();
        return false;
    }
    return true;
}

static bool programReuse() {
    char paths[64][16];
    for (int i = 0; i < 64; ++i) {
        snprintf(paths[i], sizeof(paths[i]), "H%d", i);
    }
    // A no-Program context must follow the current Program, even when that Program is destroyed and replaced.
    ContextPtr unowned_ptr(new QoreAOTContext);
    QoreAOTContext& unowned = *unowned_ptr;
    for (int run = 0; run < 12; ++run) {
        ExceptionSink xsink;
        QoreProgramHelper pgm(PO_MODERN, xsink);
        if (!prepare(*pgm, run * 100, xsink)) {
            return false;
        }
        QoreProgramContextHelper current(*pgm);
        ContextPtr owned_ptr(new QoreAOTContext);
        QoreAOTContext& owned = *owned_ptr;
        owned.pgm = *pgm;
        for (int round = 0; round < 2; ++round) {
            for (int i = 0; i < 64; ++i) {
                if (!check(&owned, paths[i], run * 100 + i)
                        || !check(&unowned, paths[i], run * 100 + i)
                        || !check(&owned, paths[i], run * 100 + i, false)) {
                    return false;
                }
            }
        }
        if (!missing(&owned)) {
            return false;
        }
    }
    return true;
}

static bool concurrent(bool shared) {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_MODERN, xsink);
    if (!prepare(*pgm, 1000, xsink)) {
        return false;
    }
    QoreProgramContextHelper current(*pgm);
    ContextPtr common_ptr(new QoreAOTContext);
    QoreAOTContext& common = *common_ptr;
    common.pgm = *pgm;
    std::atomic<bool> ok{true};
    std::barrier start(4);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            QoreForeignThreadHelper foreign;
            QoreProgramContextHelper current(*pgm);
            ContextPtr own_ptr(new QoreAOTContext);
            QoreAOTContext& own = *own_ptr;
            own.pgm = *pgm;
            auto* ctx = shared ? &common : &own;
            start.arrive_and_wait();
            for (int j = 0; j < 1000; ++j) {
                if (!check(ctx, "H0", 1000) || !check(ctx, "H1", 1001)) {
                    ok = false;
                    return;
                }
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    return ok;
}

#ifdef DEBUG
//! Resolves a type path through the AOT front cache of the full type paths (the type accepts NOTHING)
static bool checkType(QoreAOTContext* ctx, const char* path) {
    ExceptionSink xsink;
    QoreValue nothing;
    uint64_t bits;
    memcpy(&bits, &nothing, sizeof(bits));
    qore_rt_check_return_value_by_type_path_aot(ctx, path, bits, &xsink);
    if (xsink) {
        fprintf(stderr, "type path %s: unexpected exception\n", path);
        xsink.handleExceptions();
        return false;
    }
    return true;
}

//! Paths whose addresses give one set of the front caches stay in it together (qore#8150)
/** The paths are 1024 bytes apart: a front cache that was direct-mapped by the address bits from bit 4 (64 entries)
    gave them one slot, so that each evicted the other at each lookup; the cache of sets of 4 entries holds them all,
    so that no lookup after the first of each path misses
*/
static bool colliding() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_MODERN, xsink);
    if (!prepare(*pgm, 2000, xsink)) {
        return false;
    }
    QoreProgramContextHelper current(*pgm);
    ContextPtr ctx_ptr(new QoreAOTContext);
    QoreAOTContext& ctx = *ctx_ptr;
    ctx.pgm = *pgm;
    alignas(1024) static char hd_paths[4][1024];
    alignas(1024) static char type_paths[4][1024];
    for (int i = 0; i < 4; ++i) {
        snprintf(hd_paths[i], 32, "H%d", i);
        snprintf(type_paths[i], 32, "*hash<H%d>", i);
    }
    for (int i = 0; i < 4; ++i) {
        if (!check(&ctx, hd_paths[i], 2000 + i) || !checkType(&ctx, type_paths[i])) {
            return false;
        }
    }
    uint64_t before = qore_rt_dbg_front_cache_misses();
    for (int round = 0; round < 10; ++round) {
        for (int i = 0; i < 4; ++i) {
            if (!check(&ctx, hd_paths[i], 2000 + i) || !checkType(&ctx, type_paths[i])) {
                return false;
            }
        }
    }
    uint64_t misses = qore_rt_dbg_front_cache_misses() - before;
    if (misses) {
        fprintf(stderr, "colliding paths: %llu front cache misses in 80 lookups after the first\n",
            static_cast<unsigned long long>(misses));
        return false;
    }
    return true;
}
#endif

int main() {
    qore_init(QL_MIT, "UTF-8", true, QLO_DISABLE_SIGNAL_HANDLING);
    bool ok = programReuse() && concurrent(false) && concurrent(true);
#ifdef DEBUG
    ok = ok && colliding();
#endif
    qore_cleanup();
    if (ok) {
        puts("PASS: concrete hashdecl cache, Program reuse, collisions, errors and concurrent contexts");
    }
    return ok ? 0 : 1;
}
