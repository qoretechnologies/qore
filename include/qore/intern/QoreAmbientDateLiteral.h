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

    const int year, month, day, hour, minute, second, us;
};

#endif
