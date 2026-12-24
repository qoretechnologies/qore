/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTeardownIteration.h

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

#ifndef _QORE_INTERN_QORETEARDOWNITERATION_H

#define _QORE_INTERN_QORETEARDOWNITERATION_H

#include <cstddef>

//! The number of entries that destructors can add to a container while its values are released (qore#9792)
/** Entries added after that are left to the final release of the container, so that a destructor that adds an entry with
    a value whose destructor does the same does not keep the teardown from ending
*/
constexpr size_t QORE_MAX_TEARDOWN_ADDITIONS = 1000;

//! Iterates a map whose values are released, which can run destructors that add entries to the map (qore#9792)
/** An entry added to a hash map can make its iterators invalid.  The iteration therefore starts again from the
    beginning when the map has changed while the caller used an entry; an entry can be given more than once, so using it
    again must have no effect.  It allocates no memory.

    An entry that the map had before the caller used the current one may not be removed meanwhile.
*/
template <class Map>
class QoreTeardownIteration {
public:
    DLLLOCAL explicit QoreTeardownIteration(Map& map) : map(map), i(map.begin()), size(map.size()),
            buckets(getBuckets(map, 0)) {
    }

    QoreTeardownIteration(const QoreTeardownIteration&) = delete;
    QoreTeardownIteration& operator=(const QoreTeardownIteration&) = delete;

    //! Moves to the next entry; returns false at the end
    DLLLOCAL bool next() {
        if (!started) {
            started = true;
        } else if (map.size() != size || getBuckets(map, 0) != buckets) {
            // each change counts at least once, so that the iteration ends
            added += map.size() > size ? map.size() - size : 1;
            size = map.size();
            buckets = getBuckets(map, 0);
            if (added > QORE_MAX_TEARDOWN_ADDITIONS) {
                return false;
            }
            i = map.begin();
        } else {
            ++i;
        }
        return i != map.end();
    }

    //! The current entry; the reference is valid until the caller runs code that can change the map
    DLLLOCAL typename Map::value_type* operator->() const {
        return &*i;
    }

private:
    Map& map;
    typename Map::iterator i;
    size_t size;
    // a hash map that has grown keeps its buckets when the entries added are removed again
    size_t buckets;
    size_t added = 0;
    bool started = false;

    //! Returns the number of buckets of a hash map
    template <class M>
    DLLLOCAL static auto getBuckets(const M& m, int) -> decltype(m.bucket_count()) {
        return m.bucket_count();
    }

    //! The iterators of other maps stay valid when entries are added
    template <class M>
    DLLLOCAL static size_t getBuckets(const M&, long) {
        return 0;
    }
};

#endif
