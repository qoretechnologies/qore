/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    DataLineIterator.h

    Qore Programming Language

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_DATALINEITERATOR_H
#define _QORE_DATALINEITERATOR_H

#include <cerrno>
#include <cstring>

#include "qore/intern/StringInputStream.h"
#include "qore/intern/InputStreamLineIterator.h"

/**
 * @brief Private data for the Qore::DataLineIterator class.
 */
class DataLineIterator : public QoreIteratorBase, public QoreLineTerminatorSource {
public:
    DLLLOCAL DataLineIterator(ExceptionSink* xsink, const QoreStringNode* n_str,
            const QoreStringNode* n_eol = nullptr, bool n_trim = true) :
            str(n_str->stringRefSelf()),
            eol(n_eol ? n_eol->stringRefSelf() : nullptr),
            trim(n_trim) {
        doReset(xsink);
    }

    DLLLOCAL DataLineIterator(ExceptionSink* xsink, const DataLineIterator& old) :
            str(old.str->stringRefSelf()),
            eol(old.eol ? old.eol->stringRefSelf() : nullptr),
            trim(old.trim) {
        doReset(xsink);
    }

    DLLLOCAL ~DataLineIterator() {
    }

    DLLLOCAL bool next(ExceptionSink* xsink) {
        // an exception raised by the previous read: the iterator starts again here, with no exception pending
        // (qore#9542)
        if (reset_pending) {
            reset_pending = false;
            if (doReset(xsink)) {
                return false;
            }
        }
        ExceptionSink xs;
        bool validp = src->next(&xs);
        if (xs) {
            // the reader that raised it is not reused, and the iterator is not reset now: a reader created while an
            // exception is pending would be made from a convertor or an end-of-line marker that was not set up
            reset_pending = true;
            xsink->assimilate(xs);
            return false;
        }
        if (!validp) {
            doReset(xsink);
        }
        return validp;
    }

    DLLLOCAL int64 index() {
        // not pointing at a line after a read that raised an exception (qore#9542)
        return reset_pending ? 0 : src->index();
    }

    DLLLOCAL QoreStringNode* getValue() {
        return src->getValue();
    }

    DLLLOCAL const std::string& getRemovedLineTerminator() const override {
        return src ? src->getRemovedLineTerminator() : noLineTerminator();
    }

    DLLLOCAL bool valid() {
        return src->valid();
    }

    DLLLOCAL int checkValid(ExceptionSink* xsink) {
        return src->checkValid(xsink);
    }

    DLLLOCAL void reset(ExceptionSink* xsink) {
        if (reset_pending || src->valid()) {
            reset_pending = false;
            doReset(xsink);
        }
    }

    DLLLOCAL const QoreEncoding* getEncoding() {
        return src->getEncoding();
    }

    DLLLOCAL virtual void deref() override {
        if (ROdereference())
            delete this;
    }

    DLLLOCAL virtual const char* getName() const override { return "DataLineIterator"; }

    DLLLOCAL virtual const QoreTypeInfo* getElementType() const override {
        return stringTypeInfo;
    }

    // Native fast-path: next(xsink), getValue() takes no xsink and requires
    // checkValid() (matches the QPP's getValue/getLine methods).
    DLLLOCAL bool supportsNativeIteration() const override { return true; }

    DLLLOCAL bool nativeNext(ExceptionSink* xsink) override {
        if (check(xsink)) {
            return false;
        }
        return next(xsink);
    }

    DLLLOCAL QoreValue nativeGetValue(ExceptionSink* xsink) override {
        if (check(xsink)) {
            return QoreValue();
        }
        if (checkValid(xsink)) {
            return QoreValue();
        }
        return getValue();
    }

private:
    //! creates the reader of the string from its start
    /** @return -1 if an exception was raised, in which case the next call of next() tries again (qore#9542)
    */
    DLLLOCAL int doReset(ExceptionSink* xsink) {
        assert(!*xsink);
        // the lines of a string are not checked: the string has been checked or tagged when it was made
        if (!str->getEncoding()->isAsciiCompat()) {
            src = new InputStreamLineIterator(xsink, new EncodingConversionInputStream(new StringInputStream(*str),
                str->getEncoding(), QCS_UTF8, xsink), QCS_UTF8, *eol, trim, DefaultStreamBufferSize,
                qore_encoding_errors_t::KEEP);
        } else {
            src = new InputStreamLineIterator(xsink, new StringInputStream(*str), str->getEncoding(), *eol, trim,
                DefaultStreamBufferSize, qore_encoding_errors_t::KEEP);
        }
        if (*xsink) {
            reset_pending = true;
            return -1;
        }
        return 0;
    }

private:
    SimpleRefHolder<InputStreamLineIterator> src;
    SimpleRefHolder<QoreStringNode> str;
    SimpleRefHolder<QoreStringNode> eol;
    bool trim;
    //! true if the reader raised an exception or could not be created: next() and reset() create it again
    bool reset_pending = false;
};

#endif // _QORE_DATALINEITERATOR_H
