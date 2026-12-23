/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreDebugLiveCount.h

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
*/

#ifndef _QORE_INTERN_QOREDEBUGLIVECOUNT_H

#define _QORE_INTERN_QOREDEBUGLIVECOUNT_H

#ifdef DEBUG
#include <atomic>
#include <cstdint>

//! The types of the declarations of a namespace whose live objects are counted in debug builds (qore#9292)
enum QoreDebugLiveType : unsigned {
    QDLT_NAMESPACE = 0,
    QDLT_CONSTANT,
    QDLT_HASHDECL,
    QDLT_HASHDECL_MEMBER,
    QDLT_ENUM,
    QDLT_FUNCTION_ENTRY,
    QDLT_FUNCTION,
    QDLT_VAR,
    QDLT_TYPEDEF,
    QDLT_CLASS,
    QDLT_COUNT,
};

//! the number of live objects of each type
/** An object that is lost can still be reachable for a leak checker (a type info that a registry holds, for example),
    so the tests of the exception safety of the copy and merge chains of a namespace compare these counts
*/
DLLLOCAL extern std::atomic<int64_t> qore_debug_live_counts[QDLT_COUNT];

//! Counts the live objects of the type that it is a member of
template <QoreDebugLiveType T>
class QoreDebugLiveCounter {
public:
    QoreDebugLiveCounter() {
        qore_debug_live_counts[T].fetch_add(1, std::memory_order_relaxed);
    }

    QoreDebugLiveCounter(const QoreDebugLiveCounter&) : QoreDebugLiveCounter() {
    }

    QoreDebugLiveCounter& operator=(const QoreDebugLiveCounter&) {
        return *this;
    }

    ~QoreDebugLiveCounter() {
        qore_debug_live_counts[T].fetch_sub(1, std::memory_order_relaxed);
    }
};

//! declares the counter of the live objects of a class, a member of the class in debug builds only
#define QORE_DEBUG_LIVE_COUNTER(T) QoreDebugLiveCounter<T> debug_live_counter
#else
#define QORE_DEBUG_LIVE_COUNTER(T) static_assert(true, "")
#endif

#endif
