/*
    QoreHashObjectDereferenceOperatorNode.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreLogicalAndOperatorNode.h"
#include "qore/intern/QoreLogicalNotOperatorNode.h"
#include "qore/intern/QoreLogicalOrOperatorNode.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/LocalVar.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreHashObjectDereferenceOperatorNode_op_str_storage(
    ". or {} operator expression");
QoreString& QoreHashObjectDereferenceOperatorNode::op_str = QoreHashObjectDereferenceOperatorNode_op_str_storage.value;

void qore_warn_hash_member_truth_test(QoreProgram* pgm, const QoreValue& condition) {
    if (!condition.hasNode()) {
        return;
    }

    if (const QoreLogicalNotOperatorNode* logical_not
            = dynamic_cast<const QoreLogicalNotOperatorNode*>(condition.getInternalNode())) {
        qore_warn_hash_member_truth_test(pgm, logical_not->getExp());
        return;
    }
    if (const QoreLogicalAndOperatorNode* logical_and
            = dynamic_cast<const QoreLogicalAndOperatorNode*>(condition.getInternalNode())) {
        qore_warn_hash_member_truth_test(pgm, logical_and->getLeft());
        qore_warn_hash_member_truth_test(pgm, logical_and->getRight());
        return;
    }
    if (const QoreLogicalOrOperatorNode* logical_or
            = dynamic_cast<const QoreLogicalOrOperatorNode*>(condition.getInternalNode())) {
        qore_warn_hash_member_truth_test(pgm, logical_or->getLeft());
        qore_warn_hash_member_truth_test(pgm, logical_or->getRight());
        return;
    }

    const QoreHashObjectDereferenceOperatorNode* member
        = dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(condition.getInternalNode());
    if (!member) {
        return;
    }

    const QoreTypeInfo* owner_type = member->getOwnerTypeInfo();
    const QoreTypeInfo* value_type = member->getTypeInfo();
    QoreValue key_value = member->getRight();
    if (!QoreTypeInfo::hasType(owner_type)
            || !QoreTypeInfo::parseAccepts(hashTypeInfo, owner_type)
            || QoreTypeInfo::parseAccepts(objectTypeInfo, owner_type)
            || !QoreTypeInfo::hasType(value_type)
            || (!QoreTypeInfo::getReturnComplexHashOrNothing(value_type)
                && !QoreTypeInfo::getReturnComplexListOrNothing(value_type))
            || key_value.getType() != NT_STRING) {
        return;
    }

    QoreStringValueHelper key(key_value);
    QoreStringMaker suggestion("hasKey(\"%s\")", key->c_str());
    QoreDiagnosticMetadata metadata("HASH-MEMBER-TRUTHINESS",
        "a hash member truth test cannot distinguish an absent key from a present empty container; use hasKey() "
        "when key presence carries the meaning");
    metadata.addFact("key", key->c_str());
    metadata.addFact("valueType", QoreTypeInfo::getName(value_type));
    metadata.addFact("test", "truthiness");
    metadata.addSuggestion(suggestion.c_str());
    metadata.addFix("replace the truth test with hasKey() if presence is intended", "review-required");
    QoreStringNode* desc = new QoreStringNodeMaker("truth-testing hash member '%s' cannot distinguish an absent "
        "key from a present empty hash or list; use hasKey(\"%s\") if key presence is intended", key->c_str(),
        key->c_str());
    qore_program_private::makeParseWarning(pgm, *member->loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP", desc,
        metadata);
}

int QoreHashObjectDereferenceOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    const QoreTypeInfo* serializedTypeInfo = typeInfo;

    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    // check iterator expression
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* lti = parse_context.typeInfo;
    ownerTypeInfo = lti;

    // Preserve the PF_NARROWED_TYPE flag if set during left side parsing
    fh.preserveFlags(PF_NARROWED_TYPE);

    bool for_assignment = parse_context.pflag & PF_FOR_ASSIGNMENT;
    if (!err && for_assignment) {
        int lvalue_err = check_lvalue(left);
        if (lvalue_err) {
            // -2: the error has been reported
            if (lvalue_err == -1) {
                parse_error(*loc, "expression used for assignment requires an lvalue, got '%s' instead",
                    left.getTypeName());
            }
            err = -1;
        }
    }

    parse_context.typeInfo = nullptr;
    {
        QoreParseContextFlagHelper fh0(parse_context);
        fh0.unsetFlags(PF_FOR_ASSIGNMENT);
        QoreParseContextAnalysisHelper ah(parse_context);
        // the key or index is read also when the lvalue operand of the reference, delete or remove operator is not
        // (qore#5937)
        QoreParseContextFlagScope key_read(parse_context, PF_LVALUE_NOT_READ, QoreParseContextFlagScope::Clear());
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* rti = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    slice = QoreTypeInfo::isType(rti, NT_LIST);

    // a member used with self.member in its own initialization expression has no value yet (qore#526)
    if (left.getType() == NT_VARREF && right.getType() == NT_STRING) {
        const VarRefNode* vrn = left.get<const VarRefNode>();
        if (vrn->getType() == VT_LOCAL && vrn->ref.id && vrn->ref.id->isSelf()) {
            QoreStringDataHelper name(right);
            QoreParseInitializerTarget::parseUse(parse_get_class(), name.c_str(), loc);
        }
    }

    printd(5, "QoreHashObjectDereferenceOperatorNode::parseInitImpl() l: %p %s r: %p %s\n", lti,
        QoreTypeInfo::getName(lti), rti, QoreTypeInfo::getName(rti));

    const QoreTypeInfo* complexKeyTypeInfo = nullptr;

    if (QoreTypeInfo::hasType(lti)) {
        bool can_be_obj = QoreTypeInfo::parseAccepts(objectTypeInfo, lti);
        bool can_be_hash = QoreTypeInfo::parseAccepts(hashTypeInfo, lti);

        bool is_obj = can_be_obj ? QoreTypeInfo::isType(lti, NT_OBJECT) : false;
        bool is_hash = can_be_hash ? QoreTypeInfo::isType(lti, NT_HASH) : false;

        const QoreClass* qc = QoreTypeInfo::getReturnClass(lti);
        // see if we can check for legal access
        if (qc && right) {
            bool only_class = (bool)QoreTypeInfo::getUniqueReturnClass(lti);
            qore_type_t rt = right.getType();
            if (rt == NT_STRING) {
                QoreStringValueHelper member_str(right);
                const char* member = member_str->c_str();
                if (qore_class_private::parseCheckMemberAccess(*qc, loc, member, parse_context.typeInfo,
                    parse_context.pflag) && !err) {
                    err = -1;
                }
                parse_context.typeInfo = qore_substitute_type_params_if_needed(parse_context.typeInfo, lti);
                if (!only_class && QoreTypeInfo::hasType(parse_context.typeInfo)) {
                    parse_context.typeInfo = get_or_nothing_type_check(parse_context.typeInfo);
                }
            } else if (rt == NT_LIST) { // check object slices as well if strings are available
                ConstListIterator li(right.get<const QoreListNode>());
                while (li.next()) {
                    QoreValue member_val = li.getValue();
                    if (member_val.getType() == NT_STRING) {
                        QoreStringValueHelper member_str(member_val);
                        const char* member = member_str->c_str();
                        const QoreTypeInfo* mti = nullptr;
                        if (qore_class_private::parseCheckMemberAccess(*qc, loc, member, mti, parse_context.pflag)
                            && !err) {
                            err = -1;
                        }
                    }
                }
                parse_context.typeInfo = only_class ? autoHashTypeInfo : autoHashOrNothingTypeInfo;
            }
        } else {
            const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(lti);
            if (hd) {
                if (right) {
                    bool only_hashdecl = (bool)QoreTypeInfo::getUniqueReturnHashDecl(lti);
                    qore_type_t rt = right.getType();
                    if (rt == NT_STRING) {
                        QoreStringValueHelper member_str(right);
                        const char* member = member_str->c_str();
                        if (typed_hash_decl_private::get(*hd)->parseCheckMemberAccess(loc, member,
                            parse_context.typeInfo, parse_context.pflag) && !err) {
                            err = -1;
                        }
                        parse_context.typeInfo = qore_substitute_type_params_if_needed(parse_context.typeInfo, lti);
                        if (!only_hashdecl && QoreTypeInfo::hasType(parse_context.typeInfo)) {
                            parse_context.typeInfo = get_or_nothing_type_check(parse_context.typeInfo);
                        }
                    } else if (rt == NT_LIST) { // check object slices as well if strings are available
                        ConstListIterator li(right.get<const QoreListNode>());
                        while (li.next()) {
                            QoreValue member_val = li.getValue();
                            if (member_val.getType() == NT_STRING) {
                                QoreStringValueHelper member_str(member_val);
                                const char* member = member_str->c_str();
                                const QoreTypeInfo* mti = nullptr;
                                if (typed_hash_decl_private::get(*hd)->parseCheckMemberAccess(loc, member, mti,
                                    parse_context.pflag)
                                    && !err) {
                                    err = -1;
                                }
                                mti = qore_substitute_type_params_if_needed(mti, lti);
                            }
                        }
                        // issue #3882: taking a slice of a hashdecl returns a hashdecl
                        parse_context.typeInfo = hd->getTypeInfo(!only_hashdecl);
                    }
                }
            } else {
                // issue #2115 when dereferencing a hash, we could get also NOTHING when the requested key value is
                // not present
                // issue #5765 use getReturnComplexHashOrNothing to handle or-nothing types (e.g., *hash<string, int>)
                // so that nested member access like h.a.a preserves type information for parse-time checking
                complexKeyTypeInfo = get_or_nothing_type_check(QoreTypeInfo::getReturnComplexHashOrNothing(lti));
            }
        }

        // if we are taking a slice of an object or a hash, then the return type is a hash
        if (!parse_context.typeInfo && QoreTypeInfo::hasType(rti)) {
            if (QoreTypeInfo::isType(rti, NT_LIST) && (is_obj || is_hash))
                parse_context.typeInfo = complexKeyTypeInfo ? lti : autoHashTypeInfo;
            else if (complexKeyTypeInfo && !QoreTypeInfo::parseReturns(rti, NT_LIST))
                parse_context.typeInfo = complexKeyTypeInfo;
        }

        // if we are trying to convert to a hash
        if (for_assignment) {
            // only throw a parse exception if parse exceptions are enabled
            if (!can_be_hash && !can_be_obj) {
                if (qore_program_ops(getProgram()).getParseExceptionSink()) {
                    QoreStringNode* edesc = new QoreStringNode("cannot convert lvalue defined as ");
                    QoreTypeInfo::getThisType(lti, *edesc);
                    edesc->sprintf(" to a hash using the '.' or '{}' operator in an assignment expression");
                    qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", edesc);
                }
                if (!err) {
                    err = -1;
                }
            }
        } else if (!can_be_hash && !can_be_obj) {
            QoreStringNode* edesc = new QoreStringNode("left-hand side of the expression with the '.' or '{}' " \
                "operator is ");
            QoreTypeInfo::getThisType(lti, *edesc);
            edesc->concat(" and so this expression will always return NOTHING; the '.' or '{}' operator only " \
                "returns a value with hashes and objects");
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                edesc);
            parse_context.typeInfo = nothingTypeInfo;
        }
    }

    printd(5, "QoreHashObjectDereferenceOperatorNode::parseInitImpl() rightTypeInfo: %s " \
        "!rightTypeInfo->canConvertToScalar(): %d !listTypeInfo->parseAccepts(rightTypeInfo): %d\n",
        QoreTypeInfo::getName(rti), !QoreTypeInfo::canConvertToScalar(rti),
        !QoreTypeInfo::parseAccepts(listTypeInfo, rti));

    //printd(5, "QoreHashObjectDereferenceOperatorNode::parseInitImpl() l: '%s' r: '%s' -> '%s'\n",
    //  QoreTypeInfo::getName(lti), QoreTypeInfo::getName(rti), QoreTypeInfo::getName(parse_context.typeInfo));

    // issue a warning if the right side of the expression cannot be converted to a string
    // and can not be a list (for a slice)
    if (!QoreTypeInfo::canConvertToScalar(rti) && !QoreTypeInfo::parseAccepts(listTypeInfo, rti)) {
        // FIXME: should be "non-string-or-list warning"
        rti->doNonStringWarning(loc, "the right side of the expression with the '.' or '{}' operator is ");
    }

    if (!err && serializedTypeInfo && QoreTypeInfo::hasType(serializedTypeInfo)
            && (!QoreTypeInfo::hasType(parse_context.typeInfo)
                || QoreTypeInfo::isType(parse_context.typeInfo, NT_NOTHING))) {
        parse_context.typeInfo = serializedTypeInfo;
    }
    typeInfo = parse_context.typeInfo;
    // a member declared as a reference is read as the value that the reference names, of whatever type it is (see
    // VarRefNode::parseNoteNarrowedType())
    if (QoreTypeInfo::isReference(typeInfo)) {
        ParseNarrowedTypeScope::note(false);
    }
    parse_context.analysis.clear();
    if (typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = typeInfo;
    }
    // A member or hash key lookup can evaluate to NOTHING at runtime even when the container and key are
    // definitely assigned (uninitialized or deleted member / missing hash key), so do not mark it
    // DefinitelyAssigned (qore#10271).
    return err;
}

//! Returns the member or the slice \a key of the value that the reference \a ref names (qore#6662)
QoreValue qore_hash_object_deref_through_reference(const QoreValue& ref,
        const QoreValue& key, ExceptionSink* xsink) {
    ValueHolder l(qore_read_access_base(ref, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (l->getType() == NT_HASH) {
        const QoreHashNode* h = l->get<const QoreHashNode>();
        if (key.getType() == NT_LIST) {
            return qore_hash_private::get(*h)->getSlice(key.get<const QoreListNode>(), xsink);
        }
        QoreStringNodeValueHelper k(key);
        return qore_hash_private::get(*h)->getReferencedKeyValue(**k, xsink);
    }
    if (l->getType() != NT_OBJECT) {
        return QoreValue();
    }
    QoreObject* o = const_cast<QoreObject*>(l->get<const QoreObject>());
    if (key.getType() == NT_LIST) {
        return qore_object_ops(o).getSlice(key.get<const QoreListNode>(), xsink);
    }
    QoreStringNodeValueHelper k(key);
    ValueHolder rv(o->evalMember(*k, xsink), xsink);
    return *xsink ? QoreValue() : rv.release();
}

//! the value of the operator for its evaluated operands; see QoreHashObjectDereferenceOperatorNode::evalOnValues()
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_hash_object_deref_values(const QoreValue l, const QoreValue r,
        ExceptionSink* xsink) {
    if (l.getType() == NT_HASH) {
        const QoreHashNode* h = l.get<const QoreHashNode>();

        if (r.getType() == NT_LIST)
            return qore_hash_private::get(*h)->getSlice(r.get<const QoreListNode>(), xsink);

        QoreStringNodeValueHelper key(r);
        return qore_hash_private::get(*h)->getReferencedKeyValue(**key, xsink);
    }
    if (l.getType() != NT_OBJECT) {
        // a member of a reference element is a member of the referenced value (qore#6662)
        if (l.getType() == NT_REFERENCE) {
            return qore_hash_object_deref_through_reference(l, r, xsink);
        }
        return QoreValue();
    }

    QoreObject* o = const_cast<QoreObject*>(l.get<const QoreObject>());

    if (r.getType() == NT_LIST)
        return qore_object_ops(o).getSlice(r.get<const QoreListNode>(), xsink);

    QoreStringNodeValueHelper key(r);
    ValueHolder rv(o->evalMember(*key, xsink), xsink);
    return *xsink ? QoreValue() : rv.release();
}

QoreValue QoreHashObjectDereferenceOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder lh(left, xsink);
    if (*xsink)
        return QoreValue();
    // a container read from a variable is borrowed; the key expression is evaluated after it and can assign the
    // variable another value (h{(h = x).firstKey()}), which releases the only reference to the container before it
    // is read, so the operator holds its own reference to a borrowed container while the key needs evaluation: the
    // element is read from the container that the left-hand side gave, as in every other execution mode
    ValueHolder borrowed_left(xsink);
    if (!lh.isTemp() && lh->hasNode() && right.needsEval()) {
        borrowed_left = lh->refSelf();
    }
    // a temporary read from lives until the end of the statement, so the rest of the chain can use it
    QoreStatementTempScope::holdReceiver(left, lh, xsink);
    // the key is a temporary of the statement, which lives until the statement ends (qore#5712)
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink)
        return QoreValue();

    return qore_hash_object_deref_values(*lh, *rh, xsink);
}

QoreValue QoreHashObjectDereferenceOperatorNode::evalOnValues(const QoreValue l, const QoreValue r,
        ExceptionSink* xsink) {
    return qore_hash_object_deref_values(l, r, xsink);
}
