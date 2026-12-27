/* -*- indent-tabs-mode: nil -*- */
/*
    WeakReferenceNode.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"

#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/QoreHashNodeIntern.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"

std::atomic<qore_dbg_weak_hash_read_hook_t> qore_dbg_weak_hash_read_hook{nullptr};
#endif

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> WeakHashReferenceNode_nstr_storage("weak hash reference");
QoreString& WeakHashReferenceNode::nstr = WeakHashReferenceNode_nstr_storage.value;

QoreHashNode* WeakHashReferenceNode::lock() const {
#ifdef DEBUG
    QoreHashNode* rv = qore_hash_private::lockWeak(*h);
    // see dbg_hold_weak_hash_read()
    if (qore_dbg_weak_hash_read_hook_t hook = qore_dbg_weak_hash_read_hook.load()) [[unlikely]] {
        hook("hash");
    }
    return rv;
#else
    return qore_hash_private::lockWeak(*h);
#endif
}

bool WeakHashReferenceNode::getAsBoolImpl() const {
    // a destructor run by the release of the last reference raises its exceptions here
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> holder(lock(), &xsink);
    return holder->getAsBoolImpl();
}

int WeakHashReferenceNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> holder(lock(), xsink);
    return holder->getAsString(str, foff, xsink);
}

QoreString* WeakHashReferenceNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> holder(lock(), xsink);
    // a string that is not new (del false) is a static one, not part of the target
    return holder->getAsString(del, foff, xsink);
}

bool WeakHashReferenceNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> holder(lock(), xsink);
    return holder->is_equal_soft(v, xsink);
}

bool WeakHashReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> holder(lock(), xsink);
    return holder->is_equal_hard(v, xsink);
}
