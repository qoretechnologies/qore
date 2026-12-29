/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerPattern.cpp LoggerPattern class definition */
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
#include "QoreLoggerPattern.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "QoreLoggerLayoutPattern.h"
#include "QC_LoggerEvent.h"

#include <climits>
#include <regex>

static QoreNeverDestroyed<QoreRegexInterface> logger_pattern_te_storage(nullptr, TOKEN_EXTRACT_PATTERN, QRE_CASELESS);
QoreRegexInterface& QoreLoggerPattern::te = logger_pattern_te_storage.value;
static QoreNeverDestroyed<QoreRegexInterface> logger_pattern_t1_storage(nullptr, TOKEN_PATTERN_1, QRE_CASELESS);
QoreRegexInterface& QoreLoggerPattern::t1 = logger_pattern_t1_storage.value;
static QoreNeverDestroyed<QoreRegexInterface> logger_pattern_t2_storage(nullptr, TOKEN_PATTERN_2, QRE_CASELESS);
QoreRegexInterface& QoreLoggerPattern::t2 = logger_pattern_t2_storage.value;
static QoreNeverDestroyed<QoreRegexInterface> logger_pattern_t3_storage(nullptr, TOKEN_PATTERN_3, QRE_CASELESS);
QoreRegexInterface& QoreLoggerPattern::t3 = logger_pattern_t3_storage.value;
static QoreNeverDestroyed<QoreRegexInterface> logger_pattern_t4_storage(nullptr, TOKEN_PATTERN_4, QRE_CASELESS);
QoreRegexInterface& QoreLoggerPattern::t4 = logger_pattern_t4_storage.value;
static QoreNeverDestroyed<QoreRegexSubstInterface> logger_pattern_t5_storage(nullptr, TOKEN_PATTERN_5, QRE_CASELESS);
QoreRegexSubstInterface& QoreLoggerPattern::t5 = logger_pattern_t5_storage.value;

// the largest minimum width of a field, as for a field width of sprintf()
static constexpr int64 LOGGER_MAX_MIN_WIDTH = INT_MAX - 1024;

//! Sets the minimum width of a field; returns -1 if an exception was raised
static int set_min_width(QoreHashNode& field, const QoreValue width, ExceptionSink* xsink) {
    // the conversion gives the largest integer for a number that is larger
    int64 min_width = width.getAsBigInt();
    if (min_width < 0 || min_width > LOGGER_MAX_MIN_WIDTH) {
        QoreStringValueHelper str(width);
        xsink->raiseException("LOGGER-ERROR", "the minimum width %s of a field in the logger pattern is larger than "
            QLLD, str->c_str(), LOGGER_MAX_MIN_WIDTH);
        return -1;
    }
    field.setKeyValue("minWidth", min_width, xsink);
    return *xsink ? -1 : 0;
}

int QoreLoggerPattern::setPattern(const QoreStringNode* pattern, ExceptionSink* xsink) {
    SimpleRefHolder<QoreStringNode> value(pattern->convertEncoding(QCS_DEFAULT, xsink));
    if (*xsink) {
        return -1;
    }
    ReferenceHolder<QoreListNode> pp(new QoreListNode(autoTypeInfo), xsink);
    SimpleRefHolder<QoreStringNode> patt(value->copy());

    //printd(5, "setPattern() pattern: '%s' (%d)\n", patt->c_str(), (int)patt->size());

    // Helper: the Qore CoW convention requires that a QoreStringNode with
    // refcount > 1 is cloned before in-place mutation.  Earlier iterations of
    // this loop push QoreStringNodeView slices of `patt` into `pp` (via
    // substr()), which hold refs on `patt` — so by the time we reach the
    // second splice below, `patt` is usually non-unique.  Clone before
    // splicing so the views in `pp` continue to read the pre-splice bytes.
    auto ensure_patt_unique = [&]() {
        if (!patt->is_unique()) {
            patt = patt->copy();
        }
    };

    // list elements may be strings or hashes
    while (!patt->empty()) {
        ssize_t pos = 0;
        while (true) {
            ssize_t pos0 = patt->find(ESCAPE_CHAR, pos);
            if (pos0 < 0) {
                pos = patt->size();
            } else {
                pos = pos0;
                if (patt->c_str()[pos + 1] == ESCAPE_CHAR) {
                    // %% found
                    ensure_patt_unique();
                    patt->splice(pos, 1, xsink);
                    assert(!*xsink);
                    ++pos;
                    if ((size_t)pos < patt->size()) {
                        continue;
                    }
                }
            }
            break;
        }
        if (pos >= (ssize_t)patt->size()) {
            //printd(5, "setPattern() pushing: '%s' (%d)\n", patt->c_str(), (int)patt->size());
            pp->push(patt.release(), xsink);
            assert(!*xsink);
            break;
        }
        if (pos > 0) {
            SimpleRefHolder<QoreStringNode> v(patt->substr(0, pos, xsink));
            assert(!*xsink);
            //printd(5, "setPattern() v: '%s' (%d)\n", v->c_str(), v->size());
            pp->push(v.release(), xsink);
            assert(!*xsink);
        }
        ensure_patt_unique();
        patt->splice(0, pos + 1, xsink);

        std::string pstr(patt->c_str());
        ReferenceHolder<QoreListNode> l(te.extractSubstrings(**patt, xsink), xsink);
        if (*xsink) {
            return -1;
        }

        if (!l || l->size() < 2) {
            xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Invalid logger pattern starting at %%%s",
                patt->c_str()));
            return -1;
        }

        //printd(5, "setPattern() token '%s' matches: %d\n", patt ? patt->c_str() : "", (int)l->size());

        ReferenceHolder<QoreHashNode> f(new QoreHashNode(autoTypeInfo), xsink);
        const QoreValue l0 = l->retrieveEntry(0);
        QoreStringNodeValueHelper l0str(l0);
        if (l0.getType() == NT_STRING && !l0str->empty()) {
            // check first pattern
            ReferenceHolder<QoreListNode> opt(t1.extractSubstrings(**l0str, xsink), xsink);
            if (opt && !opt->empty()) {
                assert(opt->size() == 3);
                const QoreValue opt0 = opt->retrieveEntry(0);
                QoreStringValueHelper opt0str(opt0);
                bool lj = opt0.getType() == NT_STRING && !strcmp(opt0str->c_str(), "-");
                //printd(5, "getPattern() 0 lj: %d\n", lj);
                f->setKeyValue("leftJustify", lj, xsink);
                if (set_min_width(**f, opt->retrieveEntry(1), xsink)) {
                    return -1;
                }
                f->setKeyValue("maxWidth", opt->retrieveEntry(2).getAsBigInt(), xsink);
            } else {
                opt = t2.extractSubstrings(**l0str, xsink);
                if (opt && !opt->empty()) {
                    assert(opt->size() == 2);
                    const QoreValue opt0 = opt->retrieveEntry(0);
                    QoreStringValueHelper opt0str(opt0);
                    bool lj = opt0.getType() == NT_STRING && !strcmp(opt0str->c_str(), "-");
                    //printd(5, "getPattern() 1 lj: %d\n", lj);
                    f->setKeyValue("leftJustify", lj, xsink);
                    if (set_min_width(**f, opt->retrieveEntry(1), xsink)) {
                        return -1;
                    }
                } else {
                    opt = t3.extractSubstrings(**l0str, xsink);
                    if (opt && !opt->empty()) {
                        assert(opt->size() == 1);
                        f->setKeyValue("maxWidth", opt->retrieveEntry(0).getAsBigInt(), xsink);
                    } else {
                        xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Invalid logger pattern "
                            "option starting at %%%s", patt->c_str()));
                        return -1;
                    }
                }
            }
        }
        const QoreValue l1 = l->retrieveEntry(1);
        assert(l1 && l1.getType() == NT_STRING);
        f->setKeyValue("key", l1.refSelf(), xsink);
        if (l->size() == 3) {
            const QoreValue l2 = l->retrieveEntry(2);
            if (l2) {
                assert(l2.getType() == NT_STRING);
                QoreStringNodeValueHelper l2str(l2);
                ReferenceHolder<QoreListNode> opt(t4.extractSubstrings(**l2str, xsink), xsink);
                if (opt && !opt->empty()) {
                    QoreValue opt0 = opt->retrieveEntry(0);
                    assert(opt0);
                    assert(opt0.getType() == NT_STRING);
                    f->setKeyValue("option", opt0.refSelf(), xsink);
                    assert(!*xsink);
                } else {
                    f->setKeyValue("option", new QoreStringNode(), xsink);
                    assert(!*xsink);
                }
            }
        }
        patt = t5.subst(**patt, xsink);
        // a substitution raises an exception for a pattern that is not valid UTF-8, and gives no string (qore#6553)
        if (*xsink) {
            return -1;
        }
        //printd(5, "setPattern() final '%s' (%d)\n", patt->c_str(), (int)patt->size());
        pp->push(f.release(), xsink);
        assert(!*xsink);
    }

    // the new values are set with the lock held; the old ones are released after it (qore#8061)
    ReferenceHolder<QoreListNode> old_pp(xsink);
    SimpleRefHolder<QoreStringNode> old_value;
    {
        AutoLocker al(m);
        old_pp = parsedPattern;
        parsedPattern = pp.release();
        old_value = origPattern.release();
        origPattern = value.release();
    }

    return 0;
}

QoreStringNode* QoreLoggerPattern::format(const QoreValue data, const QoreLoggerLayoutPattern* llp,
        ExceptionSink* xsink) const {
    // check if data is a direct instance of LoggerEvent
    QoreObject* event = nullptr;
    ReferenceHolder<QoreLoggerEvent> ev(xsink);
    if (data.getType() == NT_OBJECT) {
        event = const_cast<QoreObject*>(data.get<QoreObject>());
        if (event->validInstanceOf(*QC_LOGGEREVENT)) {
            // only set the private data object if the class is not overridden
            if (QC_LOGGEREVENT->isEqual(*event->getClass())) {
                ev = event->tryGetReferencedPrivateData<QoreLoggerEvent>(CID_LOGGEREVENT, xsink);
                if (*xsink) {
                    return nullptr;
                }
            }
        }
    }

    return format(xsink, llp, data, event, *ev);
}

QoreStringNode* QoreLoggerPattern::format(ExceptionSink* xsink, const QoreLoggerLayoutPattern* llp,
        const QoreValue data, const QoreObject* event, QoreLoggerEvent* ev,
        const QoreLocationReceiverView* appender_view) const {
    // the appender's view alone only for the builtin formatting of a layout pattern's own event (qore#9613)
    assert(!appender_view || (llp && event && ev));
    SimpleRefHolder<QoreStringNode> res(new QoreStringNode);
    // the pattern is referenced: the code that formats a field (a resolveField() override) can set a new pattern,
    // which applies to the next call (qore#8061)
    ReferenceHolder<QoreListNode> pattern(xsink);
    {
        AutoLocker al(m);
        assert(parsedPattern);
        pattern = parsedPattern->listRefSelf();
    }

    ConstListIterator i(*pattern);
    while (i.next()) {
        const QoreValue a = i.getValue();
        if (a.getType() == NT_STRING) {
            QoreStringValueHelper str(a);
            res->concat(*str, xsink);
            if (*xsink) {
                return nullptr;
            }
            continue;
        }
        assert(a.getType() == NT_HASH);
        const QoreHashNode* ah = a.get<const QoreHashNode>();
        const QoreValue key = ah->getKeyValue("key");
        assert(key.getType() == NT_STRING);
        QoreStringNodeValueHelper keystr(key);
        const QoreValue option = ah->getKeyValue("option");
        assert(!option || option.getType() == NT_STRING);
        QoreStringNodeValueHelper optstr(option);
        ValueHolder val(callResolveField(llp, event, ev, data, *keystr, option ? *optstr : nullptr, appender_view,
            xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        bool fallback = false;
        if (!val) {
            // try one char key if key is longer and has no {}, i.e. fix non-intuitive case
            if (keystr->size() > 1 && !option) {
                ValueHolder k(keystr->substr(0, 1, xsink), xsink);
                if (*xsink) {
                    return nullptr;
                }
                assert(k->getType() == NT_STRING);
                QoreStringNodeValueHelper kstr(*k);
                val = callResolveField(llp, event, ev, data, *kstr, nullptr, appender_view, xsink);
                if (*xsink) {
                    return nullptr;
                }
                fallback = (bool)val;
            }
            if (!val) {
                xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Unknown pattern token \"%s\"",
                    keystr->c_str()));
                return nullptr;
            }
        }
        assert(val->getType() == NT_STRING);
        QoreValue v = ah->getKeyValue("maxWidth");
        if (v) {
            assert(v.getType() == NT_INT);
            QoreStringNodeValueHelper valstr(*val);
            val = valstr->substr(0, v.getAsBigInt(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        v = ah->getKeyValue("minWidth");
        if (v) {
            assert(v.getType() == NT_INT);
            int64 minWidth = v.getAsBigInt();
            QoreStringNodeValueHelper valstr(*val);
            size_t len = valstr->size();
            if (len < (size_t)minWidth) {
                // ensure unique value
                QoreStringNodeHolder padded(valstr->copy());
                if (ah->getKeyValue("leftJustify").getAsBool()) {
                    padded->insertch(' ', len, minWidth - len);
                } else {
                    padded->insertch(' ', 0, minWidth - len);
                }
                val = padded.release();
            }
        }
        QoreStringValueHelper valstr(*val);
        res->concat(*valstr, xsink);
        if (fallback) {
            res->concat(keystr->c_str() + 1, keystr->size() - 1);
        }
    }
    return res.release();
}

QoreValue QoreLoggerPattern::callResolveField(const QoreLoggerLayoutPattern* llp, const QoreObject* event,
        QoreLoggerEvent* ev, const QoreValue& data, const QoreStringNode* key, const QoreStringNode* option,
        const QoreLocationReceiverView* appender_view, ExceptionSink* xsink) const {
    assert(key);
    if (llp && event && ev) {
        return llp->resolveField(const_cast<QoreObject*>(event), ev, key, option, appender_view, xsink);
    }
    // a call of the public LoggerPattern::format() gets here: Qore code that calls it, also for a LoggerEvent (ex: a
    // format() override of a LoggerLayoutPattern subclass that calls LoggerPattern::format()), formats the fields
    // with the resolveField() method of the object, which an override can replace; the override reads the location
    // of the event as the code that runs sees it, also in an appender's formatting
    // (QoreLoggerEvent::getLocationInfo(), qore#9613); the formatting of a LoggerEvent by
    // LoggerLayoutPattern::format() takes the builtin path above, which calls no override

    // call resolveField(data, a.key, a.option);
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(data.refSelf(), xsink);
    args->push(key->stringRefSelf(), xsink);
    args->push(option ? option->stringRefSelf() : nullptr, xsink);
    assert(!*xsink);
    return self->evalMethod("resolveField", *args, xsink);
}

QoreListNode* QoreLoggerPattern::getValuesForCheck() {
    // the parsed pattern is held only here (qore#7848)
    try {
#ifdef DEBUG
        if (dbg_values_busy.busy()) {
            return nullptr;
        }
#endif
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        // the lock of the pattern, which no thread holds for long (qore#8061)
        AutoLocker al(m);
        if (parsedPattern) {
            rv->push(parsedPattern->refSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_logger_pattern_check_values(AbstractPrivateData* pd) {
    return static_cast<QoreLoggerPattern*>(pd)->getValuesForCheck();
}
