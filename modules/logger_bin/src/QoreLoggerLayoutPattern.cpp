/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerLayoutPattern.cpp LoggerLayoutPattern class definition */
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
#include "qore/intern/QoreNeverDestroyed.h"
#include "QoreLoggerEvent.h"
#include "QC_LoggerLayoutPattern.h"
#include "QC_LoggerPattern.h"

static QoreNeverDestroyed<SimpleRefHolder<QoreStringNode>> logger_layout_HostName_storage;
SimpleRefHolder<QoreStringNode>& QoreLoggerLayoutPattern::HostName = logger_layout_HostName_storage.value;
#ifdef _Q_WINDOWS
static QoreNeverDestroyed<SimpleRefHolder<QoreStringNode>> logger_layout_LineDelimeter_storage(new QoreStringNode("\r\n"));
#else
static QoreNeverDestroyed<SimpleRefHolder<QoreStringNode>> logger_layout_LineDelimeter_storage(new QoreStringNode("\n"));
#endif
SimpleRefHolder<QoreStringNode>& QoreLoggerLayoutPattern::LineDelimeter = logger_layout_LineDelimeter_storage.value;

static QoreNeverDestroyed<QoreThreadLock> logger_layout_lock_storage;

void QoreLoggerLayoutPattern::del() {
#ifdef DEBUG
    qore_logger_dbg_del_arrived(QLSH_LAYOUT);
#endif
    SimpleRefHolder<QoreStringNode> hn;
    SimpleRefHolder<QoreStringNode> ld;
    {
        AutoLocker al(logger_layout_lock_storage.value);
        hn = HostName.release();
        ld = LineDelimeter.release();
    }
#ifdef DEBUG
    qore_logger_dbg_del_finished(QLSH_LAYOUT);
#endif
}

QoreStringNode* QoreLoggerLayoutPattern::getHostName() {
    AutoLocker al(logger_layout_lock_storage.value);
#ifdef DEBUG
    qore_logger_dbg_hold_read(QLSH_LAYOUT);
#endif
    if (!HostName) {
        return new QoreStringNode;
    }
    return HostName->stringRefSelf();
}

QoreStringNode* QoreLoggerLayoutPattern::getLineDelimiter() {
    AutoLocker al(logger_layout_lock_storage.value);
    if (!LineDelimeter) {
#ifdef _Q_WINDOWS
        return new QoreStringNode("\r\n");
#else
        return new QoreStringNode("\n");
#endif
    }
    return LineDelimeter->stringRefSelf();
}

// the depth of the public format calls of code restricted from external information in this thread (qore#7586)
static thread_local int logger_host_info_suppressed = 0;
// true while an appender formats in this thread
static thread_local bool logger_appender_formats = false;
// the view of the locations for the appender that formats in this thread (qore#9255)
static thread_local const QoreLocationReceiverView* logger_appender_location_view = nullptr;

QoreLoggerHostInfoHelper::QoreLoggerHostInfoHelper() {
    if (!logger_appender_formats && !QoreLoggerLayoutPattern::callerMayReadExternalInfo()) {
        ++logger_host_info_suppressed;
        set = true;
    }
}

QoreLoggerHostInfoHelper::~QoreLoggerHostInfoHelper() {
    if (set) {
        --logger_host_info_suppressed;
    }
}

bool QoreLoggerHostInfoHelper::suppressed() {
    return logger_host_info_suppressed > 0 && !logger_appender_formats;
}

QoreLoggerAppenderFormatHelper::QoreLoggerAppenderFormatHelper(bool host_info, const QoreLocationReceiverView* view)
        : prev(logger_appender_formats), suppressing(!host_info), prev_view(logger_appender_location_view) {
    logger_appender_formats = host_info;
    logger_appender_location_view = view;
    if (suppressing) {
        ++logger_host_info_suppressed;
    }
}

QoreLoggerAppenderFormatHelper::~QoreLoggerAppenderFormatHelper() {
    if (suppressing) {
        --logger_host_info_suppressed;
    }
    logger_appender_formats = prev;
    logger_appender_location_view = prev_view;
}

bool QoreLoggerAppenderFormatHelper::active() {
    return logger_appender_formats;
}

const QoreLocationReceiverView* QoreLoggerAppenderFormatHelper::locationView() {
    return logger_appender_location_view;
}

QoreLoggerAppenderLocationViewHelper::QoreLoggerAppenderLocationViewHelper(const QoreLocationReceiverView* view)
        : prev_view(logger_appender_location_view) {
    logger_appender_location_view = view;
}

QoreLoggerAppenderLocationViewHelper::~QoreLoggerAppenderLocationViewHelper() {
    logger_appender_location_view = prev_view;
}

//! Returns the location of the event for a location field (qore#9255, qore#9613)
/** With \a appender_view (the builtin formatting of an appender, whose result the appender gets), as
    the code that set the appender's layout sees it; otherwise as the code that runs sees it, which, while an
    appender formats, reads it for the appender (see QoreLoggerEvent::getLocationInfo())
*/
static QoreValue getEventLocation(QoreObject* event, QoreLoggerEvent* ev,
        const QoreLocationReceiverView* appender_view, ExceptionSink* xsink) {
    if (ev) {
        if (appender_view) {
            return ev->getLocationInfoForAppender(*appender_view, xsink);
        }
        return ev->getLocationInfo(xsink);
    }
    // an event of a subclass, whose method Qore code can override: never with the appender's view alone
    return event->evalMethod(*event->getClass()->findMethod("getLocationInfo"), nullptr, xsink);
}

QoreValue QoreLoggerLayoutPattern::resolveField(QoreObject* event, QoreLoggerEvent* ev, const QoreStringNode* key,
        const QoreStringNode* option, const QoreLocationReceiverView* appender_view, ExceptionSink* xsink) const {
    //printd(5, "QoreLoggerLayoutPattern::resolveField() key: '%s' (%llu) option: %p\n", key->c_str(), key->size(),
    //    option);
    if (key->size() != 1) {
        return QoreValue();
    }
    switch ((*key)[0]) {
        case 'c': {
            if (ev) {
                return ev->getCategoryName();
            }
            return event->evalMethod(*event->getClass()->findMethod("getCategoryName"), nullptr, xsink);
        }
        case 'C': {
            if (ev) {
                return ev->getFullQualifiedClassname();
            }
            return event->evalMethod(*event->getClass()->findMethod("getFullQualifiedClassname"), nullptr, xsink);
        }
        case 'd': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getTimeStamp();
            } else {
                v = event->evalMethod(*event->getClass()->findMethod("getTimeStamp"), nullptr, xsink);
            }
            assert(v->getType() == NT_DATE);
            const DateTimeNode* dt = v->get<const DateTimeNode>();
            SimpleRefHolder<QoreStringNode> rv(new QoreStringNode);
            if (option) {
                dt->format(**rv, option->c_str());
            } else {
                dt->format(**rv, DEFAULT_DATE_FORMAT);
            }
            return rv.release();
        }
        case 'E': {
            // the environment is external information (qore#7586)
            // no variable without an option (ex: "%E" instead of "%E{HOME}")
            if (!host_info || QoreLoggerHostInfoHelper::suppressed() || !option) {
                return new QoreStringNode;
            }
            return SystemEnvironment::getAsStringNode(option->c_str());
        }
        case 'F': {
            ValueHolder v(getEventLocation(event, ev, appender_view, xsink), xsink);
            if (v->getType() == NT_HASH) {
                return v->get<const QoreHashNode>()->getKeyValue("file", xsink).refSelf();
            }
            return new QoreStringNode;
        }
        case 'h': {
            // the hostname is external information (qore#7586)
            if (!host_info || QoreLoggerHostInfoHelper::suppressed()) {
                return new QoreStringNode;
            }
            return getHostName();
        }
        case 'l': {
            ValueHolder v(getEventLocation(event, ev, appender_view, xsink), xsink);
            if (v->getType() != NT_HASH) {
                return new QoreStringNode;
            }
            assert(v->getType() == NT_HASH);
            const QoreHashNode* csi = v->get<const QoreHashNode>();
            const QoreValue file = csi->getKeyValue("file");
            const QoreValue line = csi->getKeyValue("line");
            const QoreValue function = csi->getKeyValue("function");
            QoreStringValueHelper file_str(file);
            QoreStringValueHelper function_str(function);
            return new QoreStringNodeMaker("%s:%lld [%s()]",
                file.getType() == NT_STRING ? file_str->c_str() : "",
                line.getAsBigInt(),
                function.getType() == NT_STRING ? function_str->c_str() : "");
        }
        case 'L': {
            ValueHolder v(getEventLocation(event, ev, appender_view, xsink), xsink);
            if (v->getType() != NT_HASH) {
                return new QoreStringNode;
            }
            return new QoreStringNodeMaker("%lld",
                v->get<const QoreHashNode>()->getKeyValue("line", xsink).getAsBigInt());
        }
        case 'm': {
            if (ev) {
                return ev->getMessage(xsink);
            }
            return event->evalMethod(*event->getClass()->findMethod("getMessage"), nullptr, xsink);
        }
        case 'M': {
            ValueHolder v(getEventLocation(event, ev, appender_view, xsink), xsink);
            if (v->getType() != NT_HASH) {
                return new QoreStringNode;
            }
            return v->get<const QoreHashNode>()->getKeyValue("function", xsink).refSelf();
        }
        case 'n': {
            return getLineDelimiter();
        }
        case 'p': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getLevel(xsink);
            } else {
                v = event->evalMethod(*event->getClass()->findMethod("getLevel"), nullptr, xsink);
            }
            assert(v->getType() == NT_OBJECT);
            QoreObject* obj = v->get<QoreObject>();
            return obj->evalMethod(*obj->getClass()->findMethod("getStr"), nullptr, xsink);
        }
        case 'P': {
            // the PID is external information (qore#7586)
            if (!host_info || QoreLoggerHostInfoHelper::suppressed()) {
                return new QoreStringNode;
            }
            return new QoreStringNodeMaker("%d", getpid());
        }
        case 'r': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getTimeStamp();
            } else {
                v = event->evalMethod(*event->getClass()->findMethod("getTimeStamp"), nullptr, xsink);
            }
            assert(v->getType() == NT_DATE);
            ValueHolder st(QoreLoggerEvent::getStartTime(), xsink);
            assert(st->getType() == NT_DATE);
            ValueHolder d(v->get<const DateTimeNode>()->subtractBy(*st->get<const DateTimeNode>(), xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
            int64 duration = d->get<const DateTimeNode>()->getRelativeMilliseconds();
            if (option) {
                ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                args->push(option->stringRefSelf(), xsink);
                args->push(duration, xsink);
                return q_sprintf(*args, 0, 0, xsink);
            } else {
                return new QoreStringNodeMaker("%lld", duration);
            }
        }
        case 't': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getThreadId();
            } else {
                v = event->evalMethod(*event->getClass()->findMethod("getThreadId"), nullptr, xsink);
            }
            if (option) {
                ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                args->push(option->stringRefSelf(), xsink);
                args->push(v->getAsBigInt(), xsink);
                return q_sprintf(*args, 0, 0, xsink);
            } else {
                return new QoreStringNodeMaker("%lld", v->getAsBigInt());
            }
        }
        case 'u': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getUniqueId();
            } else {
                v = event->evalMethod(*event->getClass()->findMethod("getUniqueId"), nullptr, xsink);
            }
            if (option) {
                ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                args->push(option->stringRefSelf(), xsink);
                args->push(v->getAsBigInt(), xsink);
                return q_sprintf(*args, 0, 0, xsink);
            } else {
                return new QoreStringNodeMaker("%lld", v->getAsBigInt());
            }
        }
        case 'x': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getThrowableInfo();
            } else {
                v = event->evalMethod(*event->getClass()->findMethod("getThrowableInfo"), nullptr, xsink);
            }
            if (v) {
                assert(v->getType() == NT_HASH);
                // call Util::get_exception_string() from the enclusing QoreProgram on the hash
                ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                args->push(v->refSelf(), xsink);
                QoreProgram* pgm = getProgram();
                const QoreExternalFunction* f = pgm->findFunction("get_exception_string");
                return f->evalFunction(nullptr, *args, pgm, xsink);
            } else {
                return new QoreStringNode;
            }
        }
    }
    return QoreValue();
}

//! Format event record
QoreStringNode* QoreLoggerLayoutPattern::format(ExceptionSink* xsink, const QoreValue data, const QoreObject* event,
        QoreLoggerEvent* e, const QoreLocationReceiverView* appender_view) const {
    return QoreLoggerPattern::format(xsink, this, data, event, e, appender_view);
}
