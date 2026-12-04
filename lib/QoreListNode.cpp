/*
    QoreListNode.cpp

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
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreFormatBounds.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreListNodeEvalOptionalRefHolder.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/VarRefNode.h"
#include "qore/intern/SelfVarrefNode.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/ql_debug.h"

#include <limits>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define LIST_BLOCK 20
#define LIST_PAD   15

#ifndef QORE_QUICKSORT_LIMIT
#define QORE_QUICKSORT_LIMIT 1000
#endif

static QoreListNode* do_args(const QoreValue& e1, const QoreValue& e2) {
#ifdef DEBUG
    // the debug hook of a failed allocation of the setup of a call (dbg_fail_allocation(n, -4)): fails as the
    // allocation of the list's storage would
    if (qore_dbg_call_setup_fails()) {
        throw std::bad_alloc();
    }
#endif
    // the storage is allocated before the references are taken, so that a failed allocation (std::bad_alloc) loses
    // nothing (qore#8071)
    QoreListNode* l = qore_list_private::newReserved(autoTypeInfo, 2);
    qore_list_private* ll = qore_list_private::get(*l);
    // cannot grow the list
    ll->pushIntern(e1.refSelf());
    ll->pushIntern(e2.refSelf());
    return l;
}

QoreListEntryEdit QoreListNodeEvalOptionalRefHolder::editEntry(size_t index) {
    editIntern();
    return QoreListEntryEdit(*qore_list_private::get(*val), index);
}

// with this variant, we can edit and reuse references from "exp"
void QoreListNodeEvalOptionalRefHolder::releaseTmpSourceValues(const QoreListNode* keep) {
    if (!tmp_source || !val || val == keep) {
        return;
    }
    qore_list_private* l = qore_list_private::get(*val);
    for (size_t i = 0, e = l->length; i < e; ++i) {
        ValueHolder v(l->takeExists(i), xsink);
    }
}

void QoreListNodeEvalOptionalRefHolder::evalIntern(QoreListNode* exp) {
    assert(!exp || exp->reference_count() == 1);
    tmp_source = false;

    if (!exp || exp->empty()) {
        val = nullptr;
        needs_deref = false;
        return;
    }
    // the arguments of a named call bound at parse time are placed at the positions of their parameters
    qore_list_private* ep = qore_list_private::get(*exp);
    if (ep->hasCallArgEvalMap()) {
        evalInternMapped(exp);
        return;
    }
    // a list whose values need no evaluation (the arguments that compiled code evaluated) is used as it is: the
    // holder takes its values over and edits it in place (see tmp_source) instead of moving them to a new list, which
    // allocated a list and its entries for each call; the caller keeps its reference and releases the list
    {
        bool evaluated = true;
        // only a node can need evaluation; it is checked with the inline accessors, as this is done for every call
        // (qore#6052)
        for (size_t i = 0, e = ep->length; i < e; ++i) {
            const QoreValue& ev = ep->entry[i];
            if (!ev.isPointer()) {
                continue;
            }
            const AbstractQoreNode* n = ev.getPtr();
            if (n && n->needs_eval()) {
                qore_type_t t = n->getType();
                if (t != NT_REFERENCE && t != NT_WEAKREF && t != NT_WEAKREF_HASH && t != NT_WEAKREF_LIST) {
                    evaluated = false;
                    break;
                }
            }
        }
        if (evaluated) {
            val = exp;
            needs_deref = false;
            tmp_source = true;
            return;
        }
    }
    needs_deref = true;
    val = new QoreListNode(autoTypeInfo);
    qore_list_private* vl = qore_list_private::get(*val);
    vl->reserve(exp->size());

    for (unsigned i = 0; i < exp->size(); ++i) {
        QoreValue ev = exp->retrieveEntry(i);
        if (!ev.needsEval() || ev.getType() == NT_REFERENCE || ev.getType() == NT_WEAKREF
                || ev.getType() == NT_WEAKREF_HASH || ev.getType() == NT_WEAKREF_LIST) {
            ep->moveEntryTo(i, *vl, i);
            continue;
        }
        vl->pushIntern(ev.eval(xsink));
        if (*xsink) {
            return;
        }
    }
    assert(exp->size() == val->size());
}

// the arguments of a named call bound at parse time (a copy of the call, such as the copy of a background expression):
// they are evaluated in source order and placed at the positions of their parameters, as qore_list_private::eval()
// places them
void QoreListNodeEvalOptionalRefHolder::evalInternMapped(QoreListNode* exp) {
    qore_list_private* ep = qore_list_private::get(*exp);
    const std::vector<size_t>& pos_map = *ep->getCallArgEvalMap();
    assert(pos_map.size() == exp->size());
    needs_deref = true;
    val = new QoreListNode(autoTypeInfo);
    qore_list_private* vl = qore_list_private::get(*val);
    vl->resize(ep->getCallArgEvalResultSize());
    for (size_t i = 0, e = exp->size(); i < e; ++i) {
        assert(pos_map[i] < val->size());
        QoreValue ev = exp->retrieveEntry(i);
        if (!ev.needsEval() || ev.getType() == NT_REFERENCE || ev.getType() == NT_WEAKREF
                || ev.getType() == NT_WEAKREF_HASH || ev.getType() == NT_WEAKREF_LIST) {
            ep->moveEntryTo(i, *vl, pos_map[i]);
            continue;
        }
        vl->initEntry(pos_map[i], ev.eval(xsink));
        if (*xsink) {
            return;
        }
    }
}

void qore_list_private::raiseElementRemovalError(size_t ind, bool for_del, const QoreTypeInfo* holder_type,
        ExceptionSink* xsink) const {
    if (xsink) {
        xsink->raiseException("RUNTIME-TYPE-ERROR", "cannot %s element " QLLD " of a list of type '%s' held by an "
            "lvalue declared as '%s': the element would have no value (NOTHING), which the declared type does not "
            "take; use splice or extract to remove elements from the list, or declare the lvalue with an element type "
            "that takes NOTHING (ex: list<*int>)", for_del ? "delete" : "remove", (int64)ind,
            QoreTypeInfo::getName(complexTypeInfo), QoreTypeInfo::getName(holder_type));
    }
}

void qore_list_private::raiseWeakElementRemovalError(size_t ind, bool for_del, ExceptionSink* xsink) const {
    if (xsink) {
        xsink->raiseException("RUNTIME-TYPE-ERROR", "cannot %s element " QLLD " of a list of type '%s' through a weak "
            "reference: the element would have no value (NOTHING), which the element type of the list does not take, "
            "and the list, which its owners share, keeps its type; declare the list with an element type that takes "
            "NOTHING (ex: list<*int>, or list<auto!> for a list whose type would be narrowed from its values, as "
            "list<auto> l = (1, 2) is a list<int>)", for_del ? "delete" : "remove", (int64)ind,
            QoreTypeInfo::getName(complexTypeInfo));
    }
}

int qore_list_private::raiseAssignmentGapError(size_t ind, ExceptionSink* xsink) const {
    assert(elementTypeRejectsNothing());
    const QoreTypeInfo* vti = getValueTypeInfo();
    if (xsink) {
        xsink->raiseException("RUNTIME-TYPE-ERROR", "cannot assign element " QLLD " of a list with " QLLD " elements "
            "of type '%s': the elements between the end of the list and the index would have no value (NOTHING), "
            "which the element type '%s' does not take; push the elements in order, or declare the element type to "
            "take NOTHING (ex: list<*int>)", (int64)ind, (int64)length, QoreTypeInfo::getName(complexTypeInfo),
            QoreTypeInfo::getName(vti));
    }
    return -1;
}

bool QoreTypeInfo::listElementTakesNothingIntern(const QoreTypeInfo* lti) {
    bool rv = runtimeTakesNothing(getComplexListValueType(lti));
    lti->list_elem_takes_nothing_cache.store(rv ? 1 : 0, std::memory_order_relaxed);
    return rv;
}

const QoreTypeInfo* QoreTypeInfo::getOrNothingListTypeIntern(const QoreTypeInfo* lti) {
    const QoreTypeInfo* vti = getComplexListValueType(lti);
    const QoreTypeInfo* rv = runtimeTakesNothing(vti)
        ? lti
        : qore_get_complex_list_type(get_or_nothing_type_check(vti));
    lti->or_nothing_list_cache.store(rv, std::memory_order_release);
    return rv;
}

int qore_list_private::getLValue(size_t ind, LValueHelper& lvh, bool for_remove, ExceptionSink* xsink) {
    if (checkValid(xsink)) {
        return -1;
    }

    if (ind >= length) {
        // an element past the end of the list is not created for delete or remove, as a key of a hash is not
        // (qore_hash_private::getLValue())
        if (for_remove) {
            return -1;
        }
        // an assignment past the end of a list whose element type does not take NOTHING would leave a gap
        // (qore#6435)
        if (ind > length && elementTypeRejectsNothing() && raiseAssignmentGapError(ind, xsink)) {
            return -1;
        }
        // the elements are added for this assignment; a rejected assignment removes them again
        lvh.trackVivifiedListSize(this, length);
        resize(ind + 1);
    }

    lvh.resetValue(entry[ind], getValueTypeInfo());
    if (complexTypeInfo) {
        // the element type is this list's declared value type; see the hash case in
        // qore_hash_private::getLValue()
        lvh.setValueTypeSource(QLVTS_List);
    }
    return 0;
}

int qore_list_private::parseInitComplexListInitialization(const QoreProgramLocation* loc,
        QoreParseContext& parse_context, QoreParseListNode* args, QoreValue& new_args) {
    const QoreTypeInfo* vti = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    int err = 0;
    if (!parseInitListInitialization(loc, parse_context, args, new_args, err)) {
        if (parseCheckConstructorArgs(loc, vti, parse_context.typeInfo, new_args) && !err) {
            err = -1;
        }
    }
    return err;
}

QoreStringNode* qore_list_private::getConstructorArgErrorDesc(const QoreTypeInfo* vti, size_t index,
        const QoreTypeInfo* arg_ti) {
    return new QoreStringNodeMaker("cannot initialize 'list<%s>': argument %d of type '%s' is not a valid element of "
        "type '%s'; the constructor's arguments are the list's elements", QoreTypeInfo::getName(vti), (int)index + 1,
        QoreTypeInfo::getName(arg_ti), QoreTypeInfo::getName(vti));
}

int qore_list_private::parseCheckConstructorArgs(const QoreProgramLocation* loc, const QoreTypeInfo* vti,
        const QoreTypeInfo* args_type_info, const QoreValue args) {
    // the arguments are the elements of the list (issue #6172)
    switch (args.getType()) {
        case NT_PARSE_LIST: {
            const type_vec_t& value_types = args.get<const QoreParseListNode>()->getValueTypes();
            for (unsigned i = 0, e = value_types.size(); i < e; ++i) {
                if (!QoreTypeInfo::parseAccepts(vti, value_types[i])) {
                    SimpleRefHolder<QoreStringNode> desc(getConstructorArgErrorDesc(vti, i, value_types[i]));
                    parse_error(*loc, "%s", desc->c_str());
                    return -1;
                }
            }
            return 0;
        }
        case NT_LIST: {
            ConstListIterator i(args.get<const QoreListNode>());
            while (i.next()) {
                const QoreTypeInfo* eti = i.getValue().getFullTypeInfo();
                if (!QoreTypeInfo::parseAccepts(vti, eti)) {
                    SimpleRefHolder<QoreStringNode> desc(getConstructorArgErrorDesc(vti, i.index(), eti));
                    parse_error(*loc, "%s", desc->c_str());
                    return -1;
                }
            }
            return 0;
        }
        default:
            break;
    }
    return parseCheckComplexListInitialization(loc, vti, args_type_info, args, "initialize", true);
}

int qore_list_private::parseInitListInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
        QoreParseListNode* args, QoreValue& new_args, int& err) {
    assert(!parse_context.typeInfo);
    assert(new_args.isNothing());

    if (!args) {
        return -1;
    }

    // initialize argument(s)
    new_args = args;
    if (parse_init_value(new_args, parse_context) && !err) {
        err = -1;
        return -1;
    }
    return 0;
}

int qore_list_private::parseCheckComplexListInitialization(const QoreProgramLocation* loc,
        const QoreTypeInfo* typeInfo, const QoreTypeInfo* expTypeInfo, const QoreValue exp,
        const char* context_action, bool strict_check) {
    const QoreTypeInfo* vti2 = QoreTypeInfo::getUniqueReturnComplexList(expTypeInfo);
    if (vti2) {
        // issue #4497: in case the expression is a list, check each element for compatibility
        if (!QoreTypeInfo::hasType(vti2)) {
            switch (exp.getType()) {
                case NT_LIST: {
                    ConstListIterator i(exp.get<const QoreListNode>());
                    while (i.next()) {
                        const QoreTypeInfo* eti = i.getValue().getFullTypeInfo();
                        if (!QoreTypeInfo::parseAccepts(typeInfo, eti)) {
                            parse_error(*loc, "cannot %s 'list<%s>' from a list typed with incompatible value type "
                                "'%s' in list element %d (starting from 1)",
                                context_action, QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(eti),
                                i.index() + 1);
                            return -1;
                        }
                    }
                    break;
                }
                case NT_PARSE_LIST: {
                    const type_vec_t& value_types = exp.get<const QoreParseListNode>()->getValueTypes();
                    for (unsigned i = 0, e = value_types.size(); i < e; ++i) {
                        const QoreTypeInfo* eti = value_types[i];
                        if (!QoreTypeInfo::parseAccepts(typeInfo, eti)) {
                            parse_error(*loc, "cannot %s 'list<%s>' from a list typed with incompatible value type "
                                "'%s' in list element %d (starting from 1)",
                                context_action, QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(eti),
                                i + 1);
                            return -1;
                        }
                    }
                    break;
                }
            }
        } else if (!QoreTypeInfo::parseAccepts(typeInfo, vti2)) {
            parse_error(*loc, "cannot %s 'list<%s>' from a list typed with incompatible value type '%s'",
                context_action, QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(vti2));
            return -1;
        }
    } else {
        return parseCheckTypedAssignment(loc, exp, typeInfo, context_action, strict_check);
    }
    return 0;
}

int qore_list_private::parseCheckTypedAssignment(const QoreProgramLocation* loc, const QoreValue arg,
        const QoreTypeInfo* vti, const char* context_action, bool strict_check) {
    int err = 0;
    switch (arg.getType()) {
        case NT_LIST: {
            ConstListIterator i(arg.get<const QoreListNode>());
            while (i.next()) {
                const QoreTypeInfo* vti2 = i.getValue().getTypeInfo();
                bool may_not_match = false;
                qore_type_result_e res = QoreTypeInfo::parseAccepts(vti, vti2, may_not_match);
                if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                    continue;
                parse_error(*loc, "cannot %s 'list<%s>' from element %d/%d of a list with incompatible value type " \
                    "'%s'", context_action, QoreTypeInfo::getName(vti), (int)i.index() + 1, (int)i.max(),
                    QoreTypeInfo::getName(vti2));
                if (!err) {
                    err = -1;
                }
            }
            break;
        }
        case NT_PARSE_LIST: {
            const QoreParseListNode* pln = arg.get<const QoreParseListNode>();
            const type_vec_t& vtypes = pln->getValueTypes();
            for (unsigned i = 0; i < pln->size(); ++i) {
                const QoreTypeInfo* vti2 = vtypes[i];
                bool may_not_match = false;
                qore_type_result_e res = QoreTypeInfo::parseAccepts(vti, vti2, may_not_match);
                if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                    continue;
                parse_error(*loc, "cannot %s 'list<%s>' from element %d/%d of a list with incompatible value type " \
                    "'%s'", context_action, QoreTypeInfo::getName(vti), (int)(i + 1), (int)vtypes.size(),
                    QoreTypeInfo::getName(vti2));
                if (!err) {
                    err = -1;
                }
            }
            break;
        }
        default: {
            const QoreTypeInfo* vti2 = arg.getTypeInfo();
            bool may_not_match = false;
            qore_type_result_e res = QoreTypeInfo::parseAccepts(vti, vti2, may_not_match);
            if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                break;

            parse_error(*loc, "cannot %s 'list<%s>' from a value with incompatible type '%s'", context_action,
                QoreTypeInfo::getName(vti), QoreTypeInfo::getName(vti2));
            if (!err) {
                err = -1;
            }
        }
        break;
    }
    return err;
}

QoreListNode* qore_list_private::newComplexList(const QoreTypeInfo* typeInfo, const QoreValue args, ExceptionSink* xsink) {
    QoreValue val{};

    if (!args.isNothing()) {
        ValueEvalOptimizedRefHolder a(args, xsink);
        if (*xsink) {
            return nullptr;
        }

        val = a.takeReferencedValue();
    }

    return newComplexListFromArgs(typeInfo, val, xsink);
}

QoreListNode* qore_list_private::newComplexList(const QoreTypeInfo* typeInfo, const QoreValue args, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    QoreValue val{};

    if (!args.isNothing()) {
        ValueEvalOptimizedRefHolder a(args, xsink);
        if (*xsink) {
            return nullptr;
        }

        val = a.takeReferencedValue();
    }

    return newComplexListFromArgs(typeInfo, val, xsink, policy);
}

QoreListNode* qore_list_private::newComplexListFromArgs(const QoreTypeInfo* typeInfo, QoreValue args,
        ExceptionSink* xsink) {
    return newComplexListFromValueImpl<false>(typeInfo, args, xsink, {}, true);
}

QoreListNode* qore_list_private::newComplexListFromArgs(const QoreTypeInfo* typeInfo, QoreValue args,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    return newComplexListFromValueImpl<true>(typeInfo, args, xsink, policy, true);
}

template <bool Lexical>
int qore_list_private::acceptConstructorArg(const QoreTypeInfo* vti, size_t index, QoreValue& arg,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    const QoreTypeInfo* arg_ti = arg.getFullTypeInfo();
    ExceptionSink arg_xsink;
    if constexpr (Lexical) {
        QoreTypeInfo::acceptInputParam(vti, index, nullptr, arg, &arg_xsink, policy);
    } else {
        QoreTypeInfo::acceptInputParam(vti, index, nullptr, arg, &arg_xsink);
    }
    if (!arg_xsink) {
        return 0;
    }
    // a value of a type that the element type does not accept raises the error that the parse raises for an argument
    // of such a type (issue #6172); another error (of the conversion of an accepted value) is raised as it is
    QoreValue err = arg_xsink.getExceptionErr();
    if (QoreStringDataHelper(err) == "RUNTIME-TYPE-ERROR") {
        arg_xsink.clear();
        xsink->raiseException("RUNTIME-TYPE-ERROR", getConstructorArgErrorDesc(vti, index, arg_ti));
        return -1;
    }
    xsink->assimilate(arg_xsink);
    return -1;
}

QoreListNode* qore_list_private::newComplexListFromValue(const QoreTypeInfo* typeInfo, QoreValue init,
        ExceptionSink* xsink) {
    return newComplexListFromValueImpl<false>(typeInfo, init, xsink, {});
}

QoreListNode* qore_list_private::newComplexListFromValue(const QoreTypeInfo* typeInfo, QoreValue init,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    return newComplexListFromValueImpl<true>(typeInfo, init, xsink, policy);
}

//! returns true if a list of type \a lti is kept with its type for the list type \a target: a list of typed callables
//! for a list of code, whose values it accepts as they are (qore#6660)
/** Before the signature of a typed callable was part of its type, list<code> and list<code<...>> were the same type,
    and a list of closures kept the type of its closures when it was assigned or cast to list<code>
*/
static __attribute__((noinline)) bool qore_list_keeps_typed_callables(const QoreTypeInfo* target,
        const QoreTypeInfo* lti) {
    const QoreTypeInfo* tv = QoreTypeInfo::getReturnComplexListOrNothing(target);
    if (tv != codeTypeInfo && tv != codeOrNothingTypeInfo) {
        return false;
    }
    const QoreTypeInfo* sv = QoreTypeInfo::getReturnComplexListOrNothing(lti);
    if (!sv || !sv->isComplexCode()) {
        return false;
    }
    return tv == codeOrNothingTypeInfo || !static_cast<const QoreComplexCodeTypeInfo*>(sv)->isOrNothing();
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreListNode* qore_list_private::newComplexListFromValueImpl(const QoreTypeInfo* typeInfo, QoreValue init,
        ExceptionSink* xsink, LexicalSemanticPolicy policy, bool ctor_args) {
    ValueHolder holder(init, xsink);

    QoreListNode* l;
    // the type of the list converted, if any
    const QoreTypeInfo* lti = nullptr;
    if (init.getType() == NT_LIST) {
        l = init.get<QoreListNode>();
        lti = qore_list_private::get(*l)->complexTypeInfo;
        if (lti && (QoreTypeInfo::equal(typeInfo, lti) || qore_list_keeps_typed_callables(typeInfo, lti))) {
            return holder.releaseAs<QoreListNode>();
        }
        // try to fold the type
        if (!l->is_unique()) {
            holder = init = l = l->copy();
        }

        const QoreTypeInfo* vti = QoreTypeInfo::getReturnComplexListOrNothing(typeInfo);
        qore_list_private* ll = qore_list_private::get(*l);
        ListIterator i(l);
        while (i.next()) {
            QoreListEntryEdit edit(*ll, i.index());
            QoreValue& entry = edit.get();
            bool retyped;
            if constexpr (Lexical) {
                retyped = QoreTypeInfo::retypeValue(entry, vti, xsink, policy);
            } else {
                retyped = QoreTypeInfo::retypeValue(entry, vti, xsink);
            }
            if (!retyped) {
                return nullptr;
            }
            if (*xsink) {
                return nullptr;
            }

            if (!QoreTypeInfo::storesValueUnchecked(vti, entry)) {
                if (ctor_args) {
                    if (acceptConstructorArg<Lexical>(vti, i.index(), entry, xsink, policy)) {
                        return nullptr;
                    }
                    continue;
                }
                if constexpr (Lexical) {
                    QoreTypeInfo::acceptInputParam(vti, i.index(), nullptr, entry, xsink, policy);
                } else {
                    QoreTypeInfo::acceptInputParam(vti, i.index(), nullptr, entry, xsink);
                }
                if (*xsink) {
                    return nullptr;
                }
            }
        }
    } else if (init.getType() == NT_NOTHING) {
        // throw an exception if the type
        holder = init = l = new QoreListNode(autoTypeInfo);
    } else {
        const QoreTypeInfo* vti = QoreTypeInfo::getReturnComplexListOrNothing(typeInfo);
        // the value is converted in the holder, which owns it: a conversion (ex: of a string to softint) replaces the
        // value and releases the one it converted, which must not be released or read again (qore#7300)
        if (ctor_args) {
            // a single argument of the constructor, which is the element of the list
            if (!QoreTypeInfo::storesValueUnchecked(vti, *holder)) {
                acceptConstructorArg<Lexical>(vti, 0, *holder, xsink, policy);
            }
        } else if constexpr (Lexical) {
            QoreTypeInfo::acceptAssignment(vti, "<list assignment>", *holder, xsink, policy);
        } else {
            QoreTypeInfo::acceptAssignment(vti, "<list assignment>", *holder, xsink);
        }
        if (*xsink) {
           return nullptr;
        }

        // the storage is allocated before the value is referenced: a std::bad_alloc releases the new list, and leaves
        // no reference owned by nobody (qore#8468)
        ReferenceHolder<QoreListNode> new_list(new QoreListNode(autoTypeInfo), xsink);
        new_list->priv->reserve(1);
        new_list->priv->pushIntern(holder.getReferencedValue());
        l = new_list.release();
        holder = init = l;
    }

    // mark new hash with new type
    assert(l->is_unique());
    // the list converted to another type is a new list, which can be changed also when the list it was converted
    // from was freed under a weak reference (qore#7199; see copyFreedState()); a list that keeps its type, also as the
    // or-nothing type of an or-nothing cast (qore#6174), is the same list
    if (!l->priv->valid && (!lti || !QoreTypeInfo::equal(get_or_nothing_type_check(lti),
            get_or_nothing_type_check(typeInfo)))) {
        l->priv->valid = true;
    }
    l->priv->complexTypeInfo = typeInfo;
    return holder.releaseAs<QoreListNode>();
}

#ifdef DEBUG
std::atomic<int64> qore_dbg_live_lists{0};
std::atomic<int64> qore_dbg_spare_lists{0};

//! the number of lists that the current thread has created; see q_get_list_create_count()
static thread_local int64 list_create_count = 0;

int64 q_get_list_create_count() {
    return list_create_count;
}
#endif

QoreListNode::QoreListNode() : AbstractQoreNode(NT_LIST, true, false), priv(new qore_list_private) {
#ifdef DEBUG
    ++list_create_count;
#endif
   //printd(5, "QoreListNode::QoreListNode() 1 this=%p ne=%d v=%d\n", this, needs_eval_flag, value);
}

QoreListNode::QoreListNode(const QoreTypeInfo* valueTypeInfo) : QoreListNode() {
    if (QoreTypeInfo::hasType(valueTypeInfo) || valueTypeInfo == autoTypeInfo) {
        priv->complexTypeInfo = qore_get_complex_list_type(valueTypeInfo);
    }
}

QoreListNode::~QoreListNode() {
#ifdef DEBUG
    qore_debug_check_freed_node_not_opaque_target(this);
#endif
    delete priv;
}

AbstractQoreNode* QoreListNode::realCopy() const {
    return copy();
}

bool QoreListNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    if (!v || v->getType() != NT_LIST) return false;
    return QoreLogicalEqualsOperatorNode::softEqualNative(QoreValue(this), QoreValue(v), xsink);
}

bool QoreListNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const QoreListNode* l = v && v->getType() == NT_LIST ? reinterpret_cast<const QoreListNode*>(v) : nullptr;
    if (!l || l->size() != size()) {
        return false;
    }

    // comparing recurses with the nesting of the lists, which is unbounded
    if (xsink && q_check_stack(xsink)) {
        return false;
    }

    for (size_t i = 0; i < l->size(); i++) {
        // the sink is optional in this API: without one, an exception means that the lists are not equal
        if (xsink) {
            if (!l->retrieveEntry(i).isEqualHard(retrieveEntry(i), xsink) || *xsink) {
                return false;
            }
        } else if (!l->retrieveEntry(i).isEqualHard(retrieveEntry(i))) {
            return false;
        }
    }
    return true;
}

// returns the type name as a c string
const char* QoreListNode::getTypeName() const {
    return getStaticTypeName();
}

QoreValue& QoreListNode::getEntryReference(size_t index) {
    return priv->getEntryReference(index);
}

const QoreValue QoreListNode::retrieveEntry(size_t num) const {
    if (num >= priv->length) {
        return QoreValue();
    }
    return priv->entry[num];
}

QoreValue QoreListNode::retrieveEntry(size_t num) {
    if (num >= priv->length) {
        return QoreValue();
    }
    return priv->entry[num];
}

QoreValue QoreListNode::getReferencedEntry(size_t num) const {
    if (num >= priv->length) {
        return QoreValue();
    }
    return priv->entry[num].refSelf();
}

int QoreListNode::getEntryAsInt(size_t num) const {
    if (num >= priv->length) {
        return 0;
    }
    return (int)priv->entry[num].getAsBigInt();
}

int QoreListNode::merge(const QoreListNode* list, ExceptionSink* xsink) {
    return priv->mergeNative(list, xsink);
}

int QoreListNode::setEntry(size_t index, QoreValue val, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    // a negative index cast to size_t arrives here as SIZE_MAX; "index + 1" would then wrap to 0, resize(0) would
    // be a no-op, and "priv->entry[index]" would address memory before the start of the entry array.  Callers must
    // resolve negative indices themselves (see PO_NEGATIVE_OFFSETS handling in the lvalue, JIT, AOT, and IR paths),
    // so reaching this with SIZE_MAX is a caller bug, but never corrupt the heap because of one
    assert(index != std::numeric_limits<size_t>::max());
    if (index == std::numeric_limits<size_t>::max()) {
        val.discard(xsink);
        if (xsink) {
            xsink->raiseException("LIST-INDEX-ERROR", "cannot set a list entry at an index equal to the maximum "
                "value of the index type; the list cannot be resized to hold it");
        }
        return -1;
    }
    // a list whose last reference was released can still be reached through a weak reference, but not changed: the
    // AST checks this when it takes the lvalue (qore_list_private::getLValue()), and the compiled stores come here
    if (priv->checkValid(xsink)) {
        val.discard(xsink);
        return -1;
    }
    if (index >= priv->length) {
        // an assignment past the end of a list whose element type does not take NOTHING would leave a gap: the
        // compiled stores reach it here (qore#6435)
        if (priv->checkAssignmentGap(index, xsink)) {
            val.discard(xsink);
            return -1;
        }
        priv->resize(index + 1);
    }
    // a list whose element type does not take NOTHING holds no NOTHING element (qore#6435): the callers check the
    // value
    assert(val || !priv->elementTypeRejectsNothing());
    if (needs_scan(priv->entry[index])) {
        priv->incScanCount(-1);
    }
    priv->entry[index].discard(xsink);
    // a weakly shared container is stored as a copy of its own (qore#7342)
    bool scan = qore_store_needs_scan(val);
    priv->entry[index] = val;

    if (scan) {
        priv->incScanCount(1);
    }
    return xsink && *xsink ? -1 : 0;
}

int QoreListNode::push(QoreValue val, ExceptionSink* xsink) {
    if (priv->checkValid(xsink)) {
        // the value is owned by the list whatever the outcome, so a rejected value is released here
        val.discard(xsink);
        return -1;
    }
    return priv->pushNative(val, xsink);
}

int qore_list_private::raiseGrowFailure(ExceptionSink* xsink) {
    if (!xsink) {
        qore_throw_bad_alloc();
    }
    qore_raise_allocation_failure(xsink, "the growth of a list");
    return -1;
}

int qore_list_private::pushCanonicalRaising(QoreListNode& list, QoreValue val, ExceptionSink* xsink) {
    if (list.priv->checkValid(xsink)) {
        // the value is owned by the list whatever the outcome, so a rejected value is released here
        val.discard(xsink);
        return -1;
    }
    return list.priv->pushRaising(val, nullptr, xsink);
}

int qore_list_private::pushCanonical(QoreListNode& list, QoreValue val, ExceptionSink* xsink) {
    if (list.priv->checkValid(xsink)) {
        // the value is owned by the list whatever the outcome, so a rejected value is released here
        val.discard(xsink);
        return -1;
    }
    return list.priv->push(val, xsink);
}

int QoreListNode::insert(QoreValue val, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    ValueHolder holder(val, xsink);
    // see setEntry(): a list whose last reference was released cannot be changed
    if (priv->checkValid(xsink) || priv->checkValNative(holder, xsink)) {
        return -1;
    }

    priv->resize(priv->length + 1);
    if (priv->length - 1) {
        memmove(static_cast<void*>(priv->entry + 1), priv->entry, sizeof(QoreValue) * (priv->length - 1));
    }
    // the value stored, not the argument: checkVal() can replace the argument with a converted value and release
    // it, as when a string is converted for a list<softint>
    priv->entry[0] = holder.release();
    if (needs_scan(priv->entry[0])) {
        priv->incScanCount(1);
    }
    return 0;
}

int qore_list_private::insertCanonical(QoreListNode& list, QoreValue val, ExceptionSink* xsink) {
    assert(list.reference_count() == 1 || list.priv->weakChangeAllowed());
    ValueHolder holder(val, xsink);
    // see setEntry(): a list whose last reference was released cannot be changed
    if (list.priv->checkValid(xsink) || list.priv->checkVal(holder, xsink)) {
        return -1;
    }

    list.priv->resize(list.priv->length + 1);
    if (list.priv->length - 1) {
        memmove(static_cast<void*>(list.priv->entry + 1), list.priv->entry, sizeof(QoreValue) * (list.priv->length - 1));
    }
    // the value stored, not the argument: checkVal() can replace the argument with a converted value and release
    // it, as when a string is converted for a list<softint>
    list.priv->entry[0] = holder.release();
    if (qore_store_needs_scan(list.priv->entry[0])) {
        list.priv->incScanCount(1);
    }
    return 0;
}

int qore_list_private::push(QoreListNode& list, QoreValue val, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    if (list.priv->checkValid(xsink)) {
        // the value is owned by the list whatever the outcome, so a rejected value is released here
        val.discard(xsink);
        return -1;
    }
    return list.priv->push(val, xsink, policy);
}

int qore_list_private::insert(QoreListNode& list, QoreValue val, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    assert(list.reference_count() == 1 || list.priv->weakChangeAllowed());
    ValueHolder holder(val, xsink);
    // see setEntry(): a list whose last reference was released cannot be changed
    if (list.priv->checkValid(xsink) || list.priv->checkVal(holder, nullptr, xsink, policy)) {
        return -1;
    }

    list.priv->resize(list.priv->length + 1);
    if (list.priv->length - 1) {
        memmove(static_cast<void*>(list.priv->entry + 1), list.priv->entry, sizeof(QoreValue) * (list.priv->length - 1));
    }
    // the value stored, not the argument: checkVal() can replace the argument with a converted value and release
    // it, as when a string is converted for a list<softint>
    list.priv->entry[0] = holder.release();
    if (qore_store_needs_scan(list.priv->entry[0])) {
        list.priv->incScanCount(1);
    }
    return 0;
}

QoreValue QoreListNode::shift() {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    if (!priv->length) {
        return QoreValue();
    }
    QoreValue rv = priv->entry[0];
    size_t pos = priv->length - 1;
    memmove(static_cast<void*>(priv->entry), priv->entry + 1, sizeof(QoreValue) * pos);
    priv->entry[pos] = QoreValue();
    priv->resize(pos);

    // no value of a list whose scan count is zero needs a scan, which, for a call reference, is a dynamic cast
    // (qore#6052)
    assert(priv->obj_count || !needs_scan(rv));
    if (priv->obj_count && needs_scan(rv)) {
        priv->incScanCount(-1);
    }

    return rv;
}

QoreValue QoreListNode::pop() {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    if (!priv->length) {
        return QoreValue();
    }
    QoreValue rv = priv->entry[priv->length - 1];
    size_t pos = priv->length - 1;
    priv->entry[pos] = QoreValue();
    priv->resize(pos);

    // no value of a list whose scan count is zero needs a scan, which, for a call reference, is a dynamic cast
    // (qore#6052)
    assert(priv->obj_count || !needs_scan(rv));
    if (priv->obj_count && needs_scan(rv)) {
        priv->incScanCount(-1);
    }

    return rv;
}

QoreValue QoreListNode::evalImpl(bool &needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    if (!value) {
        return priv->eval(xsink);
    }
    needs_deref = false;
    return const_cast<QoreListNode*>(this);
}

QoreListNode* QoreListNode::evalList(ExceptionSink* xsink) const {
    if (!value) {
        return priv->eval(xsink);
    }
    ref();
    return const_cast<QoreListNode*>(this);
}

QoreListNode* QoreListNode::evalList(bool &needs_deref, ExceptionSink* xsink) const {
    if (!value) {
        needs_deref = true;
        return priv->eval(xsink);
    }
    needs_deref = false;
    return const_cast<QoreListNode*>(this);
}

QoreListNode* QoreListNode::copy() const {
#ifdef DEBUG
    q_inc_container_copy_count();
#endif
    return priv->copy();
}

QoreListNode* QoreListNode::copyListFrom(size_t index) const {
    ReferenceHolder<QoreListNode> nl(priv->getCopy(), nullptr);
    // the storage is allocated before the values are referenced: a std::bad_alloc releases the new list, and leaves no
    // reference owned by nobody (qore#8468)
    if (index < priv->length) {
        nl->priv->reserve(priv->length - index);
    }
    for (size_t i = index; i < priv->length; ++i) {
        nl->priv->pushIntern(priv->entry[i].refSelf());
    }

    return nl.release();
}

QoreListNode* QoreListNode::splice(ptrdiff_t offset) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    size_t n_offset = priv->checkOffset(offset);
    if (n_offset == priv->length) {
        return nullptr;
    }

    return priv->spliceIntern(n_offset, priv->length - n_offset, false);
}

QoreListNode* QoreListNode::splice(ptrdiff_t offset, ptrdiff_t len) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    size_t n_offset, n_len;
    priv->checkOffset(offset, len, n_offset, n_len);
    if (n_offset == priv->length) {
        return nullptr;
    }

    return priv->spliceIntern(n_offset, n_len, false);
}

QoreListNode* QoreListNode::splice(ptrdiff_t offset, ptrdiff_t len, const QoreValue l, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    size_t n_offset, n_len;
    priv->checkOffset(offset, len, n_offset, n_len);
    return priv->spliceIntern<false, true>(n_offset, n_len, l, false, xsink);
}

QoreListNode* QoreListNode::extract(ptrdiff_t offset) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    size_t n_offset = priv->checkOffset(offset);
    if (n_offset == priv->length)
        return priv->getCopy();

    return priv->spliceIntern(n_offset, priv->length - n_offset, true);
}

QoreListNode* QoreListNode::extract(ptrdiff_t offset, ptrdiff_t len) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    return priv->extract(offset, len);
}

QoreListNode* qore_list_private::extract(ptrdiff_t offset, ptrdiff_t len) {
    size_t n_offset, n_len;
    checkOffset(offset, len, n_offset, n_len);
    if (n_offset == length) {
        return getCopy();
    }
    return spliceIntern(n_offset, n_len, true);
}

QoreListNode* QoreListNode::extract(ptrdiff_t offset, ptrdiff_t len, const QoreValue l, ExceptionSink* xsink) {
    assert(reference_count() == 1 || priv->weakChangeAllowed());
    size_t n_offset, n_len;
    priv->checkOffset(offset, len, n_offset, n_len);
    return priv->spliceIntern<false, true>(n_offset, n_len, l, true, xsink);
}

QoreListNode* QoreListNode::sort(ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        // issue #4355: our quicksort algorithm can exhaust the stack with larger lists
        // use mergesort for lists > 1000 elements
        if (priv->length > QORE_QUICKSORT_LIMIT) {
            if (rv->priv->mergesort(nullptr, true, xsink)) {
                return nullptr;
            }
        } else {
            if (rv->priv->qsort(nullptr, 0, priv->length - 1, true, xsink)) {
                return nullptr;
            }
        }
    }

    return rv.release();
}

QoreListNode* QoreListNode::sortDescending(ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        // issue #4355: our quicksort algorithm can exhaust the stack with larger lists
        // use mergesort for lists > 1000 elements
        if (priv->length > QORE_QUICKSORT_LIMIT) {
            if (rv->priv->mergesort(nullptr, false, xsink)) {
                return nullptr;
            }
        } else {
            if (rv->priv->qsort(nullptr, 0, priv->length - 1, false, xsink)) {
                return nullptr;
            }
        }
    }

    return rv.release();
}

QoreListNode* QoreListNode::sortDescending(const ResolvedCallReferenceNode* fr, ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        // issue #4355: our quicksort algorithm can exhaust the stack with larger lists
        // use mergesort for lists > 1000 elements
        if (priv->length > QORE_QUICKSORT_LIMIT) {
            if (rv->priv->mergesort(fr, false, xsink)) {
                return nullptr;
            }
        } else {
            if (rv->priv->qsort(fr, 0, priv->length - 1, false, xsink)) {
                return nullptr;
            }
        }
    }

    return rv.release();
}

// evaluates an element of a list that needs evaluation, the argument list of a call; returns a referenced value
static QoreValue qore_list_eval_entry(const QoreValue& exp, ExceptionSink* xsink) {
    // a variable given as an argument: the argument list takes the value read over, and it is released when the call
    // returns, as any argument is, also when the read gives it a reference of its own (see VarRefNode::evalCallArg())
    switch (exp.getType()) {
        case NT_VARREF:
            return exp.get<const VarRefNode>()->evalCallArg(xsink);
        case NT_SELF_VARREF:
            return exp.get<const SelfVarrefNode>()->evalCallArg(xsink);
        case NT_CLASS_VARREF: {
            // two classes share the type; an AOT program's reference is resolved at run time
            const AbstractQoreNode* n = exp.getInternalNode();
            if (const StaticClassVarRefNode* v = dynamic_cast<const StaticClassVarRefNode*>(n)) {
                return v->evalCallArg(xsink);
            }
            if (const DeferredStaticClassMemberRefNode* v = dynamic_cast<const DeferredStaticClassMemberRefNode*>(n)) {
                return v->evalCallArg(xsink);
            }
            break;
        }
        default:
            break;
    }
    ValueEvalOptimizedRefHolder v(exp, xsink);
    if (*xsink) {
        return QoreValue();
    }
    // The argument list copies a designated container. Keep the call's original temporary in
    // the caller's statement scope through the call and the rest of the argument evaluation.
    if (v.isTemp() && qore_weak_shared(*v) && qore_call_returns_argument_temp(exp)) {
        QoreStatementTempScope::hold(exp.getInternalNode(), v, xsink);
    }
    return v.takeReferencedValue();
}

QoreListNode* qore_list_private::eval(ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> nl(getCopy(), xsink);
    //printd(5, "qore_list_private::eval() '%s' -> '%s'\n", QoreTypeInfo::getName(complexTypeInfo), get_full_type_name(*nl));
    if (eval_pos_map) {
        assert(eval_pos_map->size() == length);
        nl->priv->resize(eval_result_size);
        for (size_t i = 0; i < length; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "named argument evaluation")) {
                return nullptr;
            }
            QoreValue v = qore_list_eval_entry(entry[i], xsink);
            if (*xsink) {
                // a value that came with the exception is released
                v.discard(xsink);
                return nullptr;
            }
            size_t pos = (*eval_pos_map)[i];
            assert(pos < eval_result_size);
            nl->setEntry(pos, v, xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        return nl.release();
    }
    for (size_t i = 0; i < length; ++i) {
        QoreValue v = qore_list_eval_entry(entry[i], xsink);
        if (*xsink) {
            // a value that came with the exception is released
            v.discard(xsink);
            return nullptr;
        }
        //printd(5, "qore_list_private::eval() %d: '%s'\n", i, v->getFullTypeName());
        // the list owns the value whatever the outcome: if the list cannot grow for it (std::bad_alloc), push() has
        // released it (pushNative(); qore#7950), so the reference to it (the argument of a call, for example) is not
        // lost (qore#8117)
        nl->push(v, xsink);
        assert(!*xsink);
    }
    return nl.release();
}

// mergesort for controlled and interruptible sorts (stable)
int qore_list_private::mergesort(const ResolvedCallReferenceNode* fr, bool ascending, ExceptionSink* xsink,
        bool copy_weak) {
    //printd(5, "List::mergesort() ENTER this: %p, pgm: %p, f: %p length: %d\n", this, pgm, f, length);

    if (length <= 1) {
        return 0;
    }

    // separate list into two equal-sized lists
    ReferenceHolder<QoreListNode> left(new QoreListNode(autoTypeInfo), xsink);
    ReferenceHolder<QoreListNode> right(new QoreListNode(autoTypeInfo), xsink);
    qore_list_private* l = left->priv;
    qore_list_private* r = right->priv;
    size_t mid = length / 2;
    // the storage of the halves and the copies that a move stores are made before the entries are moved to them:
    // the halves do not own the entries until the length of this list is set to 0 below, so a std::bad_alloc while
    // they were filled released entries that this list still held, and its caller released them again (qore#8468)
    l->reserve(mid);
    r->reserve(length - mid);
    if (copy_weak) {
        copyWeakSharedEntries(0, length);
    }
    {
        size_t i = 0;
        for (; i < mid; ++i) {
            l->pushInternShared(entry[i]);
        }
        for (; i < length; ++i) {
            r->pushInternShared(entry[i]);
        }
    }

    // set length to 0 - the temporary lists own the entry references now
    length = 0;

    obj_count = 0;

    // mergesort the two lists
    if (l->mergesort(fr, ascending, xsink, false) || r->mergesort(fr, ascending, xsink, false)) {
        return -1;
    }

    // merge the resulting lists
    // use offsets and getAndClear() to avoid moving a lot of memory around
    size_t li = 0, ri = 0;
    while ((li < l->length) && (ri < r->length)) {
        QoreValue lv = l->entry[li];
        QoreValue rv = r->entry[ri];
        int rc;
        if (fr) {
            safe_qorelist_t args(do_args(lv, rv), xsink);
            ValueHolder result(fr->invoke(*args, xsink), xsink);
            if (*xsink) {
                return -1;
            }
            rc = (int)result->getAsBigInt();
        } else {
            rc = QoreLogicalComparisonOperatorNode::doComparison(lv, rv, xsink);
            if (*xsink) {
                return -1;
            }
        }
        if ((ascending && rc <= 0)
            || (!ascending && rc >= 0)) {
            pushInternShared(l->getAndClear(li++));
        } else {
            pushInternShared(r->getAndClear(ri++));
        }
    }

    // only one list will have entries left...
    while (li < l->length) {
        pushInternShared(l->getAndClear(li++));
    }
    while (ri < r->length) {
        pushInternShared(r->getAndClear(ri++));
    }

    //printd(5, "List::mergesort() EXIT this: %p, length: %d\n", this, length);

    return 0;
}

// quicksort for controlled and interruptible sorts (unstable)
/** FIXME: uses excessive stack
*/
int qore_list_private::qsort(const ResolvedCallReferenceNode* fr, size_t left, size_t right, bool ascending,
        ExceptionSink* xsink) {
#ifdef QORE_MANAGE_STACK
    // issue #4355 this quicksort algorithm can result in stack exhaustion
    if (check_stack(xsink)) {
        return -1;
    }
#endif

    size_t l_hold = left;
    size_t r_hold = right;
    QoreValue pivot = entry[left];

    while (left < right) {
        while (true) {
            int rc;
            if (fr) {
                safe_qorelist_t args(do_args(entry[right], pivot), xsink);
                ValueHolder rv(fr->invoke(*args, xsink), xsink);
                if (*xsink) {
                    entry[left] = pivot;
                    return -1;
                }
                rc = (int)rv->getAsBigInt();
            } else {
                rc = QoreLogicalComparisonOperatorNode::doComparison(entry[right], pivot, xsink);
                if (*xsink) {
                    entry[left] = pivot;
                    return -1;
                }
            }
            if ((left < right)
                && ((rc >= 0 && ascending)
                    || (rc < 0 && !ascending))) {
                --right;
            } else {
                break;
            }
        }

        if (left != right) {
            entry[left] = entry[right];
            ++left;
        }

        while (true) {
            int rc;
            if (fr) {
                safe_qorelist_t args(do_args(entry[left], pivot), xsink);
                ValueHolder rv(fr->invoke(*args, xsink), xsink);
                if (*xsink) {
                    entry[right] = pivot;
                    return -1;
                }
                rc = (int)rv->getAsBigInt();
            } else {
                rc = QoreLogicalComparisonOperatorNode::doComparison(entry[left], pivot, xsink);
                if (*xsink) {
                    entry[right] = pivot;
                    return -1;
                }
            }
            if ((left < right)
                && ((rc <= 0 && ascending)
                    || (rc > 0 && !ascending))) {
                ++left;
            } else {
                break;
            }
        }

        if (left != right) {
            entry[right] = entry[left];
            --right;
        }
    }
    entry[left] = pivot;
    size_t t_left = left;
    left = l_hold;
    right = r_hold;
    int rc = 0;
    if (left < t_left) {
        rc = qsort(fr, left, t_left - 1, ascending, xsink);
    }
    if (!rc && right > t_left) {
        rc = qsort(fr, t_left + 1, right, ascending, xsink);
    }
    return rc;
}

QoreListNode* QoreListNode::sort(const ResolvedCallReferenceNode* fr, ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        // issue #4355: our quicksort algorithm can exhaust the stack with larger lists
        // use mergesort for lists > 1000 elements
        if (priv->length > QORE_QUICKSORT_LIMIT) {
            if (rv->priv->mergesort(fr, true, xsink)) {
                return nullptr;
            }
        } else {
            if (rv->priv->qsort(fr, 0, priv->length - 1, true, xsink)) {
                return nullptr;
            }
        }
    }

    return rv.release();
}

QoreListNode* QoreListNode::sortStable(ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        if (rv->priv->mergesort(0, true, xsink)) {
            return nullptr;
        }
    }

    return rv.release();
}

QoreListNode* QoreListNode::sortDescendingStable(ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        if (rv->priv->mergesort(0, false, xsink)) {
            return nullptr;
        }
    }

    return rv.release();
}

QoreListNode* QoreListNode::sortDescendingStable(const ResolvedCallReferenceNode* fr, ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        if (rv->priv->mergesort(fr, false, xsink)) {
            return nullptr;
        }
    }

    return rv.release();
}

QoreListNode* QoreListNode::sortStable(const ResolvedCallReferenceNode* fr, ExceptionSink* xsink) const {
    // a new value, which can be changed also when this list was freed
    ReferenceHolder<QoreListNode> rv(priv->copyValue(), xsink);
    if (priv->length) {
        if (rv->priv->mergesort(fr, true, xsink)) {
            return nullptr;
        }
    }

    return rv.release();
}

#ifdef DEBUG
std::atomic<qore_dbg_container_free_hook_t> qore_dbg_container_free_hook{nullptr};
#endif

namespace {
// the nesting depth of the lists and hashes whose entries this thread is freeing recursively
thread_local unsigned container_free_depth = 0;

// a list or hash whose entries are freed by free_nested_containers()
struct ContainerFreeFrame {
    AbstractQoreNode* container;
    // the index of the next entry of a list
    size_t next;
};

// the stack of the innermost free_nested_containers() call in this thread, if any
thread_local std::vector<ContainerFreeFrame>* container_free_stack = nullptr;
// the list or hash entry that the innermost free_nested_containers() call is freeing, if any
thread_local const AbstractQoreNode* container_free_entry = nullptr;

// frees the entries of a list or hash and of its nested lists and hashes in depth-first order without recursion
void free_nested_containers(AbstractQoreNode* container, ExceptionSink* xsink) {
    std::vector<ContainerFreeFrame> stack;
    stack.push_back({container, 0});

    // an object destructor can free containers with another loop
    struct StackHelper {
        std::vector<ContainerFreeFrame>* previous;
        explicit StackHelper(std::vector<ContainerFreeFrame>* current) : previous(container_free_stack) {
            container_free_stack = current;
        }
        ~StackHelper() {
            container_free_stack = previous;
        }
    } stackHelper(&stack);

    while (!stack.empty()) {
        // freeing an entry can push its list or hash on the stack, so the frame is not used after that
        ContainerFreeFrame& frame = stack.back();
        AbstractQoreNode* c = frame.container;
        if (c->getType() == NT_LIST) {
            QoreListNode* l = static_cast<QoreListNode*>(c);
            if (!qore_list_private::freeNextEntry(*l, frame.next, xsink)) {
                stack.pop_back();
                qore_list_private::finishFree(*l);
            }
        } else {
            assert(c->getType() == NT_HASH);
            QoreHashNode* h = static_cast<QoreHashNode*>(c);
            if (!qore_hash_private::freeNextMember(*h, xsink)) {
                stack.pop_back();
                qore_hash_private::finishFree(*h);
            }
        }
    }
}
}

qore_container_free_helper::qore_container_free_helper(AbstractQoreNode* container, ExceptionSink* xsink) {
    assert(container->getType() == NT_LIST || container->getType() == NT_HASH);
    if (container_free_entry == container) {
        // the entry is freed by the loop that is freeing its container
        container_free_entry = nullptr;
        container_free_stack->push_back({container, 0});
        recursive = false;
    } else if (container_free_depth >= QORE_CONTAINER_FREE_RECURSION_DEPTH) {
        free_nested_containers(container, xsink);
        recursive = false;
    } else {
        ++container_free_depth;
        recursive = true;
    }
}

qore_container_free_helper::~qore_container_free_helper() {
    if (recursive) {
        assert(container_free_depth);
        --container_free_depth;
    }
}

void qore_container_free_helper::freeEntry(QoreValue& entry, ExceptionSink* xsink) {
    qore_type_t t = entry.getType();
    if (t == NT_LIST || t == NT_HASH) {
        container_free_entry = entry.getInternalNode();
        entry.discard(xsink);
        container_free_entry = nullptr;
    } else {
        entry.discard(xsink);
    }
}

// does a deep dereference
bool QoreListNode::derefImpl(ExceptionSink* xsink) {
    // A list that was already freed was referenced again through a weak reference, which keeps the node allocated
    // after its last reference is released.  Only what it was given since is freed: the weak reference that its
    // first release dropped must not be dropped again, which would delete the node under its weak holders.
    if (priv->freed) {
        for (size_t i = 0; i < priv->length; ++i) {
            priv->entry[i].discard(xsink);
        }
        priv->length = 0;
        // the last reference of a freed list: its weak holders released theirs (qore#7163; see QoreContainerWeakRefs)
        assert(!priv->weakRefs.reference_count());
        return true;
    }
    // taken before the entries are freed, directly or by free_nested_containers(): a destructor of an entry can take a
    // reference to the list through a weak holder (qore#7163; see QoreContainerWeakRefs)
    if (priv->weakRefs.hasHolders()) [[unlikely]] {
        priv->weak_hold = true;
        ref();
#ifdef DEBUG
        // the free of a list that has weak holders starts; see dbg_hold_container_free()
        if (qore_dbg_container_free_hook_t hook = qore_dbg_container_free_hook.load()) {
            hook("list");
        }
#endif
    }
    qore_container_free_helper cfh(this, xsink);
    if (cfh.freeEntries()) {
        for (size_t i = 0; i < priv->length; ++i) {
            priv->entry[i].discard(xsink);
        }
        qore_list_private::finishFree(*this);
    }
    return false;
}

// documented in qore_list_private.h
bool qore_list_private::releaseForReuse(QoreListNode& list, ExceptionSink* xsink, size_t max_allocated) {
    qore_list_private* p = list.priv;
    // the reference count is read inline, as QoreReferenceCounter::reference_count() reads it, without the call of
    // that exported function (qore#7917)
    if (!p->implicit_argv || list.references.load() != 1 || p->freed || !p->valid
            || p->weak_pinned.load(std::memory_order_relaxed) || p->weak_holders.load(std::memory_order_relaxed)
            || p->weakRefs.hasHolders() || p->eval_pos_map
            // only storage of the size of a new list's is kept (a list that code kept and grew is freed), or of the
            // size given (the larger spare list of a thread for calls of many arguments, see thread_take_call_args())
            || p->allocated > max_allocated) {
        return false;
    }
    // values that own nothing (ints, floats, bools, NOTHING...) need no release: a list of only such values (the element
    // of a map over a list of ints, for example) is emptied without the depth of the container frees, which only nested
    // containers use, and without the release of each value (qore#7917); an enum value owns a reference to its
    // declaration without a node, and needsRef() is true for it as for a node
    size_t first_node = 0;
    while (first_node < p->length && !p->entry[first_node].needsRef()) {
        ++first_node;
    }
    if (first_node < p->length) {
        // a list whose values the last release would leave to the loop of free_nested_containers() is released by it,
        // so that its values are released when they would be (see qore_container_free_helper)
        unsigned& depth = container_free_depth;
        if (depth >= QORE_CONTAINER_FREE_RECURSION_DEPTH) {
            return false;
        }
        // the values are released as QoreListNode::derefImpl() releases them with a qore_container_free_helper that
        // frees them itself
        ++depth;
        for (size_t i = first_node; i < p->length; ++i) {
            p->entry[i].discard(xsink);
        }
        assert(depth);
        --depth;
    }
    p->length = 0;
    p->obj_count = 0;
    // as a new list (see thread_push_single_implicit_arg())
    p->complexTypeInfo = autoListTypeInfo;
    // the storage is charged again when the list is reused (see prepareReuse())
    p->sb.release();
    // code that a destructor ran while the values were released and that took a reference to the list (the thread's
    // current implicit arguments) keeps it: it is not reused, and the caller releases its own reference
    return list.references.load() == 1;
}

size_t QoreListNode::size() const {
    return priv->length;
}

bool QoreListNode::empty() const {
    return !priv->length;
}

QoreValue QoreListNode::min(ExceptionSink* xsink) const {
    if (!priv->length) {
        return QoreValue();
    }
    QoreValue rv = priv->entry[0];

    for (size_t i = 1; i < priv->length; ++i) {
        QoreValue v = priv->entry[i];
        if (QoreLogicalLessThanOperatorNode::doLessThan(v, rv, xsink)) {
            rv = v;
        }
        if (*xsink) {
            return QoreValue();
        }
    }
    return rv.refSelf();
}

QoreValue QoreListNode::max(ExceptionSink* xsink) const {
    if (!priv->length) {
        return QoreValue();
    }
    QoreValue rv = priv->entry[0];

    for (size_t i = 0; i < priv->length; ++i) {
        QoreValue v = priv->entry[i];

        if (QoreLogicalGreaterThanOperatorNode::doGreaterThan(v, rv, xsink)) {
            rv = v;
        }
        if (*xsink) {
            return QoreValue();
        }
    }
    return rv.refSelf();
}

QoreValue QoreListNode::min(const ResolvedCallReferenceNode* fr, ExceptionSink* xsink) const {
    if (!priv->length) {
        return QoreValue();
    }
    QoreValue rv = priv->entry[0];

    for (size_t i = 1; i < priv->length; ++i) {
        QoreValue v = priv->entry[i];

        safe_qorelist_t args(do_args(v, rv), xsink);
        ValueHolder result(fr->invoke(*args, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (result->getAsBigInt() < 0) {
            rv = v;
        }
    }
    return rv.refSelf();
}

QoreValue QoreListNode::max(const ResolvedCallReferenceNode* fr, ExceptionSink* xsink) const {
    if (!priv->length) {
        return QoreValue();
    }
    QoreValue rv = priv->entry[0];

    for (size_t i = 1; i < priv->length; ++i) {
        QoreValue v = priv->entry[i];

        safe_qorelist_t args(do_args(v, rv), xsink);
        ValueHolder result(fr->invoke(*args, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (result->getAsBigInt() > 0) {
            rv = v;
        }
    }
    return rv.refSelf();
}

QoreListNode* QoreListNode::reverse() const {
    QoreListNode* l = priv->getCopy();
    l->priv->resize(priv->length);
    l->priv->obj_count = priv->obj_count;
    for (size_t i = 0; i < priv->length; ++i) {
        l->priv->entry[i] = priv->entry[priv->length - i - 1].refSelf();
    }
    return l;
}

int QoreListNode::getAsString(QoreString &str, int foff, ExceptionSink* xsink) const {
    // formatting recurses with the nesting of the value, which is unbounded
    if (xsink && q_check_stack(xsink)) {
        return -1;
    }

    // applies any format bounds active in this thread; when bounds are active, a recursive reference is rendered
    // as an alias to the anchor rendered with the container, so this check is made before the recursion check
    QoreFormatBoundsHelper fbh(str, this, empty() ? "[]" : "[...]");
    if (fbh.elided()) {
        return 0;
    }

    QoreContainerHelper cch(this);
    if (!cch) {
        str.sprintf("[ERROR: recursive reference to list %p]", this);
        return 0;
    }

    if (foff == FMT_YAML_SHORT) {
        str.concat('[');
        ConstListIterator li(this);
        size_t count = 0;
        while (li.next()) {
            if (fbh.elideElements(str, count, size())) {
                break;
            }
            QoreValue n = li.getValue();
            if (n.getAsString(str, foff, xsink))
                return -1;
            if (!li.last()) {
                str.concat(", ");
            }
            ++count;
        }
        str.concat(']');
        return 0;
    }

    if (foff <= FMT_YAML_LONG) {
        // Multi-line YAML format; indent encoded as FMT_YAML_LONG - foff
        int indent = FMT_YAML_LONG - foff;
        if (!size()) {
            if (indent > 0)
                str.addch(' ', indent);
            str.concat("[]");
            return 0;
        }
        ConstListIterator li(this);
        size_t count = 0;
        while (li.next()) {
            if (fbh.elideElements(str, count, size())) {
                break;
            }
            ++count;
            if (indent > 0)
                str.addch(' ', indent);
            str.concat('-');
            QoreValue v = li.getValue();
            qore_type_t vtype = v.getType();
            if ((vtype == NT_LIST && !v.get<const QoreListNode>()->empty()) || vtype == NT_OBJECT) {
                // List or object value: newline then indented content; an empty list is a simple value ("- []"),
                // formatted below, as it is elsewhere (qore#7997)
                str.concat('\n');
                if (v.getAsString(str, foff - 2, xsink))
                    return -1;
            } else if (vtype == NT_HASH && !v.get<const QoreHashNode>()->empty()) {
                // Check if this is a simple single-key hash with non-complex value; an empty hash is a simple value
                // ("- {}"), formatted below (qore#7936)
                const QoreHashNode* h = v.get<const QoreHashNode>();
                if (h->size() == 1) {
                    ConstHashIterator hi(h);
                    hi.next();
                    QoreValue hv = hi.get();
                    qore_type_t hvtype = hv.getType();
                    if (!q_yaml_block_value(hvtype) || q_yaml_empty_container(hv)) {
                        // Simple single-key hash: output inline "- key: value"; an empty container is inline too
                        // ("- key: []"), as in a hash of several keys (qore#7997)
                        str.concat(' ');
                        q_concat_yaml_key(str, hi.getKey());
                        str.concat(": ");
                        if (hv.getAsString(str, FMT_YAML_SHORT, xsink))
                            return -1;
                    } else {
                        // Single-key hash with complex value: newline then indented
                        str.concat('\n');
                        if (v.getAsString(str, foff - 2, xsink))
                            return -1;
                    }
                } else {
                    // Multi-key hash: first key inline, rest indented on new lines; a key is only read for a position that
                    // the iterator has reached (qore#7936)
                    str.concat(' ');
                    ConstHashIterator hhi(h);
                    bool first = true;
                    while (hhi.next()) {
                        if (!first) {
                            str.concat('\n');
                            str.addch(' ', indent + 2);
                        }
                        first = false;
                        q_concat_yaml_key(str, hhi.getKey());
                        str.concat(':');
                        // the value as in a hash that is not in a list: an empty container is inline ("a: {}"), a
                        // container with entries on lines of its own (qore#7997)
                        if (q_yaml_block_entry_value(str, hhi.get(), foff - 4, xsink)) {
                            return -1;
                        }
                    }
                }
            } else {
                // Simple value: space then value in YAML short format
                str.concat(' ');
                if (v.getAsString(str, FMT_YAML_SHORT, xsink))
                    return -1;
            }
            if (!li.last())
                str.concat('\n');
        }
        return 0;
    }

    if (!size()) {
        qore_string_private::get(str)->concatAsciiName(EmptyListString);
        return 0;
    }
    str.concat("list: (");

    if (foff != FMT_NONE) {
        str.sprintf("%lu element%s)\n", priv->length, priv->length == 1 ? "" : "s");
    }

    for (size_t i = 0; i < priv->length; ++i) {
        if (fbh.elideElements(str, i, priv->length)) {
            break;
        }
        if (foff != FMT_NONE) {
            str.addch(' ', foff + 2);
            str.sprintf("[%lu]=", i);
        }

        QoreValue n = priv->entry[i];
        if (n.getAsString(str, foff != FMT_NONE ? foff + 2 : foff, xsink)) {
            return -1;
        }

        if (i != (priv->length - 1)) {
            if (foff != FMT_NONE) {
                str.concat('\n');
            }
            else {
                str.concat(", ");
            }
        }
    }
    if (foff == FMT_NONE) {
        str.concat(')');
    }

    return 0;
}

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using this function directly
QoreString *QoreListNode::getAsString(bool &del, int foff, ExceptionSink* xsink) const {
    del = false;
    if (!priv->length && foff != FMT_YAML_SHORT && foff > FMT_YAML_LONG) {
        return &EmptyListString;
    }

    TempString rv(new QoreString);
    if (getAsString(*(*rv), foff, xsink)) {
        return nullptr;
    }

    del = true;
    return rv.release();
}

bool QoreListNode::getAsBoolImpl() const {
    // check if we should do perl-style boolean evaluation
    if (qore_get_native_semantic_policy().strictBoolean()) {
        return false;
    }
    return !empty();
}

ListIterator::ListIterator(QoreListNode* lst, size_t n_pos) : l(lst) {
    set(n_pos);
}

ListIterator::ListIterator(QoreListNode& lst, size_t n_pos) : l(&lst) {
    set(n_pos);
}

bool ListIterator::next() {
    if (++pos == (qore_offset_t)l->size()) {
        pos = -1;
        return false; // finished
    }
    return true;
}

bool ListIterator::prev() {
    if (l->empty())
        return false; // empty
    if (pos == -1) {
        pos = l->size() - 1;
        return true;
    }
    if (!pos) {
        pos = -1;
        return false; // finished
    }
    --pos;
    return true;
}

int ListIterator::set(size_t n_pos) {
    if (n_pos >= l->size()) {
        pos = -1;
        return -1;
    }
    pos = n_pos;
    return 0;
}

QoreValue ListIterator::getValue() const {
    return l->retrieveEntry(pos);
}

QoreValue ListIterator::getReferencedValue() const {
    return l->retrieveEntry(pos).refSelf();
}

bool ListIterator::last() const {
    return (bool)(pos == (qore_offset_t)(l->size() - 1));
}

bool ListIterator::first() const {
    return !pos;
}

ConstListIterator::ConstListIterator(const QoreListNode* lst, size_t n_pos) : l(lst) {
    set(n_pos);
}

ConstListIterator::ConstListIterator(const QoreListNode& lst, size_t n_pos) : l(&lst) {
    set(n_pos);
}

bool ConstListIterator::next() {
    if (++pos == (qore_offset_t)l->size()) {
        pos = -1;
        return false; // finished
    }
    return true;
}

bool ConstListIterator::prev() {
    if (l->empty())
        return false; // empty
    if (pos == -1) {
        pos = l->size() - 1;
        return true;
    }
    if (!pos) {
        pos = -1;
        return false; // finished
    }
    --pos;
    return true;
}

int ConstListIterator::set(size_t n_pos) {
    if (n_pos >= l->size()) {
        pos = -1;
        return -1;
    }
    pos = n_pos;
    return 0;
}

const QoreValue ConstListIterator::getValue() const {
    return l->retrieveEntry(pos);
}

QoreValue ConstListIterator::getReferencedValue() const {
    return l->retrieveEntry(pos).refSelf();
}

bool ConstListIterator::last() const {
    return (bool)(pos == (qore_offset_t)(l->size() - 1));
}

bool ConstListIterator::first() const {
    return !pos;
}

void ConstListIterator::reset() {
    pos = -1;
}

QoreListNode* QoreListNode::listRefSelf() const {
    ref();
    return const_cast<QoreListNode*>(this);
}

int QoreListNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    assert(value);
    parse_context.typeInfo = priv->getTypeInfo();
    return 0;
}

const QoreTypeInfo* QoreListNode::getValueTypeInfo() const {
    return priv->getValueTypeInfo();
}

const QoreTypeInfo* QoreListNode::getTypeInfo() const {
    return priv->getTypeInfo();
}

void QoreListNode::weakRef() {
    if (priv->weakRefs.refFromZero()) [[unlikely]] {
        // a freed list whose weak holders released their reference, given a weak holder again by code that holds a
        // reference to it: the holders take a reference again (qore#7163; see QoreContainerWeakRefs)
        assert(priv->freed && priv->weak_hold);
        ref();
    }
}

namespace {
// releases the reference that the weak holders of a freed list took (qore#7163; see QoreContainerWeakRefs)
QORE_INTERN_NOINLINE void release_list_weak_hold(QoreListNode* l) {
    ExceptionSink xsink;
    l->deref(&xsink);
}
}

bool QoreListNode::weakDeref() {
    bool b = priv->weakDeref();
    if (b) {
        // the last weak reference, which a freed list's weak holders release after the list released its own: the
        // node is deleted by the release of its last reference (qore#7163; see QoreContainerWeakRefs)
        assert(priv->weak_hold);
        release_list_weak_hold(this);
    }
    return b;
}
