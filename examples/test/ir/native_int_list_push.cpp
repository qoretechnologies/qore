/* Copyright (c) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: MIT
 */
#include <qore/Qore.h>
struct QoreAOTContext;
struct QoreTypeParamInstantiation;
#include <qore/intern/JITRuntime.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <limits>

static void check() {
    ExceptionSink xsink;
    const int64 values[] = {0, 1, -1, 140737488355327LL, 140737488355328LL,
        -140737488355328LL, -140737488355329LL,
        std::numeric_limits<int64>::max(), std::numeric_limits<int64>::min()};
    for (int64 value : values) {
        ValueHolder original(QoreValue(value), &xsink);
        AbstractQoreNode* box = original->getInternalNode();
        if (box) {
            assert(box->reference_count() == 1);
        }
        {
            QoreListNode* ptr = new QoreListNode(bigIntTypeInfo);
            ReferenceHolder<QoreListNode> list(ptr, &xsink);
            uint64_t list_bits = QoreValue(ptr).rawBits();
            assert(qore_rt_list_push_int_in_place_unchecked_v2(list_bits, value, &xsink) == list_bits);
            assert(qore_rt_list_push_int_in_place_unchecked_v2(list_bits, value, &xsink) == list_bits);
            assert(!xsink && ptr->reference_count() == 1 && ptr->size() == 2);
            assert(ptr->retrieveEntry(0).getAsBigInt() == value);
            assert(ptr->retrieveEntry(1).getAsBigInt() == value);
            // a wide int gets a box of its own for each element; the source's box is not touched
            if (box) {
                assert(box->reference_count() == 1);
                assert(ptr->retrieveEntry(0).getInternalNode() != box);
                assert(ptr->retrieveEntry(0).getInternalNode() != ptr->retrieveEntry(1).getInternalNode());
            }
            // the list's values outlive the source
            original.release().discard(&xsink);
            assert(!xsink && ptr->retrieveEntry(0).getAsBigInt() == value);
        }
        assert(!xsink);
    }
}

int main() {
    qore_init(QL_MIT, "UTF-8", true, QLO_DISABLE_SIGNAL_HANDLING);
    check();
    qore_cleanup();
    std::puts("native-int-list-push: ok");
}
