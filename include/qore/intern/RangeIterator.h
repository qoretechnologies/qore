/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    RangeIterator.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies s r.o.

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

#ifndef _QORE_RANGEITERATOR_H

#define _QORE_RANGEITERATOR_H

extern QoreClass* QC_RANGEITERATOR;

// the c++ object. See QC_RangeIterator.qpp for docs.
class RangeIterator : public QoreIteratorBase {
private:
    int64 m_start;
    int64 m_step;

    //! the index of the last element, if the range has any (see m_empty)
    /** The indices and the values are computed as unsigned, where an overflow is defined, so a range can end at the
        smallest or the largest integer, and a step can pass it (qore#8330)
    */
    uint64_t m_last = 0;
    //! the index of the current element, if m_valid
    uint64_t m_position = 0;

    bool m_increasing;
    //! true if the range has no elements
    bool m_empty = true;
    bool m_valid;

    QoreValue val{};

public:
    DLLLOCAL RangeIterator(int64 start, int64 stop, int64 step, const QoreValue v, ExceptionSink* xsink)
        : RangeIterator(start, stop, step, v, qore_get_native_semantic_policy().brokenRange(), xsink) {
    }

    //! Creates the iterator of the range from \a start to \a stop
    /** @param inclusive true if \a stop is an element of the range (the range operator \c .., and range() and
        xrange() with %broken-range: issue #4031), false if the range ends before it
    */
    DLLLOCAL RangeIterator(int64 start, int64 stop, int64 step, const QoreValue v, bool inclusive,
            ExceptionSink* xsink)
        : QoreIteratorBase(),
            m_start(start),
            m_step(step),
            m_increasing(start < stop),
            m_valid(false),
            val((!v.isNothing() && step >= 0) ? v.refSelf() : QoreValue()) {
        if (step < 1) {
            xsink->raiseException("RANGEITERATOR-ERROR", "Value of the 'step' argument has to be greater than 0 " \
                "(value passed: " QLLD ")", step);
            return;
        }
        // the distance from the start to the end
        uint64_t span = m_increasing ? static_cast<uint64_t>(stop) - static_cast<uint64_t>(start)
            : static_cast<uint64_t>(start) - static_cast<uint64_t>(stop);
        if (inclusive) {
            m_last = span / static_cast<uint64_t>(step);
            m_empty = false;
        } else if (span) {
            m_last = (span - 1) / static_cast<uint64_t>(step);
            m_empty = false;
        }
    }

    DLLLOCAL RangeIterator(const RangeIterator& old)
        : m_start(old.m_start), m_step(old.m_step), m_last(old.m_last), m_position(old.m_position),
            m_increasing(old.m_increasing), m_empty(old.m_empty), m_valid(old.m_valid), val(old.val.refSelf()) {
    }

    DLLLOCAL virtual ~RangeIterator() {
        assert(!val.hasNode());
    }

    DLLLOCAL void destructor(ExceptionSink* xsink) {
        val.discard(xsink);
    }

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            val.discard(xsink);
            delete this;
        }
    }

    DLLLOCAL bool next() {
        if (!m_valid) {
            // the first element, also after the end, where the iterator starts again
            m_position = 0;
            m_valid = !m_empty;
        } else if (m_position == m_last) {
            m_valid = false;
        } else {
            ++m_position;
        }
        return m_valid;
    }

    DLLLOCAL bool valid() const {
        return m_valid;
    }

    DLLLOCAL QoreValue getValue(ExceptionSink *xsink) {
        if (!m_valid) {
            xsink->raiseException("INVALID-ITERATOR", "the %s is not pointing at a valid element; make sure " \
                "%s::next() returns True before calling this method", getName(), getName());
            return QoreValue();
        }

        int64 rv = calculateCurrent();
        return !val.isNothing() ? val.refSelf() : QoreValue(rv);
    }

    DLLLOCAL void reset() {
        m_valid = false;
    }

    DLLLOCAL virtual const char* getName() const override { return "RangeIterator"; }

    DLLLOCAL virtual const QoreTypeInfo* getElementType() const override {
        return val.isNothing() ? bigIntTypeInfo : val.getTypeInfo();
    }

    //! returns the Qore value held by the iterator (if any) for the sandbox trusted-value check
    DLLLOCAL QoreListNode* getValuesForCheck() const {
        ExceptionSink xs;
        ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
        try {
            ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
            if (!val.isNothing()) {
                rv->push(val.refSelf(), nullptr);
            }
            return rv.release();
        } catch (std::bad_alloc&) {
            return nullptr;
        }
    }

    // Native fast-path: bypasses Qore method dispatch when driven through
    // map/select/foldl/foreach.  See QORE_NATIVE_FAST_PATH_DEFAULT in
    // QoreIteratorBase.h for the macro expansion.
    QORE_NATIVE_FAST_PATH_DEFAULT()

private:
    DLLLOCAL int64 calculateCurrent() const {
        uint64_t offset = m_position * static_cast<uint64_t>(m_step);
        return static_cast<int64>(m_increasing ? static_cast<uint64_t>(m_start) + offset
            : static_cast<uint64_t>(m_start) - offset);
    }
};

DLLLOCAL inline QoreListNode* qore_range_iterator_check_values(AbstractPrivateData* pd) {
    return static_cast<RangeIterator*>(pd)->getValuesForCheck();
}

#endif // _QORE_RANGEITERATOR_H
