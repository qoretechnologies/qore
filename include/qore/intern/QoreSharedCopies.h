/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSharedCopies.h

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

#ifndef _QORE_INTERN_QORESHAREDCOPIES_H
#define _QORE_INTERN_QORESHAREDCOPIES_H

#include <qore/Qore.h>

#include <memory>
#include <unordered_map>

//! The copies of the lists and hashes that are in a value more than once, for one conversion that copies the value
/** A container that is in the value more than once is copied once, and the copy is shared as the source is, so that the
    conversion takes a time and a memory of the size of the value.

    Most values are small, so nothing is remembered for the first containers: there is then only the count.
*/
class QoreSharedCopies {
public:
    //! nothing is remembered before this number of elements was copied
    static constexpr size_t MinElements = 100000;

    DLLLOCAL QoreSharedCopies() = default;

    DLLLOCAL ~QoreSharedCopies() {
        if (!copies) {
            return;
        }
        ExceptionSink xsink;
        for (auto& i : *copies) {
            i.second->deref(&xsink);
            const_cast<AbstractQoreNode*>(i.first)->deref(&xsink);
        }
    }

    QoreSharedCopies(const QoreSharedCopies&) = delete;
    QoreSharedCopies& operator=(const QoreSharedCopies&) = delete;

    //! returns the copy that was made of the container with a reference for the caller, or nullptr
    /** @param src the list or hash to copy
        @param size the number of its elements
    */
    DLLLOCAL AbstractQoreNode* find(const AbstractQoreNode* src, size_t size) {
        // each container counts, also an empty one
        elements += size + 1;
        if (!copies || src->is_unique()) {
            return nullptr;
        }
        auto i = copies->find(src);
        return i == copies->end() ? nullptr : i->second->refSelf();
    }

    //! remembers the finished copy of a container; the caller keeps its reference
    DLLLOCAL void add(const AbstractQoreNode* src, AbstractQoreNode* copy) {
        if (elements < MinElements || src->is_unique()) {
            return;
        }
        if (!copies) {
            copies = std::make_unique<copies_t>();
        }
        // the element is made first: a std::bad_alloc leaves no reference behind
        if (copies->emplace(src, copy).second) {
            // the source is kept too: its address cannot be used for another container before this object is gone
            src->ref();
            copy->ref();
        }
    }

private:
    using copies_t = std::unordered_map<const AbstractQoreNode*, AbstractQoreNode*>;

    size_t elements = 0;
    // made with the first copy that is remembered: most conversions need none
    std::unique_ptr<copies_t> copies;
};

#endif
