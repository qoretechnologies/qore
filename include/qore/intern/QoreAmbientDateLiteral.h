//--------------------------------------------------------------------*- C++ -*-
//
//  Qore Programming Language
//
//  Copyright (C) 2026 Qore Technologies, s.r.o.
//
//  Permission is hereby granted, free of charge, to any person obtaining a
//  copy of this software and associated documentation files (the "Software"),
//  to deal in the Software without restriction, including without limitation
//  the rights to use, copy, modify, merge, publish, distribute, sublicense,
//  and/or sell copies of the Software, and to permit persons to whom the
//  Software is furnished to do so, subject to the following conditions:
//
//  The above copyright notice and this permission notice shall be included in
//  all copies or substantial portions of the Software.
//
//  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//  DEALINGS IN THE SOFTWARE.
//
//------------------------------------------------------------------------------
///
/// \file
/// \brief A date literal whose time zone is supplied when the compiled module loads
///
//------------------------------------------------------------------------------
#ifndef QORE_AMBIENT_DATE_LITERAL_H
#define QORE_AMBIENT_DATE_LITERAL_H

// DateTimeNode.h and the public headers it includes need the declarations that Qore.h includes before them
#include <qore/Qore.h>

//! the count of the date literals without a zone that the parse initialization of the thread has met (see
//! QoreAmbientDateLiteral::parseInit()): code that parse-initializes an expression compares it before and after, to
//! find whether the expression has such a literal (qore#8045)
DLLLOCAL extern thread_local constinit unsigned qore_parse_ambient_date_literals;

//! counts the date literals without a zone that the parse initialization of one expression meets
/** Saves the count of the thread and starts it at zero; restores it when it goes out of scope, also when the parse
    initialization ends with an exception, so that the literals of one expression (ex: a case expression) are not
    counted for another one that encloses it or that the thread parses next (qore#8045)
*/
class QoreParseAmbientDateScope {
public:
    DLLLOCAL QoreParseAmbientDateScope() : saved(qore_parse_ambient_date_literals) {
        qore_parse_ambient_date_literals = 0;
    }

    DLLLOCAL ~QoreParseAmbientDateScope() {
        qore_parse_ambient_date_literals = saved;
    }

    QoreParseAmbientDateScope(const QoreParseAmbientDateScope&) = delete;
    QoreParseAmbientDateScope& operator=(const QoreParseAmbientDateScope&) = delete;

    //! returns true if the parse initialization in the scope met such a literal
    DLLLOCAL bool met() const {
        return qore_parse_ambient_date_literals != 0;
    }

private:
    unsigned saved;
};

// qcc keeps the civil fields as spelled, even when the compiler's zone has a DST gap at that time.
struct QoreAmbientDateLiteral final : DateTimeNode {
    QoreAmbientDateLiteral(const AbstractQoreZoneInfo* zone, int year, int month, int day, int hour, int minute,
            int second, int us) : DateTimeNode(false), year(year), month(month), day(day), hour(hour), minute(minute),
            second(second), us(us) {
        // Folding this literal in qcc would use the compiler's zone. Keep expressions containing it
        // for evaluation after the loader supplies the program's zone.
        value = false;
        setDate(zone, year, month, day, hour, minute, second, us);
    }

    //! counts the literal (qore_parse_ambient_date_literals), and gives it the type of a date as any date literal
    DLLLOCAL virtual int parseInit(QoreValue& val, QoreParseContext& parse_context) override {
        ++qore_parse_ambient_date_literals;
        return DateTimeNode::parseInit(val, parse_context);
    }

    const int year, month, day, hour, minute, second, us;
};

//! a date or time literal without a zone outside qcc (parsed from source or read from an AOT image): an absolute date
//! in the zone of the process that keeps the civil fields as spelled
/** The AOT reference text of a signature with it as a default value
    (AbstractFunctionSignature::getAOTSignatureText()) gives these fields and no zone, as for a QoreAmbientDateLiteral
    in qcc, so that a compiled call finds its variant by the same text in each process and zone, also when the zone of
    the process normalizes the time (a DST gap), and whether the provider is compiled or parsed from source
    (qore#9119)
*/
struct QoreResolvedAmbientDate final : DateTimeNode {
    QoreResolvedAmbientDate(const AbstractQoreZoneInfo* zone, int year, int month, int day, int hour, int minute,
            int second, int us) : year(year), month(month), day(day), hour(hour), minute(minute), second(second),
            us(us) {
        setDate(zone, year, month, day, hour, minute, second, us);
    }

    const int year, month, day, hour, minute, second, us;
};

#endif
