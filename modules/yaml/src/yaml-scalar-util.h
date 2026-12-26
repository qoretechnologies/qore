/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    yaml-scalar-util.h

    Shared scalar parsing utilities for YAML module

    Qore Programming Language

    Copyright 2003 - 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#ifndef _QORE_YAML_SCALAR_UTIL_H
#define _QORE_YAML_SCALAR_UTIL_H

#include <qore/Qore.h>
#include <yaml.h>

// Forward declarations
DLLLOCAL extern const char* QORE_YAML_DURATION_TAG;
DLLLOCAL extern const char* QORE_YAML_NUMBER_TAG;
DLLLOCAL extern const char* QORE_YAML_SQLNULL_TAG;

struct YamlParseLimits;

//! The size of the text of an arbitrary-precision number, as counted for \c max_alias_bytes
struct YamlNumberText {
    //! the larger of the length of the scalar with the zeros of its exponent and the decimal digits of its precision
    uint64_t bytes = 0;
    //! the part of \a bytes that the scalar itself does not account for; 0 for numbers written out in digits
    uint64_t extra = 0;
};

//! Parses the scalar of the given event; used by all YAML readers
/** @param event the scalar event
    @param favor_string if true, a scalar without a tag is a string (mapping keys)
    @param limits the schema and the limit of the exponent of arbitrary-precision numbers
    @param number_text set to the size of the text of the number if the scalar is an arbitrary-precision number, and
    to 0 otherwise
    @param xsink exception sink for error reporting

    A tagged scalar has the type of its tag; other scalars are resolved with the YAML 1.2 core schema, if set in
    \a limits (only plain scalars, and only to null, booleans, integers (decimal, \c 0o octal and \c 0x hexadecimal),
    and floats (including <tt>.inf</tt> and <tt>.nan</tt>)), as JSON-compatible documents such as OpenAPI
    descriptions need it, or otherwise with %Qore's extended types

    @return the parsed value, or nothing on error
*/
DLLLOCAL QoreValue yaml_parse_scalar(const yaml_event_t& event, bool favor_string, const YamlParseLimits& limits,
        YamlNumberText& number_text, ExceptionSink* xsink);

//! Formats a finite float exactly and as readably as possible
/** The value is written with 15, 16, or 17 significant digits, whichever is the fewest that parse back to the same
    value; as \c %g drops trailing zeros, a value such as \c 99.99 is written as such.  An integral value gets a
    \c ".0" suffix, so that it is parsed back as a float

    @param out the string to set
    @param f the value; must be finite
*/
DLLLOCAL void yaml_format_finite_float(QoreString& out, double f);

//! Quoted and explicitly string-tagged keys named << are literal keys.
inline bool yaml_is_merge_key(const yaml_event_t& event) {
    if (event.type != YAML_SCALAR_EVENT || event.data.scalar.length != 2
            || memcmp(event.data.scalar.value, "<<", 2)) {
        return false;
    }
    if (event.data.scalar.tag) {
        return !strcmp(reinterpret_cast<const char*>(event.data.scalar.tag), "tag:yaml.org,2002:merge");
    }
    return event.data.scalar.style == YAML_PLAIN_SCALAR_STYLE;
}

//! Returns true when a plain mapping key could be read as a non-string by YAML 1.1 or 1.2 readers.
DLLLOCAL bool yaml_key_needs_quotes(const char* key, size_t len, ExceptionSink* xsink);

//! Check if a value looks like an ISO 8601 absolute date/time
/** @param len the length of the value
    @param val the value string
    @param quoted true if the value was quoted in the YAML source
    @return true if the value appears to be an absolute date/time
*/
DLLLOCAL bool yaml_check_absolute_date(size_t len, const char* val, bool quoted = false);

//! Check if a plain scalar has only the text of an ISO 8601 duration: a "P" followed by digits, signs, decimal signs,
//! the separators of the alternative format and the upper-case designators (and the Qore designator "u")
/** @param val the value string
    @param len the length of the value in bytes
    @param xsink exception sink for cancellation
    @return true if the value can be a duration; yaml_resolve_duration() reads it
*/
DLLLOCAL bool yaml_check_duration(const char* val, size_t len, ExceptionSink* xsink);

//! Returns the duration of a plain scalar if it is an ISO 8601 duration as Qore's date() reads one, otherwise nullptr
/** The rule is date()'s: the format with designators (PnYnMnWnDTnHnMnS, in order, with a fraction only on the last
    component) and the alternative format (PYYYY-MM-DDThh:mm:ss, PYYYYMMDDThhmmss)

    @param val the value string
    @param len the length of the value in bytes
    @param xsink exception sink for cancellation
*/
DLLLOCAL DateTimeNode* yaml_resolve_duration(const char* val, size_t len, ExceptionSink* xsink);

//! Parse an ISO 8601 absolute date/time value
/** @param val the date/time string
    @param len the length of the string
    @param xsink exception sink for error reporting
    @return the parsed DateTimeNode
*/
DLLLOCAL DateTimeNode* yaml_parse_absolute_date(const char* val, size_t len, ExceptionSink* xsink);

//! Parses an ISO 8601 duration; raises an exception and returns nullptr if Qore cannot read it
/** @param val the duration string
    @param len the length of the duration string in bytes
    @param xsink exception sink for error reporting
    @return the parsed DateTimeNode (relative), or nullptr on error
*/
DLLLOCAL DateTimeNode* yaml_parse_duration(const char* val, size_t len, ExceptionSink* xsink);

//! Try to parse a value as a number (int, float, or arbitrary precision)
/** Uses locale-independent parsing.
    @param val the value string
    @param len the length of the string
    @param no_simple_numeric if true, don't return simple int/float, only number
    @param max_number_exponent the maximum exponent of an arbitrary-precision number (0 = unlimited)
    @param number_text set to the size of the text of an arbitrary-precision number
    @param xsink exception sink for cancellation and limits
    @return the parsed number, or nothing if not a valid number
*/
DLLLOCAL QoreValue yaml_try_parse_number(const char* val, size_t len, bool no_simple_numeric,
        uint64_t max_number_exponent, YamlNumberText& number_text, ExceptionSink* xsink);

//! Parse a float value with locale-independent handling
/** Handles YAML .inf / .nan spellings and Qore @inf@ / @nan@ special values.
    Finite values must have a decimal mantissa and optional exponent with digits in each.
    @param val the value string
    @param len the length of the string
    @param xsink exception sink for invalid float values
    @return the parsed double value
*/
DLLLOCAL double yaml_parse_float(const char* val, size_t len, ExceptionSink* xsink);

//! Parse an arbitrary-precision number value
/** Handles precision suffix in format: value{precision}
    @param val the value string
    @param len the length of the string
    @param max_number_exponent the maximum exponent of the number (0 = unlimited)
    @param number_text set to the size of the text of the number
    @param xsink exception sink for errors, cancellation and limits
    @return the parsed QoreNumberNode
*/
DLLLOCAL QoreNumberNode* yaml_parse_number(const char* val, size_t len, uint64_t max_number_exponent,
        YamlNumberText& number_text, ExceptionSink* xsink);

#endif // _QORE_YAML_SCALAR_UTIL_H
