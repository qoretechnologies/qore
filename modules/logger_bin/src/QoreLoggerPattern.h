/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerPattern.h LoggerPattern class definition */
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

#ifndef _QORE_MODULE_LOGGER_LOGGERPATTERN_H

#define _QORE_MODULE_LOGGER_LOGGERPATTERN_H

#include "qore_logger.h"

#include <regex>

//! Escape char
#define ESCAPE_STR "%"
#define ESCAPE_CHAR ESCAPE_STR[0]

//! Token extraction pattern
#define TOKEN_EXTRACT_PATTERN "^([-0-9\\.]*)([a-z]+)(\\{[^\\}]*\\})?"

#define TOKEN_PATTERN_1 "^(-?)([0-9]+)\\.([0-9]+)$"
#define TOKEN_PATTERN_2 "^(-?)([0-9]+)$"
#define TOKEN_PATTERN_3 "^.([0-9]+)$"
#define TOKEN_PATTERN_4 "^\\{([^\\}]*)\\}$"
#define TOKEN_PATTERN_5 "^[-0-9\\.]*[a-z]+(\\{[^\\}]*\\})?"

// forward references
class QoreLoggerLayoutPattern;
class QoreLoggerEvent;

class QoreLoggerPattern : public AbstractPrivateData {
public:
    //! Returns the Qore values that the private data holds, for the value-aware registration checks (qore#7848)
    /** Takes the lock of the pattern (m), which no thread holds for long (qore#8061)

        @return a new list of the values (referenced), or nullptr if it cannot be made (no memory)
    */
    DLLLOCAL QoreListNode* getValuesForCheck();

    DLLLOCAL QoreLoggerPattern(QoreObject* self) : self(self) {
    }

    //! Creates the private data of a copy of a pattern
    DLLLOCAL QoreLoggerPattern(QoreObject* self, const QoreLoggerPattern& old) : self(self) {
        AutoLocker al(old.m);
        // neither is changed after it is set: setPattern() sets new ones
        parsedPattern = old.parsedPattern ? old.parsedPattern->listRefSelf() : nullptr;
        origPattern = old.origPattern ? old.origPattern->stringRefSelf() : nullptr;
    }

    DLLLOCAL virtual ~QoreLoggerPattern() {
    }

    DLLLOCAL int setPattern(const QoreStringNode* pattern, ExceptionSink* xsink);

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) {
        if (ROdereference()) {
            if (parsedPattern) {
                parsedPattern->deref(xsink);
            }
            delete this;
        }
    }

    DLLLOCAL QoreStringNode* getPattern() const {
        {
            AutoLocker al(m);
            if (origPattern) {
                return origPattern->stringRefSelf();
            }
        }
        return new QoreStringNode();
    }

    DLLLOCAL QoreListNode* getParsedPattern() const {
        {
            AutoLocker al(m);
            if (parsedPattern) {
                return parsedPattern->listRefSelf();
            }
        }
        return new QoreListNode(autoTypeInfo);
    }

    DLLLOCAL QoreStringNode* format(const QoreValue data, const QoreLoggerLayoutPattern* llp, ExceptionSink* xsink)
            const;

    //! Formats the pattern
    /** @param appender_view see QoreLoggerLayoutPattern::resolveField(); nullptr if Qore code formats
    */
    DLLLOCAL QoreStringNode* format(ExceptionSink* xsink, const QoreLoggerLayoutPattern* llp, const QoreValue data,
            const QoreObject* event, QoreLoggerEvent* e, const QoreLocationReceiverView* appender_view = nullptr)
            const;

protected:
    //! parsed pattern; list elements may be strings or hashes
    QoreListNode* parsedPattern = nullptr;

    //! The lock of the pattern: \c parsedPattern and \c origPattern, which the visitor of the registration walks
    //! reads (qore#8061)
    /** Innermost: taken only to change or reference them; no Qore code runs, nothing is freed and no other lock is
        taken with it held.  format() formats the pattern that it references when it starts, so that code that it calls
        (a resolveField() override) can set the pattern meanwhile.  Unlike the other logger classes, setPattern() writes
        no internal member and marks nothing: the pattern holds plain data only (strings, numbers and hashes of them),
        which the registration walk needs no mark for
    */
    mutable QoreThreadLock m;

#ifdef DEBUG
public:
    //! Makes getValuesForCheck() say that the values cannot be read now (tests, qore#8061)
    QoreLoggerDbgValuesBusy dbg_values_busy;
protected:
#endif


    //! The QoreObject this private data is associated with
    QoreObject* self;

    DLLLOCAL QoreValue callResolveField(const QoreLoggerLayoutPattern* llp, const QoreObject* event,
            QoreLoggerEvent* ev, const QoreValue& data, const QoreStringNode* key, const QoreStringNode* option,
            const QoreLocationReceiverView* appender_view, ExceptionSink* xsink) const;

private:
    //! pattern
    SimpleRefHolder<QoreStringNode> origPattern;

    //! Token extraction regexes
    static QoreRegexInterface& te;
    static QoreRegexInterface& t1;
    static QoreRegexInterface& t2;
    static QoreRegexInterface& t3;
    static QoreRegexInterface& t4;
    static QoreRegexSubstInterface& t5;
};

//! the private data visitor of the class (qore#7848)
DLLLOCAL QoreListNode* qore_logger_pattern_check_values(AbstractPrivateData* pd);

#endif
