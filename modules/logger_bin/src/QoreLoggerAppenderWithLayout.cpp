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
#include "QoreLoggerAppenderQueue.h"

QoreLoggerAppenderWithLayout::QoreLoggerAppenderWithLayout(QoreObject* self, const QoreObject* layout,
        ExceptionSink* xsink) : QoreLoggerAppender(xsink, self) {
    setLayout(xsink, layout);
}

QoreLoggerAppenderWithLayout::QoreLoggerAppenderWithLayout(QoreObject* self, const QoreStringNode* n,
        const QoreObject* layout, ExceptionSink* xsink) : QoreLoggerAppender(xsink, self, n) {
    setLayout(xsink, layout);
}

//! Returns a pointer that owns \a view, or an empty pointer if \a view is nullptr (an exception was raised) or if an
//! exception was raised in \a xsink
static std::shared_ptr<QoreLocationReceiverView> qore_logger_own_location_view(QoreLocationReceiverView* view,
        ExceptionSink* xsink) {
    if (!view) {
        return std::shared_ptr<QoreLocationReceiverView>();
    }
    try {
        return std::shared_ptr<QoreLocationReceiverView>(view, qore_location_receiver_view_delete);
    } catch (const std::bad_alloc&) {
        // the deleter has freed the view
        xsink->outOfMemory();
        return std::shared_ptr<QoreLocationReceiverView>();
    }
}

//! Returns the view of the call-site locations of the code running on the current thread, or an empty pointer if an
//! exception was raised in \a xsink
static std::shared_ptr<QoreLocationReceiverView> qore_logger_capture_location_view(ExceptionSink* xsink) {
    return qore_logger_own_location_view(qore_location_receiver_view_capture(xsink), xsink);
}

//! Assigns a layout to the appender
void QoreLoggerAppenderWithLayout::setLayout(ExceptionSink* xsink, const QoreObject* layout) {
    // the view of the locations of the code that sets the layout, which the layout formats for (qore#9255)
    std::shared_ptr<QoreLocationReceiverView> view = qore_logger_capture_location_view(xsink);
    if (!view) {
        return;
    }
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
        setLayoutLocked(xsink, layout, new_llp, displaced, view);
        return;
    }
}

void QoreLoggerAppenderWithLayout::setLayoutLocked(ExceptionSink* xsink, const QoreObject* layout,
        ReferenceHolder<QoreLoggerLayoutPattern>& new_llp, ReferenceHolder<QoreObject>& displaced,
        std::shared_ptr<QoreLocationReceiverView>& view) {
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
    // and the locations that the code that set the layout sees (qore#9255); the view released is freed after the
    // lock with the caller's holder
    location_view.swap(view);
}

QoreLoggerAppenderCopyState::QoreLoggerAppenderCopyState(ExceptionSink* xsink) : filters(xsink), queue(xsink),
        qqueue(xsink), layout(xsink), llp(xsink) {
}

QoreLoggerAppenderCopyState::~QoreLoggerAppenderCopyState() = default;

void QoreLoggerAppenderWithLayout::getCopyStateLocked(QoreLoggerAppenderCopyState& state) const {
    QoreLoggerAppender::getCopyStateLocked(state);
    if (layout) {
        state.layout = layout->objectRefSelf();
    }
    if (llp) {
        llp->ref();
        state.llp = llp;
    }
    state.host_info = host_info;
    state.location_view = location_view;
}

int QoreLoggerAppenderWithLayout::setCopyState(QoreLoggerAppenderCopyState& state, ExceptionSink* xsink) {
    // the copy gives a location only as both the code that set the layout and the code that makes the copy see it
    std::shared_ptr<QoreLocationReceiverView> view = qore_logger_capture_location_view(xsink);
    if (view && state.location_view) {
        view = qore_logger_own_location_view(qore_location_receiver_view_combine(*state.location_view, *view, xsink),
            xsink);
    }
    if (!view) {
        return -1;
    }
    state.location_view.swap(view);
    if (QoreLoggerAppender::setCopyState(state, xsink)) {
        return -1;
    }
    // the original has a layout, unless its constructor failed
    if (!state.layout) {
        return 0;
    }
    if (self->setMemberValue("layout", QC_LOGGERAPPENDERWITHLAYOUT, state.layout->objectRefSelf(), xsink)) {
        return -1;
    }
    layout.exchange(values_m, *state.layout);
    assert(!llp);
    llp = state.llp.release();
    host_info = state.host_info && QoreLoggerLayoutPattern::callerMayReadExternalInfo();
    location_view = std::move(state.location_view);
    return 0;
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
    //! the appender's view for the builtin formatting of a pattern layout or of one of a subclass that does not
    //! override format(), or nullptr (qore#9613)
    const QoreLocationReceiverView* appender_view;
};

QoreValue layout_format(void* arg, ExceptionSink* xsink) {
    LayoutFormatArgs* a = static_cast<LayoutFormatArgs*>(arg);
    if (a->lp) {
        return a->lp->format(xsink, a->event, a->event, a->e, a->appender_view);
    }
    if (a->e) {
        // the builtin format() of a pattern layout of a subclass that does not override it is called here, as for a
        // pattern layout above, with no Qore code in between: the appender's own formatting, with the appender's
        // decision on the host's values and the appender's view of the locations, without a call of the public
        // method (qore#7586, qore#9613); the call stack of an exception raised in this formatting has no frame for
        // LoggerLayoutPattern::format()
        const QoreMethod* m = qore_logger_find_method(*a->layout->getClass(), "format");
        if (m && m->isBuiltin() && m->getClass()->isEqual(*QC_LOGGERLAYOUTPATTERN)) {
            ReferenceHolder<QoreLoggerLayoutPattern> slp(
                a->layout->tryGetReferencedPrivateData<QoreLoggerLayoutPattern>(CID_LOGGERLAYOUTPATTERN, xsink),
                xsink);
            if (*xsink) {
                return QoreValue();
            }
            if (slp) {
                // the location as the code that set the layout sees it, as for a pattern layout above: no Qore code
                // runs in the builtin formatting of a LoggerEvent, which calls no resolveField() override
                return slp->format(xsink, a->event, a->event, a->e, a->appender_view);
            }
        }
    }
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(a->event->objectRefSelf(), xsink);
    assert(!*xsink);
    return a->layout->evalMethod("format", *args, xsink);
}
}

QoreValue QoreLoggerAppenderWithLayout::serializeImpl(ExceptionSink* xsink, const QoreObject* event,
        QoreLoggerEvent* e, bool builtin) {
    ReferenceHolder<QoreObject> layout(xsink);
    // the private data of a pattern layout, read with the layout: setLayout() can change both meanwhile
    ReferenceHolder<QoreLoggerLayoutPattern> lp(xsink);
    // the view of the locations of the code that set the layout, read with the layout
    std::shared_ptr<QoreLocationReceiverView> view;
    {
        QoreAutoRWReadLocker awl(lock);
        assert(this->layout);
        layout = this->layout->objectRefSelf();
        view = location_view;
        if (e && llp) {
            llp->ref();
            lp = llp;
        }
    }
    // the layout formats the event for the appender: an appender of the host keeps its fields whatever code logs
    // through it, and an appender whose layout code restricted from external information set gets none of them
    // (qore#7586); the location of the event is given to the builtin formatting as the code that set the layout sees
    // it, not as the code that logs sees it (qore#9255), and to sandboxed or tenant Qore code that runs in the
    // formatting (a layout's format(), a message parameter) only as both that code and the code that set the layout
    // see it (qore#9613)
    QoreLoggerAppenderFormatHelper appender_format_helper(host_info, view.get());
    // the view is captured with the layout (setLayout() sets both or neither)
    assert(!lp || view);
    // a layout of a published logger that keeps state in its members (a subclass in Qore) keeps it for every caller,
    // in an update scope for the layout (qore_logger_eval_for(), qore#8245)
    LayoutFormatArgs fa{*layout, *lp, event, e, builtin ? view.get() : nullptr};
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

