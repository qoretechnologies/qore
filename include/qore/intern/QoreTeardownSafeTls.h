/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTeardownSafeTls.h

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

#ifndef _QORE_INTERN_QORETEARDOWNSAFETLS_H
#define _QORE_INTERN_QORETEARDOWNSAFETLS_H

#include "qore/common.h"

#include <new>

//! A thread-local object that code run while the static objects of the process are destroyed can still use (qore#8448)
/** exit() destroys the thread-local objects of the thread that calls it before the objects with static storage
    duration, and the destruction of those can run Qore code on that thread (a module holds a Program in a static
    object: the destructors of the Program's objects run, call functions, parse and lower code); a thread_local object
    with a destructor would be used after its destruction then.

    This class holds the object of each thread through a thread-local pointer, which has no destructor: the object is
    created when the thread first uses it and deleted when the thread-local objects of the thread are destroyed (when
    the thread ends, or when it calls exit()), and code that uses it after that gets a new object, which is not
    deleted: on the thread that called exit(), it stays reachable through the pointer until the process ends (on a
    thread that ends, such an object, created by a later destructor of the thread's objects, is lost).  Code that
    keeps a reference to the object
    must therefore not keep it across the end of its thread, which no code that runs on the thread can observe.

    Each object is a distinct instantiation: give each one a tag type of its own, declared in an unnamed namespace or
    in a function, so that the instantiation has internal linkage (its thread-local variables are then accessed as the
    thread-local variables of the source file are):
    @code{.cpp}
namespace {
struct catch_stack_tag {};
using catch_stack_tls = QoreTeardownSafeTls<std::vector<CatchEntry>, catch_stack_tag>;
}

std::vector<CatchEntry>& catch_stack = catch_stack_tls::get();
    @endcode

    @tparam T the type of the object, which is default-constructed
    @tparam Tag a type that makes the instantiation, and so the object, distinct
*/
template <typename T, typename Tag>
class QoreTeardownSafeTls {
public:
    //! Returns the object of the current thread, which is created when the thread first uses it
    /** @throw std::bad_alloc if the object cannot be created (also any exception of T's constructor)
    */
    DLLLOCAL static T& get() {
        T* p = obj;
        if (p) [[likely]] {
            return *p;
        }
        return *create();
    }

    //! Returns the object of the current thread, which is created when the thread first uses it, or nullptr if it
    //! cannot be created
    /** For an object that the caller can do without, such as a cache: the next call tries to create it again
    */
    DLLLOCAL static T* tryGet() noexcept {
        T* p = obj;
        if (p) [[likely]] {
            return p;
        }
        try {
            return create();
        } catch (...) {
            return nullptr;
        }
    }

    //! Returns the object of the current thread if it exists, otherwise nullptr; never creates it
    DLLLOCAL static T* getIfExists() noexcept {
        return obj;
    }

private:
    //! the object of the thread; no destructor, so that it can be used at any time while the thread runs
    static inline constinit thread_local T* obj = nullptr;
    //! true once the thread-local objects of the thread were destroyed: an object created then is not deleted (see the class)
    static inline constinit thread_local bool ended = false;

    //! deletes the object of the thread when the thread-local objects of the thread are destroyed
    struct Reaper {
        DLLLOCAL ~Reaper() {
            ended = true;
            T* p = obj;
            // cleared first: code that T's destructor runs and that uses the object gets a new one
            obj = nullptr;
            delete p;
        }
    };

    //! creates the object of the thread
    /** @throw std::bad_alloc if the object cannot be allocated (also any exception of T's constructor); the thread
        then has no object

        Not inlined: get() and tryGet() stay a load and a test of the pointer.
    */
    DLLLOCAL __attribute__((noinline, cold)) static T* create() {
        T* p = new T();
        obj = p;
        if (!ended) {
            // the first use of the reaper registers its destructor for the thread
            static thread_local Reaper reaper;
            (void)reaper;
        }
        return p;
    }
};

#endif
