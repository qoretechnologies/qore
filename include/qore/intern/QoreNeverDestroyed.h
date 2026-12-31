/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreNeverDestroyed.h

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

#ifndef _QORE_INTERN_QORENEVERDESTROYED_H
#define _QORE_INTERN_QORENEVERDESTROYED_H

#include "qore/common.h"

#include <new>
#include <type_traits>
#include <utility>

//! the storage of an object with static storage duration that is constructed and never destroyed (qore#8450)
/** Qore code can run while the static objects of the process are destroyed (the Program that a module holds in a
    static object is deleted at exit() and runs the destructors of its objects), and it can use any object of the
    library then: an object that such code can use is never destroyed.

    The object is a member of a union whose destructor does nothing, so it is not destroyed, and it is not allocated:
    a reference bound to the member at namespace scope or in a function is a constant, so that the object is accessed
    by its address with no load, as it was before, and a pointer to it can be constant-initialized.  The constructor
    is constexpr, so that an object whose type has a constexpr constructor (std::mutex) is still constant-initialized.

    This is the storage of objects at namespace scope and of static data members, which are initialized when the library
    is loaded; an object in a function is a QoreNeverDestroyedLocal.

    @code{.cpp}
static QoreNeverDestroyed<std::mutex> name_lock_storage;
static std::mutex& name_lock = name_lock_storage.value;
    @endcode
*/
template <typename T>
union QoreNeverDestroyed {
    T value;

    template <typename... Args>
    DLLLOCAL constexpr explicit QoreNeverDestroyed(Args&&... args) : value(std::forward<Args>(args)...) {
    }

    DLLLOCAL QoreNeverDestroyed(const QoreNeverDestroyed&) = delete;
    DLLLOCAL QoreNeverDestroyed& operator=(const QoreNeverDestroyed&) = delete;

    //! does not destroy the object
    /** The compiler can register the destructor with __cxa_atexit() although it is empty: some versions of gcc do so
        even in optimized builds.  It is constexpr, as a compiler that knows that the destruction is constant can leave
        that out.  Nothing depends on it: the objects are initialized when the library is loaded.
    */
    DLLLOCAL constexpr ~QoreNeverDestroyed() {
    }
};

//! the storage of a static object in a function that is constructed at its first use and never destroyed
/** The object is constructed in an array of bytes, so that this class has no destructor and no compiler registers one
    with __cxa_atexit() at the first use.  The registration takes the lock of the C library's atexit() handlers, for
    which a child created with fork() waits forever if a thread of the parent held it (qore#9941).

    The object is constructed under the guard of the static object, as any static object in a function that is not
    constant-initialized; see "One-time initialization" in design/fork-handlers.md.

    @code{.cpp}
static QoreNeverDestroyedLocal<std::string> name("name");
return name.get();
    @endcode
*/
template <typename T>
class QoreNeverDestroyedLocal {
public:
    template <typename... Args>
    DLLLOCAL explicit QoreNeverDestroyedLocal(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<QoreNeverDestroyedLocal>,
            "a destructor would be registered with __cxa_atexit() at the first use");
        static_assert(sizeof(QoreNeverDestroyedLocal) == sizeof(T) && alignof(QoreNeverDestroyedLocal) == alignof(T));
        ::new (static_cast<void*>(storage)) T(std::forward<Args>(args)...);
    }

    DLLLOCAL QoreNeverDestroyedLocal(const QoreNeverDestroyedLocal&) = delete;
    DLLLOCAL QoreNeverDestroyedLocal& operator=(const QoreNeverDestroyedLocal&) = delete;

    //! returns the object
    DLLLOCAL T& get() noexcept {
        return *std::launder(reinterpret_cast<T*>(storage));
    }

    //! returns the object
    DLLLOCAL const T& get() const noexcept {
        return *std::launder(reinterpret_cast<const T*>(storage));
    }

private:
    alignas(T) unsigned char storage[sizeof(T)];
};

#endif
