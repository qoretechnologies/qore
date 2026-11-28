/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreContainerFreed.h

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

#ifndef _QORE_INTERN_QORE_CONTAINER_FREED_H
#define _QORE_INTERN_QORE_CONTAINER_FREED_H

#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashNodeIntern.h"

// documented in QoreTypeInfo.h; defined here, where the private data of lists and hashes is known, so that the fast
// path of parameters (QoreTypeInfo::acceptsRuntimeValueWithoutFilter()) checks the state of a container inline
inline bool qore_container_is_freed(const AbstractQoreNode* p, qore_type_t t) {
    assert(p && (t == NT_LIST || t == NT_HASH) && p->getType() == t);
    return t == NT_LIST
        ? !qore_list_private::get(*static_cast<const QoreListNode*>(p))->valid
        : !qore_hash_private::get(*static_cast<const QoreHashNode*>(p))->valid;
}

#endif
