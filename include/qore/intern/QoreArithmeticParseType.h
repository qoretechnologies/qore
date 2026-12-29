/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreArithmeticParseType.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QOREARITHMETICPARSETYPE_H
#define _QORE_INTERN_QOREARITHMETICPARSETYPE_H

//! the binary arithmetic operators whose parse result type qore_arith_parse_result_type() gives
enum class QoreArithParseOp {
    Plus,
    Minus,
    Multiply,
    Divide,
};

//! the kind of result of qore_arith_parse_result_type()
enum class QoreArithParseResult {
    //! every combination of the values that the operand types allow gives a scalar value or no value
    Scalar,
    //! some combination gives a list, a hash or an object: when each operand has one value type, the operator's own
    //! rules give the container type more precisely (ex: its element type)
    Container,
    //! some combination gives a value without a parse type here (a buffer, SQL NULL): the result type is not known
    Untyped,
};

//! Returns the type of the container that an operator gives at runtime for operand values of the given value types,
//! or nullptr if it is not known more precisely than the base type of the container
/** @param lt the value type of the left operand
    @param lti the member of the type of the left operand that gives values of type \a lt (ex: \c hash<X>), or
    nullptr if it is not known more precisely than the value type
    @param rt the value type of the right operand
    @param rti the member of the type of the right operand that gives values of type \a rt, or nullptr
*/
typedef const QoreTypeInfo* (*qore_arith_container_rule_t)(qore_type_t lt, const QoreTypeInfo* lti, qore_type_t rt,
        const QoreTypeInfo* rti);

//! Returns the parse result type of a binary arithmetic operator from the runtime result of every combination of the
//! values that the operand types allow (qore#5663)
/** An operand type that is not known allows a value of any type.  The result type is the union of the results (or
    one type, or-nothing if a combination gives no value).

    @param op the operator
    @param lti the type of the left operand
    @param rti the type of the right operand
    @param result the result type, unless QoreArithParseResult::Untyped is returned
    @param single true on return if each operand has one value type (NOTHING counts as a value type)
    @param container_rule if not nullptr, gives the type of a container result of a combination of members of the
    operand types more precisely than the base type of the container (ex: \c hash<X> for an operand of type
    <tt>*hash<X></tt>), so that a container type is kept when an operand can also have other values
*/
DLLLOCAL QoreArithParseResult qore_arith_parse_result_type(QoreArithParseOp op, const QoreTypeInfo* lti,
        const QoreTypeInfo* rti, const QoreTypeInfo*& result, bool& single,
        qore_arith_container_rule_t container_rule = nullptr);

//! Returns true if the container type that an operator's own rules give (\a rule_ti) has the base type of the result
//! that qore_arith_parse_result_type() computes (\a arith_ti): a list, a hash or an object
/** The rules of an operator for operands of one value type each give a container type more precisely (ex: its element
    type), but some do not give the value that the operator returns (ex: \c nothing for <tt>bool + hash</tt>)
*/
DLLLOCAL bool qore_arith_container_rule_matches(const QoreTypeInfo* rule_ti, const QoreTypeInfo* arith_ti);

//! Returns true if \a v is a variable or a member, which can have no value whatever its declared type
/** A variable that is not assigned, a class member, a static class variable, and a member of a hash or hashdecl have no
    value until they are assigned one; a hash literal takes the type of such a value when the code runs
    (QoreParseHashNode.cpp)

    @param v the expression, before or after its parse initialization
*/
DLLLOCAL bool qore_parse_hash_literal_value_may_be_nothing(const QoreValue& v);

//! Returns true if the operator +, - or * can give no value although its result type does not accept NOTHING
/** The operators give no value only for two operands without a value.  Their result type accepts that if the types of
    both operands do; an operand such as foldl over an empty list can have no value although its type does not show it
    (QoreOperatorNode::mayGiveNothing()), and with such an operand the other one can be a variable or a member that has
    no value (qore_parse_hash_literal_value_may_be_nothing()).  Without such an operand the result type is as declared.

    @param left the left operand after its parse initialization
    @param lti the type of the left operand
    @param right the right operand after its parse initialization
    @param rti the type of the right operand
*/
DLLLOCAL bool qore_arith_may_give_nothing(const QoreValue& left, const QoreTypeInfo* lti, const QoreValue& right,
        const QoreTypeInfo* rti);

#endif
