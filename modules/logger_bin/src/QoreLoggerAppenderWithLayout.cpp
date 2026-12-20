/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerAppenderWithLayout.cpp LoggerAppenderWithLayout class definition */
/*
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

#include "qore_logger.h"
#include "QC_LoggerAppenderWithLayout.h"
#include "QC_LoggerLayoutPattern.h"
#include "QC_LoggerPattern.h"

QoreLoggerAppenderWithLayout::QoreLoggerAppenderWithLayout(QoreObject* self, const QoreObject* layout,
        ExceptionSink* xsink) : QoreLoggerAppender(xsink, self) {
    setLayout(xsink, layout);
}

QoreLoggerAppenderWithLayout::QoreLoggerAppenderWithLayout(QoreObject* self, const QoreStringNode* n,
        const QoreObject* layout, ExceptionSink* xsink) : QoreLoggerAppender(xsink, self, n) {
    setLayout(xsink, layout);
}

//! Assigns a layout to the appender
void QoreLoggerAppenderWithLayout::setLayout(ExceptionSink* xsink, const QoreObject* layout) {
    // the private data of a pattern layout, for the optimized formatting
    ReferenceHolder<QoreLoggerLayoutPattern> new_llp(xsink);
    if (layout->getClass()->isEqual(*QC_LOGGERLAYOUTPATTERN)) {
        new_llp = layout->tryGetReferencedPrivateData<QoreLoggerLayoutPattern>(CID_LOGGERLAYOUTPATTERN, xsink);
        if (*xsink) {
            return;
        }
    }

    // the layout that the member held, released after the lock, so that the write releases nothing that runs code
    // (the destructor of the layout): the write then fails only if it is refused (qore#7950)
    ReferenceHolder<QoreObject> displaced(xsink);
    // the layout is marked before the lock is taken (qore#7882)
    QoreLoggerStoreMark sm(self);
    while (true) {
        if (sm.mark(QoreValue(const_cast<QoreObject*>(layout)), xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        setLayoutLocked(xsink, layout, new_llp, displaced);
        return;
    }
}

void QoreLoggerAppenderWithLayout::setLayoutLocked(ExceptionSink* xsink, const QoreObject* layout,
        ReferenceHolder<QoreLoggerLayoutPattern>& new_llp, ReferenceHolder<QoreObject>& displaced) {
    assert(!owns_refs);
    displaced = this->layout ? this->layout->objectRefSelf() : nullptr;
    // the reference to the layout is held by the layout internal member, where the garbage collector can follow it:
    // the member is written first, so that a write that is refused (the object is shared or registered, or was
    // deleted) leaves the layout as it was, with no layout that no reference keeps (qore#7882, qore#7950)
    if (self->setMemberValue("layout", QC_LOGGERAPPENDERWITHLAYOUT, layout->objectRefSelf(), xsink)) {
        return;
    }
    // the field that the visitor of the registration walks reads (qore#8061)
    this->layout.exchange(values_m, const_cast<QoreObject*>(layout));
    if (llp) {
        llp->deref(xsink);
    }
    llp = new_llp.release();

    // the values of the host only for an appender whose layout code that may read them set (qore#7586)
    host_info = QoreLoggerLayoutPattern::callerMayReadExternalInfo();
}

//! Returns the layout for the appender
QoreObject* QoreLoggerAppenderWithLayout::getLayout() {
    QoreAutoRWReadLocker awl(lock);
    return layout ? layout->objectRefSelf() : nullptr;
}

namespace {
//! The arguments of the formatting of an event by a layout (qore#8245)
struct LayoutFormatArgs {
    QoreObject* layout;
    //! the private data of a pattern layout, or nullptr
    QoreLoggerLayoutPattern* lp;
    const QoreObject* event;
    QoreLoggerEvent* e;
};

QoreValue layout_format(void* arg, ExceptionSink* xsink) {
    LayoutFormatArgs* a = static_cast<LayoutFormatArgs*>(arg);
    if (a->lp) {
        return a->lp->format(xsink, a->event, a->event, a->e);
    }
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(a->event->objectRefSelf(), xsink);
    assert(!*xsink);
    return a->layout->evalMethod("format", *args, xsink);
}
}

QoreValue QoreLoggerAppenderWithLayout::serializeImpl(ExceptionSink* xsink, const QoreObject* event,
        QoreLoggerEvent* e) {
    ReferenceHolder<QoreObject> layout(xsink);
    // the private data of a pattern layout, read with the layout: setLayout() can change both meanwhile
    ReferenceHolder<QoreLoggerLayoutPattern> lp(xsink);
    {
        QoreAutoRWReadLocker awl(lock);
        assert(this->layout);
        layout = this->layout->objectRefSelf();
        if (e && llp) {
            llp->ref();
            lp = llp;
        }
    }
    // the layout formats the event for the appender: an appender of the host keeps its fields whatever code logs
    // through it, and an appender whose layout code restricted from external information set gets none of them
    // (qore#7586)
    QoreLoggerAppenderFormatHelper appender_format_helper(host_info);
    // a layout of a published logger that keeps state in its members (a subclass in Qore) keeps it for every caller,
    // in an update scope for the layout (qore_logger_eval_for(), qore#8245)
    LayoutFormatArgs fa{*layout, *lp, event, e};
    return qore_logger_eval_for(*layout, layout_format, &fa, xsink);
}

void QoreLoggerAppenderWithLayout::derefIntern(ExceptionSink* xsink) {
    if (llp) {
        llp->deref(xsink);
    }
    // the layout is referenced here only after the object is destroyed, see QoreLoggerAppender::destructor()
    if (layout && owns_refs) {
        layout->deref(xsink);
    }
    QoreLoggerAppender::derefIntern(xsink);
}

