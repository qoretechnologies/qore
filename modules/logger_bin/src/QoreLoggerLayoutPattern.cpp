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
#include "qore/intern/QoreFormatPublicMembers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "QoreLoggerEvent.h"
#include "QC_LoggerLayoutPattern.h"
#include "QC_LoggerPattern.h"
#include "QC_LoggerLevel.h"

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

// the depth of the public format calls of code restricted from external information in this thread (qore#7586); in
// an appender's formatting, 1 if the appender may not format the host's values, plus the depth of the public format
// calls in it of such code (qore#9613)
static thread_local int logger_host_info_suppressed = 0;
// the view of the locations for the appender that formats in this thread (qore#9255)
static thread_local const QoreLocationReceiverView* logger_appender_location_view = nullptr;
// the mark of the code that runs in the formatting of an appender (qore#9613)
static thread_local const QoreCallerCodeMark* logger_appender_mark = nullptr;
// the depth of the renderings of the message of an event in this thread, in the innermost formatting of an appender
// or outside any (qore#9613)
static thread_local int logger_message_renders = 0;

QoreLoggerHostInfoHelper::QoreLoggerHostInfoHelper() {
    // in the formatting of an appender, the code entered since the formatting began decides, not the code that
    // logged, for which the appender has decided (qore#9613); otherwise the code that calls (qore#7586); in the
    // formatting of an appender that may not format the host's values, they are left out anyway
    const QoreCallerCodeMark* mark = logger_appender_mark;
    bool may = mark ? mark->mayReadExternalInfo() : QoreLoggerLayoutPattern::callerMayReadExternalInfo();
    // the message of an event is rendered once and kept for every reader: while it renders, sandboxed code anywhere
    // on the stack counts as well, also below the formatting, and the host's code that it called does not answer for
    // itself (qore#9613)
    if (may && logger_message_renders) {
        may = QoreCallerCodeMark::stackMayReadExternalInfo();
    }
    if (!may) {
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
    assert(logger_host_info_suppressed >= 0);
    return logger_host_info_suppressed > 0;
}

QoreLoggerAppenderFormatHelper::QoreLoggerAppenderFormatHelper(bool host_info, const QoreLocationReceiverView* view)
        : prev_suppressed(logger_host_info_suppressed), suppressed(host_info ? 0 : 1),
        prev_view(logger_appender_location_view), prev_mark(logger_appender_mark),
        prev_message_renders(logger_message_renders) {
    // the appender's decision, not that of a public format call that the formatting runs in (qore#7586, qore#9613)
    logger_host_info_suppressed = suppressed;
    logger_appender_location_view = view;
    // the code that runs from now on decides for the public format methods that it calls and for the locations that
    // it reads (qore#9613)
    logger_appender_mark = &mark;
    // a message rendered in this formatting is rendered for it (an event that a message parameter logs)
    logger_message_renders = 0;
}

QoreLoggerAppenderFormatHelper::~QoreLoggerAppenderFormatHelper() {
    // the helpers of the code that ran in the formatting have restored the appender's decision
    assert(logger_host_info_suppressed == suppressed);
    assert(logger_appender_mark == &mark);
    assert(!logger_message_renders);
    logger_host_info_suppressed = prev_suppressed;
    logger_appender_location_view = prev_view;
    logger_appender_mark = prev_mark;
    logger_message_renders = prev_message_renders;
}

const QoreLocationReceiverView* QoreLoggerAppenderFormatHelper::locationView() {
    return logger_appender_location_view;
}

const QoreCallerCodeMark* QoreLoggerAppenderFormatHelper::codeMark() {
    return logger_appender_mark;
}

QoreLoggerMessageRenderHelper::QoreLoggerMessageRenderHelper() {
    ++logger_message_renders;
}

QoreLoggerMessageRenderHelper::~QoreLoggerMessageRenderHelper() {
    assert(logger_message_renders > 0);
    --logger_message_renders;
}

bool QoreLoggerMessageRenderHelper::active() {
    return logger_message_renders > 0;
}

QoreLoggerAppenderLocationViewHelper::QoreLoggerAppenderLocationViewHelper(const QoreLocationReceiverView* view)
        : prev_view(logger_appender_location_view) {
    logger_appender_location_view = view;
}

QoreLoggerAppenderLocationViewHelper::~QoreLoggerAppenderLocationViewHelper() {
    logger_appender_location_view = prev_view;
}

//! Calls a method of an event or a level, also of a class that inherits it with private:internal inheritance
static QoreValue eval_event_method(QoreObject* obj, const char* name, ExceptionSink* xsink) {
    return qore_logger_eval_method(obj, qore_logger_find_method(*obj->getClass(), name), name, nullptr, xsink);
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
    return eval_event_method(event, "getLocationInfo", xsink);
}

//! Appends the values formatted as with sprintf(); returns -1 if an exception was raised
/** Objects are given with their public members only, whatever code formats the event: others than the owner of an
    object, such as the user whose code raised the exception, can read the log
*/
static int concat_formatted(QoreString& str, const char* fmt, std::initializer_list<QoreValue> values,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(new QoreStringNode(fmt), xsink);
    for (const QoreValue& v : values) {
        args->push(v.refSelf(), xsink);
    }
    QoreStringNodeHolder text(nullptr);
    {
        // only while the values are formatted; the list releases them after that
        QoreFormatPublicMembersHelper fpm;
        text = q_sprintf(*args, 0, 0, xsink);
    }
    if (*xsink) {
        return -1;
    }
    str.concat(*text, xsink);
    return *xsink ? -1 : 0;
}

//! A value of a hash of an exception, read with a reference of its own, as code that reads it gets it
/** A weak or an opaque reference in the hash gives its target
*/
class ExceptionValue : public ValueHolder {
public:
    DLLLOCAL ExceptionValue(const QoreHashNode* h, const char* key, ExceptionSink* xsink)
            : ValueHolder(h->getKeyValue(key).resolveIndirectRef(), xsink) {
    }
};

//! Returns True if the value is a string with the given text
static bool is_text(const QoreValue& v, const char* text) {
    if (v.getType() != NT_STRING) {
        return false;
    }
    QoreStringValueHelper str(v);
    return !strcmp(str->c_str(), text);
}

//! Returns True if the hash is an instance of the hashdecl or of one that inherits it
static bool is_exception_info(const QoreHashNode* h) {
    const TypedHashDecl* hd = h->getHashDecl();
    return hd && (hd->equal(hashdeclExceptionInfo) || hd->inheritsFrom(hashdeclExceptionInfo));
}

//! Returns True if the hash is a Qore::RuntimeDiagnosticInfo hash or one of a hashdecl that inherits it
static bool is_runtime_diagnostic(const QoreHashNode* h) {
    for (const TypedHashDecl* hd = h->getHashDecl(); hd; hd = hd->getParentHashDecl()) {
        if (hd->isSystem() && !strcmp(hd->getName(), "RuntimeDiagnosticInfo")) {
            return true;
        }
    }
    return false;
}

//! Appends the position of an exception or a call, as with get_ex_pos()
/** A position that is missing is given as \c "<unknown>:0"
*/
static void concat_exception_position(QoreString& str, const QoreHashNode* h) {
    const QoreValue file = h->getKeyValue("file");
    if (file.getType() == NT_STRING) {
        QoreStringValueHelper file_str(file);
        str.concat(file_str->c_str());
    } else {
        str.concat("<unknown>");
    }
    int line = static_cast<int>(h->getKeyValue("line").getAsBigInt());
    str.sprintf(":%d", line);
    bool open = false;
    const QoreValue lang = h->getKeyValue("lang");
    if (lang.getType() == NT_STRING) {
        QoreStringValueHelper lang_str(lang);
        str.sprintf(" (%s", lang_str->c_str());
        open = true;
    }
    const QoreValue source = h->getKeyValue("source");
    if (source.getType() == NT_STRING) {
        QoreStringValueHelper source_str(source);
        if (!source_str->empty()) {
            int offset = static_cast<int>(h->getKeyValue("offset").getAsBigInt());
            str.sprintf(" %ssource \"%s\":%lld", open ? "" : "(", source_str->c_str(),
                static_cast<int64>(line) + offset);
            open = true;
        }
    }
    if (open) {
        str.concat(')');
    }
}

//! Appends a line for an entry of the call stack of an exception; returns -1 if an exception was raised
static int concat_exception_call(QoreString& str, const QoreHashNode* call, ExceptionSink* xsink) {
    const QoreValue type = call->getKeyValue("type");
    if (is_text(type, "new-thread")) {
        str.concat("\n  *** thread started by background operator ***");
        return 0;
    }
    QoreStringNodeHolder pos(new QoreStringNode);
    concat_exception_position(**pos, call);
    if (is_text(type, "rethrow")) {
        str.concat("\n  *** RETHROW at ");
        str.concat(*pos, xsink);
        return *xsink ? -1 : 0;
    }
    // the type of the code is added in the parentheses of the position, if it has any
    if (pos->c_str()[pos->size() - 1] == ')') {
        pos->terminate(pos->size() - 1);
        if (concat_formatted(**pos, " %s code)", {type}, xsink)) {
            return -1;
        }
    } else if (concat_formatted(**pos, " (%s code)", {type}, xsink)) {
        return -1;
    }
    return concat_formatted(str, "\n  %s() called at %s", {call->getKeyValue("function"), *pos}, xsink);
}

//! The exceptions of a chain that are shown already, and the chain whose exception has this one as its source
struct ExceptionChain {
    //! The chain with the exception that has the first exception of this chain in its argument
    const ExceptionChain* parent;
    std::set<const QoreHashNode*> seen;

    //! Returns True if this chain or one around it shows the exception
    DLLLOCAL bool shows(const QoreHashNode* ex) const {
        for (const ExceptionChain* c = this; c; c = c->parent) {
            if (c->seen.count(ex)) {
                return true;
            }
        }
        return false;
    }
};

static int concat_exception(QoreString& str, const QoreHashNode* ex, const ExceptionChain* parent,
    ExceptionSink* xsink);

//! Appends the argument of an exception of the given chain; returns -1 if an exception was raised
static int concat_exception_arg(QoreString& str, QoreValue arg, const ExceptionChain& chain, ExceptionSink* xsink) {
    if (arg.getType() != NT_HASH) {
        return concat_formatted(str, " (arg: %y)", {arg}, xsink);
    }
    const QoreHashNode* h = arg.get<const QoreHashNode>();
    ExceptionValue source(h, "ex", xsink);
    if (source->getType() == NT_HASH) {
        const QoreHashNode* sh = source->get<const QoreHashNode>();
        if (is_exception_info(sh) || (sh->getKeyValue("err").getType() == NT_STRING
                && sh->getKeyValue("desc").getType() == NT_STRING
                && ExceptionValue(sh, "callstack", xsink)->getType() == NT_LIST)) {
            if (h->size() > 1) {
                ReferenceHolder<QoreHashNode> rest(new QoreHashNode(autoTypeInfo), xsink);
                ConstHashIterator i(h);
                while (i.next()) {
                    if (qore_check_cancel(xsink, "format an exception")) {
                        return -1;
                    }
                    if (strcmp(i.getKey(), "ex")) {
                        rest->setKeyValue(i.getKey(), i.get().refSelf(), xsink);
                        if (*xsink) {
                            return -1;
                        }
                    }
                }
                if (concat_formatted(str, " (arg: %y)", {*rest}, xsink)) {
                    return -1;
                }
            }
            if (chain.shows(sh)) {
                return 0;
            }
            str.concat("; source exception: ");
            return concat_exception(str, sh, &chain, xsink);
        }
    }
    if (is_runtime_diagnostic(h)) {
        if (concat_formatted(str, "\n  hint (%s): %s", {h->getKeyValue("id"), h->getKeyValue("hint")}, xsink)) {
            return -1;
        }
        ExceptionValue suggestions(h, "suggestions", xsink);
        if (suggestions->getType() == NT_LIST) {
            ConstListIterator i(suggestions->get<const QoreListNode>());
            while (i.next()) {
                if (qore_check_cancel(xsink, "format an exception")) {
                    return -1;
                }
                if (concat_formatted(str, "\n    - %s", {i.getValue()}, xsink)) {
                    return -1;
                }
            }
        }
        return 0;
    }
    return concat_formatted(str, " (arg: %y)", {arg}, xsink);
}

//! Appends the text of an exception and of the exceptions chained to it; returns -1 if an exception was raised
/** The text is the one that get_exception_string() in the Util module gives.  It is made here and not by a call of
    that function: the module does not need Util in the Program that logs, and no function of that Program runs while
    a layout, which can belong to another Program, formats an event.  Objects are given with their public members only.

    The exceptions can refer to each other with weak references, as chained and as source exceptions, so that they have
    no end: an exception that the chain, or a chain around it, shows already is left out.

    @param parent the chain with the exception that has \a ex as its source exception, if any
*/
static int concat_exception(QoreString& str, const QoreHashNode* ex, const ExceptionChain* parent,
        ExceptionSink* xsink) {
    // a source exception can have a source exception itself
    if (q_check_stack(xsink)) {
        return -1;
    }
    // the chained exceptions shown so far, each with a reference: a hash that is held has an address of its own
    ReferenceHolder<QoreListNode> shown(new QoreListNode(autoTypeInfo), xsink);
    ExceptionChain chain{parent, {ex}};
    while (true) {
        if (qore_check_cancel(xsink, "format an exception")) {
            return -1;
        }
        QoreStringNodeHolder pos(new QoreStringNode);
        concat_exception_position(**pos, ex);
        if (concat_formatted(str, "%s exception: %s: %s: %s", {ex->getKeyValue("type"), *pos, ex->getKeyValue("err"),
                ex->getKeyValue("desc")}, xsink)) {
            return -1;
        }
        ExceptionValue arg(ex, "arg", xsink);
        if (!arg->isNothing() && concat_exception_arg(str, *arg, chain, xsink)) {
            return -1;
        }
        ExceptionValue callstack(ex, "callstack", xsink);
        if (callstack->getType() == NT_LIST) {
            ConstListIterator i(callstack->get<const QoreListNode>());
            while (i.next()) {
                if (qore_check_cancel(xsink, "format an exception")) {
                    return -1;
                }
                ValueHolder call(i.getValue().resolveIndirectRef(), xsink);
                if (call->getType() == NT_HASH
                        && concat_exception_call(str, call->get<const QoreHashNode>(), xsink)) {
                    return -1;
                }
            }
        } else if (callstack->getType() == NT_HASH && !callstack->get<const QoreHashNode>()->empty()
                && concat_exception_call(str, callstack->get<const QoreHashNode>(), xsink)) {
            // a single entry without a list
            return -1;
        }
        ExceptionValue next(ex, "next", xsink);
        if (next->getType() != NT_HASH || next->get<const QoreHashNode>()->empty()) {
            return qore_check_cancel(xsink, "format an exception") ? -1 : 0;
        }
        ex = next->get<const QoreHashNode>();
        if (chain.shows(ex)) {
            return 0;
        }
        chain.seen.insert(ex);
        if (shown->push(ex->hashRefSelf(), xsink)) {
            return -1;
        }
        str.concat("\nchained exception:\n");
    }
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
            return eval_event_method(event, "getCategoryName", xsink);
        }
        case 'C': {
            if (ev) {
                return ev->getFullQualifiedClassname();
            }
            return eval_event_method(event, "getFullQualifiedClassname", xsink);
        }
        case 'd': {
            ValueHolder v(xsink);
            if (ev) {
                v = ev->getTimeStamp();
            } else {
                v = eval_event_method(event, "getTimeStamp", xsink);
            }
            // the method of a subclass can raise an exception or give another value
            if (*xsink) {
                return QoreValue();
            }
            if (v->getType() != NT_DATE) {
                return new QoreStringNode;
            }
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
            return eval_event_method(event, "getMessage", xsink);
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
                v = eval_event_method(event, "getLevel", xsink);
            }
            // the method of a subclass can raise an exception or give another value
            if (*xsink) {
                return QoreValue();
            }
            QoreObject* obj = v->getType() == NT_OBJECT ? v->get<QoreObject>() : nullptr;
            if (!obj || !obj->validInstanceOf(*QC_LOGGERLEVEL)) {
                return new QoreStringNode;
            }
            return eval_event_method(obj, "getStr", xsink);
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
                v = eval_event_method(event, "getTimeStamp", xsink);
            }
            // the method of a subclass can raise an exception or give another value
            if (*xsink) {
                return QoreValue();
            }
            if (v->getType() != NT_DATE) {
                return new QoreStringNode;
            }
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
                v = eval_event_method(event, "getThreadId", xsink);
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
                v = eval_event_method(event, "getUniqueId", xsink);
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
                v = eval_event_method(event, "getThrowableInfo", xsink);
            }
            if (*xsink) {
                return QoreValue();
            }
            QoreStringNodeHolder text(new QoreStringNode);
            if (v->getType() == NT_HASH
                    && concat_exception(**text, v->get<const QoreHashNode>(), nullptr, xsink)) {
                return QoreValue();
            }
            return text.release();
        }
    }
    return QoreValue();
}

//! Format event record
QoreStringNode* QoreLoggerLayoutPattern::format(ExceptionSink* xsink, const QoreValue data, const QoreObject* event,
        QoreLoggerEvent* e, const QoreLocationReceiverView* appender_view) const {
    return QoreLoggerPattern::format(xsink, this, data, event, e, appender_view);
}
