/*
    DateTimeNode.cpp

    DateTimeNode Class Definition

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

#include <qore/Qore.h>
#include "qore/intern/QoreAmbientDateLiteral.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/qore_date_private.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"

DateTimeNode::DateTimeNode(qore_date_private* n_priv) : SimpleValueQoreNode(NT_DATE), DateTime(n_priv) {
}

DateTimeNode::DateTimeNode(bool r) : SimpleValueQoreNode(NT_DATE), DateTime(r) {
}

DateTimeNode::DateTimeNode(const AbstractQoreZoneInfo* zone, const QoreValue v)
        : SimpleValueQoreNode(NT_DATE), DateTime(zone, v) {
}

DateTimeNode::DateTimeNode(const QoreValue v) : SimpleValueQoreNode(NT_DATE), DateTime(v) {
}

DateTimeNode::DateTimeNode(int y, int mo, int d, int h, int mi, int s, short ms, bool r)
        : SimpleValueQoreNode(NT_DATE), DateTime(y, mo, d, h, mi, s, ms, r) {
}

DateTimeNode::DateTimeNode(int64 seconds) : SimpleValueQoreNode(NT_DATE), DateTime(seconds) {
}

DateTimeNode::DateTimeNode(int64 seconds, int ms) : SimpleValueQoreNode(NT_DATE), DateTime(seconds, ms) {
}

DateTimeNode::DateTimeNode(const char* date) : SimpleValueQoreNode(NT_DATE), DateTime(date) {
}

DateTimeNode::DateTimeNode(const char* date, ExceptionSink* xsink) : SimpleValueQoreNode(NT_DATE),
        DateTime(date, xsink) {
}

DateTimeNode::DateTimeNode(const AbstractQoreZoneInfo* zone, const char* date) : SimpleValueQoreNode(NT_DATE),
        DateTime(zone, date) {
}

DateTimeNode::DateTimeNode(const AbstractQoreZoneInfo* zone, const char* date, ExceptionSink* xsink)
        : SimpleValueQoreNode(NT_DATE), DateTime(false) {
    priv->setAbsoluteDate(date, zone, xsink);
}

DateTimeNode::DateTimeNode(struct tm* tms) : SimpleValueQoreNode(NT_DATE), DateTime(tms) {
}

DateTimeNode::DateTimeNode(const DateTime& dt) : SimpleValueQoreNode(NT_DATE), DateTime(dt) {
}

DateTimeNode::DateTimeNode(const DateTimeNode& dt) : SimpleValueQoreNode(NT_DATE), DateTime(dt) {
}

DateTimeNode::~DateTimeNode() {
}

// get the value of the type in a string context (default implementation = del = false and returns NullString)
// if del is true, then the returned QoreString*  should be deleted, if false, then it must not be
// use the QoreStringValueHelper class (defined in QoreStringNode.h) instead of using this function directly
QoreString* DateTimeNode::getStringRepresentation(bool& del) const {
    del = true;
    return new QoreString(this);
}

// concatenate string representation to a QoreString (no action for complex types = default implementation)
void DateTimeNode::getStringRepresentation(QoreString& str) const {
    str.concat(this);
}

// if del is true, then the returned DateTime*  should be deleted, if false, then it should not
DateTime* DateTimeNode::getDateTimeRepresentation(bool& del) const {
    del = false;
    return const_cast<DateTimeNode*>(this);
}

// assign date representation to a DateTime (no action for complex types = default implementation)
void DateTimeNode::getDateTimeRepresentation(DateTime& dt) const {
    dt.setDate(*this);
}

bool DateTimeNode::getAsBoolImpl() const {
    // always the same logic with or without perl-style boolean evaluation
    return hasValue();
}

int DateTimeNode::getAsIntImpl() const {
    return (int)getEpochSeconds();
}

int64 DateTimeNode::getAsBigIntImpl() const {
    return getEpochSeconds();
}

double DateTimeNode::getAsFloatImpl() const {
    return (double)getEpochSeconds();
}

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// if del is true, then the returned QoreString*  should be deleted, if false, then it must not be
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using this function directly
QoreString* DateTimeNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* str = new QoreString;
    getAsString(*str, foff, xsink);
    return str;
}

int DateTimeNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    // with the YAML format offsets ("%y" and "%Y"), absolute date/time values are rendered so that they can be
    // parsed as YAML timestamps
    priv->getAsString(str, q_yaml_format(foff));
    return 0;
}

AbstractQoreNode* DateTimeNode::realCopy() const {
    return new DateTimeNode(*this);
}

bool DateTimeNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    DateTimeValueHelper date(v);
    return isEqual(*date);
}

bool DateTimeNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const DateTimeNode* date = dynamic_cast<const DateTimeNode*>(v);
    if (!date)
        return false;

    return isEqual(date);
}

const char *DateTimeNode::getTypeName() const {
    return getStaticTypeName();
}

DateTimeNode* DateTimeNode::copy() const {
    return new DateTimeNode(*this);
}

// the unchecked (deprecated) functions below saturate a result out of range: they call the checked implementation
// with no exception sink (qore#6103)
DateTimeNode* DateTimeNode::add(const DateTime* dt) const {
    assert(dt);
    if (!dt->hasValue()) {
        return refSelf();
    }
    DateTimeNode* rv = new DateTimeNode(isRelative() ? *dt : *this);
    rv->priv->add(isRelative() ? *priv : *dt->priv, nullptr);
    return rv;
}

DateTimeNode* DateTimeNode::add(const DateTime& dt) const {
    if (!dt.hasValue()) {
        return refSelf();
    }
    DateTimeNode* rv = new DateTimeNode(isRelative() ? dt : *this);
    rv->priv->add(isRelative() ? *priv : *dt.priv, nullptr);
    return rv;
}

DateTimeNode* DateTimeNode::add(const DateTime& dt, ExceptionSink* xsink) const {
    if (!dt.hasValue()) {
        return refSelf();
    }
    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode(isRelative() ? dt : *this));
    if (rv->priv->add(isRelative() ? *priv : *dt.priv, xsink) && xsink) {
        return nullptr;
    }
    return rv.release();
}

DateTimeNode* DateTimeNode::refSelf() const {
    ref();
    return const_cast<DateTimeNode*>(this);
}

DateTimeNode* DateTimeNode::subtractBy(const DateTime* dt) const {
    assert(dt);
    if (!dt->hasValue() && dt->isRelative()) {
        return refSelf();
    }

    DateTimeNode* rv = new DateTimeNode(*this);
    rv->priv->subtractBy(*dt->priv, nullptr);
    return rv;
}

DateTimeNode* DateTimeNode::subtractBy(const DateTime& dt) const {
    if (!dt.hasValue() && dt.isRelative()) {
        return refSelf();
    }

    DateTimeNode* rv = new DateTimeNode(*this);
    rv->priv->subtractBy(*dt.priv, nullptr);
    return rv;
}

DateTimeNode* DateTimeNode::subtractBy(const DateTime& dt, ExceptionSink* xsink) const {
    if (!dt.hasValue() && dt.isRelative()) {
        return refSelf();
    }

    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode(*this));
    if (rv->priv->subtractBy(*dt.priv, xsink) && xsink) {
        return nullptr;
    }
    return rv.release();
}

// note that ISO-8601 week days go from 1 - 7 = Mon - Sun
// a NULL return value means an exception was raised
// static method
DateTimeNode* DateTimeNode::getDateFromISOWeek(int year, int week, int day, ExceptionSink* xsink) {
    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode);
    if (qore_date_private::getDateFromISOWeek(*rv->priv, year, week, day, xsink))
        return nullptr;
    return rv.release();
}

DateTimeNode* DateTimeNode::unaryMinus() const {
    DateTimeNode* rv = new DateTimeNode(*this);
    rv->priv->unaryMinus(nullptr);
    return rv;
}

DateTimeNode* DateTimeNode::unaryMinus(ExceptionSink* xsink) const {
    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode(*this));
    if (rv->priv->unaryMinus(xsink) && xsink) {
        return nullptr;
    }
    return rv.release();
}

DateTimeNode* DateTimeNode::makeNow(const AbstractQoreZoneInfo* zone) {
    int us;
    int64 seconds = q_epoch_us(us);
    return makeAbsolute(zone, seconds, us);
}

DateTimeNode* DateTimeNode::makeAbsolute(const AbstractQoreZoneInfo* z, int y, int mo, int d, int h, int mi, int s,
        int u) {
    return new DateTimeNode(new qore_date_private(z, y, mo, d, h, mi, s, u));
}

DateTimeNode* DateTimeNode::makeAbsolute(const AbstractQoreZoneInfo* z, int y, int mo, int d, int h, int mi, int s,
        int u, ExceptionSink* xsink) {
    return new DateTimeNode(new qore_date_private(z, y, mo, d, h, mi, s, u, xsink));
}

DateTimeNode* DateTimeNode::makeAbsolute(const AbstractQoreZoneInfo* zone, int64 seconds, int us) {
    return new DateTimeNode(new qore_date_private(zone, seconds, us));
}

DateTimeNode* DateTimeNode::makeAbsoluteLocal(const AbstractQoreZoneInfo* zone, int64 seconds, int us) {
    DateTimeNode* rv = new DateTimeNode(new qore_date_private);
    rv->priv->setLocalDate(zone, seconds, us);
    return rv;
}

DateTimeNode* DateTimeNode::makeRelative(int y, int mo, int d, int h, int mi, int s, int u) {
    return new DateTimeNode(new qore_date_private(y, mo, d, h, mi, s, u, true));
}

DateTimeNode* DateTimeNode::makeRelativeUnnormalized(int y, int mo, int d, int h, int mi, int s, int u) {
    DateTimeNode* rv = new DateTimeNode(true);
    rv->priv->setRelativeDateUnnormalized(y, mo, d, h, mi, s, u);
    return rv;
}

DateTimeNode* DateTimeNode::makeRelativeFromSeconds(int64 s, int u) {
    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode(true));
    rv->priv->setRelativeDateSeconds(s, u, nullptr);
    return rv.release();
}

DateTimeNode* DateTimeNode::makeRelativeFromSeconds(int64 s, int u, ExceptionSink* xsink) {
    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode(true));
    if (rv->priv->setRelativeDateSeconds(s, u, xsink) && xsink) {
        return nullptr;
    }
    return rv.release();
}

thread_local constinit unsigned qore_parse_ambient_date_literals = 0;

int DateTimeNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    // a date value in the code, such as a literal, has the type of its subtype, so that a relative date given where
    // an absolute one is required, or the reverse, is a parse error (issue #5722)
    parse_context.typeInfo = isRelative() ? dateRelativeTypeInfo : dateAbsoluteTypeInfo;
    return 0;
}

DateTimeValueHelper::DateTimeValueHelper(const AbstractQoreNode* n) {
    // optimization without virtual function call for most common case
    if (n) {
        if (n->getType() == NT_DATE) {
            dt = reinterpret_cast<const DateTimeNode*>(n);
            del = false;
        } else
            dt = n->getDateTimeRepresentation(del);
    } else {
        dt = ZeroDate;
        del = false;
    }
}

DateTimeValueHelper::DateTimeValueHelper(const QoreValue& n) : DateTimeValueHelper(n, nullptr) {
}

DateTimeValueHelper::DateTimeValueHelper(const QoreValue& n, ExceptionSink* xsink) {
    if (!n.isNullOrNothing()) {
        qore_type_t t = n.getType();
        if (t == NT_BOOLEAN) {
            dt = DateTime::makeRelativeFromSeconds(n.getAsBool() ? 1 : 0, 0, xsink);
            del = true;
            return;
        } else if (t == NT_INT || t == NT_FLOAT) {
            // a number of seconds; with no exception sink, a value out of range is saturated (qore#6103)
            int64 seconds;
            int us = 0;
            int code = QDO_NONE;
            if (t == NT_INT) {
                seconds = n.getAsBigInt();
            } else {
                double f = n.getAsFloat();
                code = qore_split_float_seconds(f, seconds, us);
                if (code == QDO_HOURS) {
                    // saturated
                    seconds = f > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
                    us = 0;
                    code = QDO_NONE;
                    if (xsink) {
                        qore_date_private::raiseOverflow(QDO_HOURS, "conversion to a relative date", xsink);
                        dt = ZeroDate;
                        del = false;
                        return;
                    }
                } else if (code == QDO_NOT_FINITE) {
                    qore_date_private::raiseOverflow(code, "conversion to a relative date", xsink);
                    dt = ZeroDate;
                    del = false;
                    return;
                }
            }
            dt = DateTime::makeRelativeFromSeconds(seconds, us, xsink);
            if (!dt) {
                dt = ZeroDate;
                del = false;
                return;
            }
            del = true;
            return;
        } else if (t == NT_STRING) {
            // a short string is not a node; the helper provides one
            QoreStringNodeValueHelper str(n);
            dt = str->getDateTimeRepresentation(del);
            return;
        } else if (n.hasNode()) {
            dt = n.getInternalNode()->getDateTimeRepresentation(del);
            return;
        }
    }
    dt = ZeroDate;
    del = false;
}

DateTimeValueHelper::~DateTimeValueHelper() {
    if (del)
        delete const_cast<DateTime*>(dt);
}

DateTimeNodeValueHelper::DateTimeNodeValueHelper(const AbstractQoreNode* n, ExceptionSink* xsink) : dt(0), del(false) {
    if (!n) {
        dt = ZeroDate;
        del = false;
        return;
    }

    qore_type_t t = n->getType();

    // optmization without virtual function call for most common case
    if (t == NT_DATE) {
        dt = const_cast<DateTimeNode*>(reinterpret_cast<const DateTimeNode*>(n));
        del = false;
        return;
    }

    // special logic for strings to verify that the input data represents a valid date
    if (t == NT_STRING) {
        del = true;
        // note: safe; n is a node pointer, not a value: an inline short string has no node
        QoreAsciiCompatStringHelper str(*reinterpret_cast<const QoreStringNode*>(n));
        dt = new DateTimeNode(str.c_str(), xsink);
        return;
    }

    dt = new DateTimeNode;
    n->getDateTimeRepresentation(*dt);
    del = true;
}

DateTimeNodeValueHelper::DateTimeNodeValueHelper(const QoreValue& n) {
    if (!n.isNullOrNothing()) {
        qore_type_t t = n.getType();
        if (t == NT_BOOLEAN) {
            dt = DateTimeNode::makeRelativeFromSeconds(n.getAsBool() ? 1 : 0, 0, nullptr);
            del = true;
            return;
        } else if (t == NT_INT) {
            // with no exception sink, a value out of range is saturated (qore#6103)
            dt = DateTimeNode::makeRelativeFromSeconds(n.getAsBigInt(), 0, nullptr);
            del = true;
            return;
        } else if (t == NT_FLOAT) {
            double f = n.getAsFloat();
            int64 seconds;
            int us;
            int code = qore_split_float_seconds(f, seconds, us);
            if (code == QDO_HOURS) {
                seconds = f > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
                us = 0;
            } else if (code == QDO_NOT_FINITE) {
                seconds = 0;
                us = 0;
            }
            dt = DateTimeNode::makeRelativeFromSeconds(seconds, us, nullptr);
            del = true;
            return;
        } else if (t == NT_STRING) {
            // a short string is not a node; the helper provides one
            QoreStringNodeValueHelper str(n);
            del = true;
            dt = new DateTimeNode;
            str->getDateTimeRepresentation(*dt);
            return;
        } else if (n.hasNode()) {
            del = true;
            dt = new DateTimeNode;
            n.getInternalNode()->getDateTimeRepresentation(*dt);
            return;
        }
    }
    dt = ZeroDate;
    del = false;
}
