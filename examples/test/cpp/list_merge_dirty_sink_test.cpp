/*
    list_merge_dirty_sink_test.cpp

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Tests that QoreListNode::merge() classifies the current element conversion's failure
    independently of any earlier exception already pending on the caller's ExceptionSink
    (qore#9567):
    - prior OTHER-ERROR + allocation failure during stripping/conversion rolls back the list
      and preserves the exception chain (OTHER-ERROR -> MEMORY-ALLOCATION-ERROR)
    - prior MEMORY-ALLOCATION-ERROR + ordinary type rejection keeps the #6009 converted prefix
      and preserves the exception chain (MEMORY-ALLOCATION-ERROR -> RUNTIME-TYPE-ERROR)
*/

#include <qore/Qore.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

static thread_local int oom_target = 0;
static thread_local int oom_count = 0;

void* operator new(size_t n) {
    if (oom_target) {
        if (++oom_count == oom_target) {
            oom_target = 0;
            throw std::bad_alloc();
        }
    }
    if (void* p = std::malloc(n)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, size_t) noexcept {
    std::free(p);
}

static int failures = 0;

static void check(bool cond, const char* msg) {
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        ++failures;
    }
}

static bool chainMatches(ExceptionSink& xs, const char* first_err, const char* second_err) {
    ExceptionSink tmp;
    ReferenceHolder<QoreHashNode> info(xs.getExceptionInfo(), &tmp);
    if (!info) {
        return false;
    }
    QoreValue e1 = info->getKeyValue("err");
    if (e1.getType() != NT_STRING || strcmp(e1.get<const QoreStringNode>()->c_str(), first_err) != 0) {
        return false;
    }
    QoreValue next_v = info->getKeyValue("next");
    if (!second_err) {
        return next_v.isNothing();
    }
    if (next_v.getType() != NT_HASH) {
        return false;
    }
    const QoreHashNode* next_h = next_v.get<const QoreHashNode>();
    QoreValue e2 = next_h->getKeyValue("err");
    return e2.getType() == NT_STRING
        && strcmp(e2.get<const QoreStringNode>()->c_str(), second_err) == 0
        && next_h->getKeyValue("next").isNothing();
}

static void testAllocFailureWithDirtySink(bool dirty) {
    ExceptionSink ctrl;
    QoreProgramHelper pgm(PO_ENABLE_DEBUG, ctrl);
    pgm->parse("sub arm() { dbg_fail_allocation(1, 65536); } sub reset_hook() { dbg_fail_allocation(0); }",
        "probe", &ctrl);
    check(!ctrl, "parse debug helper");
    if (ctrl) {
        ctrl.clear();
        return;
    }

    ExceptionSink xs;
    ReferenceHolder<QoreListNode> dst(new QoreListNode(), &xs);
    ReferenceHolder<QoreListNode> src(new QoreListNode(autoTypeInfo), &xs);
    dst->push(QoreValue(int64(3)), &xs);
    src->push(QoreValue(int64(17)), &xs);
    QoreListNode* big = new QoreListNode(bigIntTypeInfo);
    for (int i = 0; i < 10001; ++i) {
        big->push(QoreValue(int64(i)), &xs);
    }
    src->push(big, &xs);
    check(!xs, "setup alloc probe");

    if (dirty) {
        xs.raiseException("OTHER-ERROR", "previous");
    }
    pgm->callFunction("arm", nullptr, &ctrl).discard(&ctrl);
    int rc = dst->merge(*src, &xs);
    pgm->callFunction("reset_hook", nullptr, &ctrl).discard(&ctrl);
    check(!ctrl, "debug hook control");

    check(rc == -1, dirty ? "dirty OTHER-ERROR + alloc: rc == -1" : "clean + alloc: rc == -1");
    check(dst->size() == 1, dirty ? "dirty OTHER-ERROR + alloc: rolled back to size 1" : "clean + alloc: rolled back to size 1");
    check(dst->retrieveEntry(0).getAsBigInt() == 3, "alloc rollback preserves dst[0]");
    if (dirty) {
        check(chainMatches(xs, "OTHER-ERROR", "MEMORY-ALLOCATION-ERROR"),
            "dirty OTHER-ERROR + alloc: preserves OTHER-ERROR -> MEMORY-ALLOCATION-ERROR chain");
    } else {
        check(chainMatches(xs, "MEMORY-ALLOCATION-ERROR", nullptr),
            "clean + alloc: raises MEMORY-ALLOCATION-ERROR");
    }
    xs.clear();
}

static void testTypeRejectionWithDirtySink(const char* prior_err) {
    ExceptionSink xs;
    ReferenceHolder<QoreListNode> dst(new QoreListNode(bigIntTypeInfo), &xs);
    ReferenceHolder<QoreListNode> src(new QoreListNode(autoTypeInfo), &xs);
    dst->push(QoreValue(int64(3)), &xs);
    src->push(QoreValue(int64(17)), &xs);
    src->push(new QoreStringNode("not-an-int"), &xs);
    check(!xs, "setup type-rejection probe");

    if (prior_err) {
        xs.raiseException(prior_err, "previous error");
    }
    int rc = dst->merge(*src, &xs);

    check(rc == -1, "type rejection: rc == -1");
    check(dst->size() == 2, prior_err ? "dirty + type rejection: keeps #6009 prefix size 2" : "clean + type rejection: keeps #6009 prefix size 2");
    check(dst->retrieveEntry(0).getAsBigInt() == 3, "type rejection preserves dst[0]");
    check(dst->retrieveEntry(1).getAsBigInt() == 17, "type rejection keeps converted prefix dst[1]");
    if (prior_err) {
        check(chainMatches(xs, prior_err, "RUNTIME-TYPE-ERROR"),
            "dirty + type rejection: preserves prior -> RUNTIME-TYPE-ERROR chain");
    } else {
        check(chainMatches(xs, "RUNTIME-TYPE-ERROR", nullptr),
            "clean + type rejection: raises RUNTIME-TYPE-ERROR");
    }
    xs.clear();
}

// Verify that injecting std::bad_alloc on any heap allocation during merge() with a dirty sink
// (including ScopedTypeCheckSink construction) either rolls back completely to size 1 or completes
// cleanly to size 3, never leaving a partial prefix (size 2) (qore#9567 fu1)
static void testSinkAllocOom() {
    for (int fail = 1; fail <= 5; ++fail) {
        ExceptionSink xs;
        ReferenceHolder<QoreListNode> dst(new QoreListNode(), &xs);
        ReferenceHolder<QoreListNode> src(new QoreListNode(autoTypeInfo), &xs);
        dst->push(QoreValue(int64(3)), &xs);
        src->push(QoreValue(int64(17)), &xs);
        src->push(QoreValue(int64(19)), &xs);
        xs.raiseException("OTHER-ERROR", "previous");

        int rc = -77;
        oom_count = 0;
        oom_target = fail;
        try {
            rc = dst->merge(*src, &xs);
        } catch (const std::bad_alloc&) {
            rc = -99;
        }
        oom_target = 0;

        if (rc == 0) {
            check(dst->size() == 3, "sink-oom: success has size 3");
            check(chainMatches(xs, "OTHER-ERROR", nullptr), "sink-oom: success preserves OTHER-ERROR");
        } else {
            check(rc == -1, "sink-oom: failure returns -1 (no escaping std::bad_alloc)");
            check(dst->size() == 1, "sink-oom: failure rolls back to size 1 (no partial merge)");
            check(dst->retrieveEntry(0).getAsBigInt() == 3, "sink-oom: dst[0] preserved");
            check(chainMatches(xs, "OTHER-ERROR", "MEMORY-ALLOCATION-ERROR"),
                "sink-oom: preserves OTHER-ERROR -> MEMORY-ALLOCATION-ERROR chain");
        }
        xs.clear();
    }
}

int main() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    testAllocFailureWithDirtySink(false);
    testAllocFailureWithDirtySink(true);
    testTypeRejectionWithDirtySink(nullptr);
    testTypeRejectionWithDirtySink("OTHER-ERROR");
    testTypeRejectionWithDirtySink("MEMORY-ALLOCATION-ERROR");
    testSinkAllocOom();
    qore_cleanup();
    if (failures) {
        fprintf(stderr, "FAILED %d checks\n", failures);
        return 1;
    }
    printf("PASS list_merge_dirty_sink_test\n");
    return 0;
}
