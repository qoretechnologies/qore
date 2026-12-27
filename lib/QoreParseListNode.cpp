/* -*- indent-tabs-mode: nil -*- */
/*
    QoreParseListNode.cpp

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
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/QoreTypeDeclPin.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreAmbientDateLiteral.h"

static bool qore_parse_list_literal_varref_may_be_nothing(const QoreValue& v) {
    if (v.getType() != NT_VARREF) {
        return false;
    }
    const VarRefNode* vr = v.get<const VarRefNode>();
    qore_var_t vt = vr->getType();
    if ((vt == VT_LOCAL || vt == VT_CLOSURE || vt == VT_LOCAL_TS) && vr->ref.id) {
        return true;
    }
    if ((vt == VT_GLOBAL || vt == VT_THREAD_LOCAL) && vr->ref.var) {
        return true;
    }
    return false;
}

void QoreParseListNode::finalizeBlock(int sline, int eline) {
    QoreProgramLocation tl(sline, eline);
    if (tl.getFile() == loc->getFile()
        && tl.getSource() == loc->getSource()
        && (sline != loc->start_line || eline != loc->end_line)) {
        loc = qore_program_private::get(*getProgram())->getLocation(*loc, sline, eline);
    }
}

int QoreParseListNode::parseInitIntern(bool& needs_eval, QoreParseContext& parse_context,
        bool preserve_varref_types) {
    assert(!needs_eval);
    // turn off "return value ignored" flag before performing parse init
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    // initialize value type vector
    vtypes.resize(values.size());

    // try to find a common value type, if any
    bool vcommon = false;

    int err = 0;

    // the element type of the list that this literal is stored in, if it is the value stored; never for the
    // arguments of a call (issue #5782)
    const QoreTypeInfo* target_elem_type = nullptr;
    if (!preserve_varref_types && parse_context.target_value == this) {
        target_elem_type = QoreTypeInfo::getReturnComplexListOrNothing(parse_context.target_type);
        if (!target_elem_type) {
            target_elem_type = QoreTypeInfo::getReturnComplexSoftListOrNothing(parse_context.target_type);
        }
    }

    // the date literals without a zone met before the elements: qcc keeps them for the zone of the process that runs
    // the code (QoreAmbientDateLiteral)
    unsigned ambient_dates = qore_parse_ambient_date_literals;

    for (size_t i = 0; i < values.size(); ++i) {
        bool typed_varref_may_be_nothing = qore_parse_list_literal_varref_may_be_nothing(values[i]);

        parse_context.typeInfo = nullptr;
        int e;
        {
            // the element is the value stored in the list that this literal is stored in, if any (issue #5782)
            QoreParseTargetHelper target(parse_context, values[i], target_elem_type);
            e = parse_init_value(values[i], parse_context);
        }
        vtypes[i] = parse_context.typeInfo;
        // a date of the other subtype than the element type of the list that the literal is stored in is a parse
        // error, as for an assignment (issue #5782)
        if (QoreTypeInfo::isDateSubtypeMismatch(target_elem_type, vtypes[i])) {
            parseException(*lvec[i], "PARSE-TYPE-ERROR", "element %zu (starting from 0) in the list is type '%s', "
                "but the list expects '%s'", i, QoreTypeInfo::getName(vtypes[i]),
                QoreTypeInfo::getName(target_elem_type));
            if (!e) {
                e = -1;
            }
        }
        typed_varref_may_be_nothing = typed_varref_may_be_nothing
            || qore_parse_list_literal_varref_may_be_nothing(values[i]);
        if (e && !err) {
            err = e;
        }

        // For list literals, clear variable-ref type info to avoid baking
        // declared or narrowed types into the constructed container. Function
        // call argument lists must keep declared types for overload resolution.
        if (!preserve_varref_types && vtypes[i] && typed_varref_may_be_nothing) {
            vtypes[i] = nullptr;
        }

        //printd(5, "QoreParseListNode::parseInitIntern() this: %p %d: vcommon: %d vt: %p '%s' vtype: %p '%s'\n",
        //  this, i, vcommon, vtypes[i], QoreTypeInfo::getName(vtypes[i]), vtype, QoreTypeInfo::getName(vtype));

        // the value type of the container is that of the run-time values: a date has no subtype then, while the
        // type of each value keeps it (call arguments are checked with it) (issue #5722)
        if (!i) {
            if (vtypes[0] && vtypes[0] != anyTypeInfo) {
                vtype = QoreTypeInfo::getRuntimeValueType(vtypes[0]);
                vcommon = true;
            }
        } else if (vcommon) {
            const QoreTypeInfo* vt = QoreTypeInfo::getRuntimeValueType(vtypes[i]);
            // the common type of a type parameter and another type is not known before the type parameter is
            // substituted (QoreTypeInfo::matchCommonType() would treat the type parameter as NOTHING and give the
            // or-nothing type of the other type): the container's value type is then auto (qore#6000)
            if (vt != vtype && (qore_type_contains_type_parameter(vtype) || qore_type_contains_type_parameter(vt))) {
                vtype = nullptr;
                vcommon = false;
            } else if (!QoreTypeInfo::matchCommonType(vtype, vt)) {
                vcommon = false;
            }
        }

        if (!needs_eval && values[i].needsEval()) {
            needs_eval = true;
        }
    }

    // a list with such a literal is made when the code runs, not folded here: a folded list would be a value, and an
    // operator with it would be folded with the zone of the compiler (qore#8045)
    if (qore_parse_ambient_date_literals != ambient_dates) {
        needs_eval = true;
    }

    //printd(5, "QoreParseListNode::parseInitIntern() this: %p vcommon: %d vtype: %p '%s'\n", this, vcommon, vtype,
    //  QoreTypeInfo::getName(vtype));

    // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
    if (vtype && vtype != anyTypeInfo) {
        typeInfo = parse_context.typeInfo = qore_get_complex_list_type(vtype);
    } else {
        typeInfo = autoListTypeInfo;
        // issue #3740: must set to auto type info to avoid type stripping
        vtype = autoTypeInfo;
        // issue #2647: allow an empty list to be assigned to any complex list
        // it will get folded at runtime into the desired type in any case
        parse_context.typeInfo = vtypes.empty() ? emptyListTypeInfo : autoListTypeInfo;
    }

    //printd(5, "QoreParseListNode::parseInitIntern() this: %p size: %d typeInfo: %p '%s' (vtype: %p '%s')\n", this,
    //  size(), typeInfo, QoreTypeInfo::getName(typeInfo), vtype, QoreTypeInfo::getName(vtype));

    // Refresh the parse analysis to describe the list literal itself.  The
    // per-element parse_init_value() calls above leave parse_context.analysis
    // holding the LAST element's analysis (e.g. known_type = the element type
    // for `(new A(), new A())`), which the ParseNode wrapper would otherwise
    // save as this node's analysis.  Consumers such as QoreIRLowering's
    // getExprTypeInfo() then see the element type instead of list<...> and
    // mis-lower constructs like `map expr($1), <object-list>` as a single value
    // (binding $1 to the whole list).  Set the known type to the list type so
    // the analysis matches the node's typeInfo; a list literal always evaluates
    // to a list, so it never returns NOTHING.
    parse_context.analysis.clear();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    parse_context.analysis.known_type = typeInfo;

    return err;
}

int QoreParseListNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    bool needs_eval = false;
    int err = parseInitIntern(needs_eval, parse_context);
    if (err) {
        return err;
    }
    if (needs_eval) {
        return 0;
    }

    // evaluate immediately
    SimpleRefHolder<QoreParseListNode> holder(this);
    ValueEvalOptimizedRefHolder rv(this, nullptr);
    QoreValue result = rv.takeReferencedValue();
    // only use parse-time folding if we got a valid result
    // (constants may not be fully resolved at parse time, resulting in NOTHING)
    if (!result.isNothing()) {
        val = result;
        return 0;
    }
    // constants not resolved - skip parse-time folding, let runtime handle it
    holder.release();
    return 0;
}

QoreValue QoreParseListNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);
    qore_list_private* ll = qore_list_private::get(**l);
    ll->reserve(values.size());

    // issue #2106 we must calculate the runtime type again because lvalues can return NOTHING despite their declared
    // type
    const QoreTypeInfo* vtype = nullptr;
    // try to find a common value type, if any
    bool vcommon = false;
    // keeps the declarations that the type names when a value is stored without its type (issue #6419)
    QoreTypeDeclPin vtype_pin;

    for (size_t i = 0; i < values.size(); ++i) {
        ValueEvalOptimizedRefHolder v(values[i], xsink);
        if (xsink && *xsink) {
            needs_deref = false;
            return QoreValue();
        }

        const QoreTypeInfo* vt = v->getTypeInfo();

        if (!i) {
            vtype = vt;
            vcommon = true;
        } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, vt)) {
            vcommon = false;
        }

        // issue #2791: ensure that type folding is performed at the source if necessary
        QoreValue val = v.takeReferencedValue();
        if (this->vtype != vt && !QoreTypeInfo::hasComplexType(this->vtype) && QoreTypeInfo::hasComplexType(vt)) {
            // this only folds or strips the type, and cannot raise an exception if the parse type of the element
            // expression allows its value; when the parse type is wrong (an expression whose type was computed
            // incorrectly), it raises the type error: the list is not built, as for an exception raised by the
            // evaluation of the element above (qore#5891)
            vtype_pin.set(vtype);
            QoreTypeInfo::acceptAssignment(this->vtype, "<type folding>", val, xsink);
            if (xsink && *xsink) {
                // the value was not taken by the list
                val.discard(xsink);
                needs_deref = false;
                return QoreValue();
            }
        }

        //printd(5, "QoreParseListNode::evalImpl() [%lu] (%p: %s) '%s'\n", i, this->vtype,
        //  QoreTypeInfo::getName(this->vtype), val.getFullTypeName());
        ll->pushIntern(val);
    }

    ValueHolder rv(l.release(), xsink);

    // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
    if (!vtype || vtype == anyTypeInfo) {
        vtype = autoTypeInfo;
    }
    const QoreTypeInfo* ti = qore_get_complex_list_type(vtype);
    ll->complexTypeInfo = ti;

    //printd(5, "QoreParseListNode::evalImpl() this: %p size: %zd typeInfo: %p '%s' (vtype: '%s')\n", this, size(),
    //  ti, QoreTypeInfo::getName(ti), QoreTypeInfo::getName(vtype));
    return rv.release();
}

int QoreParseListNode::initArgs(QoreParseContext& parse_context, type_vec_t& arg_types, QoreListNode*& args) {
    ReferenceHolder<> holder(this, nullptr);
    if (args) {
        // AOT expression-tree deserialization can prebuild args with
        // resolveParseArgs(); parse initialization owns the final args list
        // and must release that temporary before replacing it.
        args->deref(nullptr);
        args = nullptr;
    }
    bool v_needs_eval = false;
    // The surrounding hint describes the call's result, not its arguments.
    // Restore it for receiver inference after parsing the argument list.
    const QoreTypeInfo* saved_expected = parse_context.expected_type_info;
    parse_context.expected_type_info = nullptr;
    int err = parseInitIntern(v_needs_eval, parse_context, true);
    parse_context.expected_type_info = saved_expected;
    arg_types = std::move(vtypes);

    ReferenceHolder<QoreListNode> l(qore_list_private::newList(needs_eval()), nullptr);
    qore_list_private* ll = qore_list_private::get(**l);
    ll->complexTypeInfo = qore_get_complex_list_type(autoTypeInfo);
    ll->reserve(values.size());
    for (auto& i : values) {
        ll->pushIntern(i);
    }
    values.clear();
    args = l.release();

    return err;
}

int QoreParseListNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("list: %d element%s", (int)values.size(), values.size() == 1 ? "" : "s");
    return 0;
}

QoreString* QoreParseListNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    QoreString* str = new QoreString();
    getAsString(*str, foff, xsink);
    del = true;
    return str;
}
