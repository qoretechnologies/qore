/*
    ReferenceNode.h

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
#include "qore/intern/qore_program_private.h"
#include "qore/intern/RuntimeConfig.h"

#ifdef DEBUG
#include "qore/intern/QoreAllocFailure.h"
#endif

//! makes the node of a step of a reference's path that takes both operands, releasing them if the allocation fails
/** the caller gives the operands up; a std::bad_alloc leaves none of them held (qore#8958)
*/
template <class N>
static QoreValue make_path_node(const QoreProgramLocation* loc, QoreValue left, QoreValue right,
        ExceptionSink* xsink) {
    try {
#ifdef DEBUG
        qore_dbg_rt_helper_creation_fail_point();
#endif
        return QoreValue(new N(loc, left, right));
    } catch (...) {
        left.discard(xsink);
        right.discard(xsink);
        throw;
    }
}

//! makes the node of an element step of a reference's path, which names the element that \a op names
/** the caller gives the operands up; a negative index is counted from the end of the list if \a op counts it so
*/
static QoreValue make_index_path_node(const QoreProgramLocation* loc, const QoreSquareBracketsOperatorNode& op,
        QoreValue left, QoreValue right, ExceptionSink* xsink) {
    QoreValue rv = make_path_node<QoreSquareBracketsOperatorNode>(loc, left, right, xsink);
    rv.get<QoreSquareBracketsOperatorNode>()->setPathOptions(op);
    return rv;
}

//! makes the reference to the lvalue expression \a nv, which it takes over; a std::bad_alloc releases it (qore#8958)
static ReferenceNode* make_reference(QoreValue nv, const QoreTypeInfo* ref_target_type, QoreObject* self,
        const void* lvalue_id, const qore_class_private* qc, ExceptionSink* xsink) {
    try {
#ifdef DEBUG
        qore_dbg_rt_helper_creation_fail_point();
#endif
        return new ReferenceNode(nv, ref_target_type, self, lvalue_id, qc);
    } catch (...) {
        nv.discard(xsink);
        throw;
    }
}

static bool parse_lvalue_root_read_only(QoreValue n) {
    while (n.hasNode()) {
        if (n.getType() == NT_VARREF) {
            return n.get<VarRefNode>()->parseIsReadOnly();
        }
        if (n.getType() != NT_OPERATOR) {
            return false;
        }
        if (auto* op = dynamic_cast<QoreSquareBracketsOperatorNode*>(n.getInternalNode())) {
            n = op->getLeft();
            continue;
        }
        if (auto* op = dynamic_cast<QoreSquareBracketsRangeOperatorNode*>(n.getInternalNode())) {
            n = op->get(0);
            continue;
        }
        if (auto* op = dynamic_cast<QoreHashObjectDereferenceOperatorNode*>(n.getInternalNode())) {
            n = op->getLeft();
            continue;
        }
        if (auto* op = dynamic_cast<QoreCastOperatorNode*>(n.getInternalNode())) {
            n = op->getExp();
            continue;
        }
        return false;
    }
    return false;
}

IntermediateParseReferenceNode::IntermediateParseReferenceNode(const QoreProgramLocation* loc, QoreValue exp,
        const QoreTypeInfo* typeInfo, QoreObject* o, const void* lvid, const qore_class_private* n_cls)
        : ParseReferenceNode(loc, exp, typeInfo), self(o), lvalue_id(lvid), cls(n_cls) {
}

QoreValue ParseReferenceNode::doPartialEval(QoreValue n, QoreObject*& self, const void*& lvalue_id,
        const qore_class_private*& qc, ExceptionSink* xsink, ResolvedPathKeys* resolved) const {
    qore_type_t ntype = n.getType();

    //printd(5, "ParseReferenceNode::doPartialEval() this: %p type: '%s' %d '%s'\n", this, get_type_name(n), ntype,
    //  QoreTypeInfo::getName(typeInfo));

    if (ntype == NT_SELF_VARREF) {
        assert(!self);
        runtime_get_object_and_class(self, qc);
        lvalue_id = self;
        return n.refSelf();
    }

    if (ntype == NT_VARREF) {
        VarRefNode* v = n.get<VarRefNode>();
        //printd(5, "ParseReferenceNode::doPartialEval() this: %p v: '%s' type: %d\n", this, v->getName(),
        //    v->getType());
        if (v->getType() == VT_CLOSURE) {
            const char* name = v->ref.id->getName();
            ClosureVarValue* cvv = thread_get_runtime_closure_var(v->ref.id);
            //assert(QoreTypeInfo::equal(cvv->typeInfo, v->ref.id->getTypeInfo()));
            return cvv->getReference(loc, name, lvalue_id);
        }

        if (v->getType() == VT_LOCAL_TS) {
            const char* name = v->ref.id->getName();
            if (v->ref.id->isSelf()) {
                runtime_get_object_and_class(self, qc);
            }
            ClosureVarValue* cvv = thread_find_closure_var(name);
            //assert(QoreTypeInfo::equal(cvv->typeInfo, v->ref.id->getTypeInfo()));
            return cvv->getReference(loc, name, lvalue_id);
        }
    }

    if (ntype == NT_OPERATOR) {
        {
            QoreSquareBracketsOperatorNode* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(n.getInternalNode());
            if (op) {
                // the path is evaluated from the root out, as for the lvalue itself (qore#5753)
                QoreValue nl = doPartialEval(op->getLeft(), self, lvalue_id, qc, xsink, resolved);
                if (*xsink) {
                    assert(!nl);
                    return QoreValue();
                }
                ValueHolder nl_holder(nl, xsink);
                ValueEvalOptimizedRefHolder rh(xsink);
                if (resolved) {
                    assert(resolved->keys && resolved->pos < resolved->keys->size());
                    rh.setValue(resolved->keys->retrieveEntry(resolved->pos++).refSelf(), true);
                } else {
                    rh.eval(op->getRight());
                }
                if (*xsink)
                    return QoreValue();
                return make_index_path_node(loc, *op, nl_holder.release(), rh.takeReferencedValue(), xsink);
            }
        }
        {
            QoreHashObjectDereferenceOperatorNode* op =
                qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(n.getInternalNode());
            if (op) {
                // the path is evaluated from the root out, as for the lvalue itself (qore#5753)
                QoreValue nl = doPartialEval(op->getLeft(), self, lvalue_id, qc, xsink, resolved);
                if (*xsink) {
                    assert(!nl);
                    return QoreValue();
                }
                // capture the class context only on member/hash-dereference paths so plain variable
                // references pay no context-lookup cost (qore#8736)
                if (!qc) {
                    qc = runtime_get_class();
                }
                ValueHolder nl_holder(nl, xsink);
                ValueEvalOptimizedRefHolder rh(xsink);
                if (resolved) {
                    assert(resolved->keys && resolved->pos < resolved->keys->size());
                    rh.setValue(resolved->keys->retrieveEntry(resolved->pos++).refSelf(), true);
                } else {
                    rh.eval(op->getRight());
                }
                if (*xsink)
                    return QoreValue();
                return make_path_node<QoreHashObjectDereferenceOperatorNode>(loc, nl_holder.release(),
                    rh.takeReferencedValue(), xsink);
            }
        }
    }

    lvalue_id = n.getInternalNode();
    return n.refSelf();
}

QoreValue ParseReferenceNode::doPartialEval(QoreValue n, RuntimeConfig& rc, QoreObject*& self,
        const void*& lvalue_id, const qore_class_private*& qc, ExceptionSink* xsink, ResolvedPathKeys* resolved) const {
    qore_type_t ntype = n.getType();

    if (ntype == NT_SELF_VARREF) {
        assert(!self);
        if (rc.getObject()) {
            self = rc.getObject();
            qc = rc.getClass() ? rc.getClass() : runtime_get_class();
        } else {
            runtime_get_object_and_class(self, qc);
        }
        lvalue_id = self;
        return n.refSelf();
    }

    if (ntype == NT_VARREF) {
        VarRefNode* v = n.get<VarRefNode>();
        if (v->getType() == VT_CLOSURE) {
            const char* name = v->ref.id->getName();
            ClosureVarValue* cvv = thread_get_runtime_closure_var(v->ref.id);
            return cvv->getReference(loc, name, lvalue_id);
        }

        if (v->getType() == VT_LOCAL_TS) {
            const char* name = v->ref.id->getName();
            if (v->ref.id->isSelf()) {
                if (rc.getObject()) {
                    self = rc.getObject();
                    qc = rc.getClass() ? rc.getClass() : runtime_get_class();
                } else {
                    runtime_get_object_and_class(self, qc);
                }
            }
            ClosureVarValue* cvv = thread_find_closure_var(name);
            return cvv->getReference(loc, name, lvalue_id);
        }
    }

    if (ntype == NT_OPERATOR) {
        {
            QoreSquareBracketsOperatorNode* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(n.getInternalNode());
            if (op) {
                // the path is evaluated from the root out, as for the lvalue itself (qore#5753)
                QoreValue nl = doPartialEval(op->getLeft(), rc, self, lvalue_id, qc, xsink, resolved);
                if (*xsink) {
                    assert(!nl);
                    return QoreValue();
                }
                ValueHolder nl_holder(nl, xsink);
                ValueEvalOptimizedRefHolder rh(xsink);
                if (resolved) {
                    assert(resolved->keys && resolved->pos < resolved->keys->size());
                    rh.setValue(resolved->keys->retrieveEntry(resolved->pos++).refSelf(), true);
                } else {
                    rh.eval(op->getRight());
                }
                if (*xsink)
                    return QoreValue();
                return make_index_path_node(loc, *op, nl_holder.release(), rh.takeReferencedValue(), xsink);
            }
        }
        {
            QoreHashObjectDereferenceOperatorNode* op =
                qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(n.getInternalNode());
            if (op) {
                // the path is evaluated from the root out, as for the lvalue itself (qore#5753)
                QoreValue nl = doPartialEval(op->getLeft(), rc, self, lvalue_id, qc, xsink, resolved);
                if (*xsink) {
                    assert(!nl);
                    return QoreValue();
                }
                // capture the class context only on member/hash-dereference paths so plain variable
                // references pay no context-lookup cost (qore#8736)
                if (!qc) {
                    qc = rc.getClass() ? rc.getClass() : runtime_get_class();
                }
                ValueHolder nl_holder(nl, xsink);
                ValueEvalOptimizedRefHolder rh(xsink);
                if (resolved) {
                    assert(resolved->keys && resolved->pos < resolved->keys->size());
                    rh.setValue(resolved->keys->retrieveEntry(resolved->pos++).refSelf(), true);
                } else {
                    rh.eval(op->getRight());
                }
                if (*xsink)
                    return QoreValue();
                return make_path_node<QoreHashObjectDereferenceOperatorNode>(loc, nl_holder.release(),
                    rh.takeReferencedValue(), xsink);
            }
        }
    }

    lvalue_id = n.getInternalNode();
    return n.refSelf();
}

ReferenceNode* ParseReferenceNode::evalToRef(ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    //printd(5, "ParseReferenceNode::evalToRef() '%s'\n", QoreTypeInfo::getName(typeInfo));
    QoreObject* self = nullptr;
    const void* lvalue_id = nullptr;
    const qore_class_private* qc = nullptr;
    QoreValue nv = doPartialEval(lvexp, self, lvalue_id, qc, xsink);
    //printd(5, "ParseReferenceNode::evalToRef() this: %p nv: %p lvexp: %p lvalue_id: %p\n", this, nv, lvexp,
    //  lvalue_id);
    if (nv) {
        const QoreTypeInfo* refti = ref_target_type;
        return make_reference(nv, refti, self, lvalue_id, qc, xsink);
    }
    return nullptr;
}

ReferenceNode* ParseReferenceNode::evalToRef(RuntimeConfig& rc, ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    QoreObject* self = nullptr;
    const void* lvalue_id = nullptr;
    const qore_class_private* qc = nullptr;
    QoreValue nv = doPartialEval(lvexp, rc, self, lvalue_id, qc, xsink);
    return nv
        ? make_reference(nv, ref_target_type, self, lvalue_id, qc, xsink)
        : nullptr;
}

size_t ParseReferenceNode::pathKeyCount(const QoreValue& lvexp) {
    size_t count = 0;
    QoreValue n = lvexp;
    while (n.getType() == NT_OPERATOR) {
        const AbstractQoreNode* node = n.getInternalNode();
        if (auto* sb = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
            n = sb->getLeft();
        } else if (auto* hd = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
            n = hd->getLeft();
        } else {
            break;
        }
        ++count;
    }
    return count;
}

ReferenceNode* ParseReferenceNode::evalToRefWithResolvedPathKeys(RuntimeConfig* rc, QoreValue keys,
        ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    size_t count = pathKeyCount(lvexp);
    if (keys.getType() != NT_LIST || keys.get<const QoreListNode>()->size() != count) {
        xsink->raiseException("RUNTIME-ERROR", "the reference expects the %zu keys of its path", count);
        return nullptr;
    }
    ResolvedPathKeys resolved{keys.get<const QoreListNode>()};
    QoreObject* self = nullptr;
    const void* lvalue_id = nullptr;
    const qore_class_private* qc = nullptr;
    QoreValue nv = rc
        ? doPartialEval(lvexp, *rc, self, lvalue_id, qc, xsink, &resolved)
        : doPartialEval(lvexp, self, lvalue_id, qc, xsink, &resolved);
    assert(*xsink || resolved.pos == count);
    return nv
        ? make_reference(nv, ref_target_type, self, lvalue_id, qc, xsink)
        : nullptr;
}

ReferenceNode* ParseReferenceNode::evalToRefWithResolvedSelector(QoreValue selector, ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    // the keys of a path of two or more steps, evaluated by compiled code from the root out
    if (pathKeyCount(lvexp) >= 2) {
        return evalToRefWithResolvedPathKeys(nullptr, selector, xsink);
    }
    auto* hd = lvexp.hasNode()
        ? qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(lvexp.getInternalNode())
        : nullptr;
    if (hd) {
        if (hd->getRight().getType() == NT_STRING) {
            return evalToRef(xsink);
        }

        QoreObject* self = nullptr;
        const void* lvalue_id = nullptr;
        const qore_class_private* qc = nullptr;
        QoreValue left = doPartialEval(hd->getLeft(), self, lvalue_id, qc, xsink);
        if (*xsink || !left) {
            assert(!left);
            return nullptr;
        }
        if (!qc) {
            qc = runtime_get_class();
        }

        QoreValue nv = make_path_node<QoreHashObjectDereferenceOperatorNode>(loc, left, selector.refSelf(),
            xsink);
        return make_reference(nv, ref_target_type, self, lvalue_id, qc, xsink);
    }

    auto* sb = lvexp.hasNode()
        ? qore_exact_node_cast<QoreSquareBracketsOperatorNode>(lvexp.getInternalNode())
        : nullptr;
    if (sb) {
        QoreObject* self = nullptr;
        const void* lvalue_id = nullptr;
        const qore_class_private* qc = nullptr;
        QoreValue left = doPartialEval(sb->getLeft(), self, lvalue_id, qc, xsink);
        if (*xsink || !left) {
            assert(!left);
            return nullptr;
        }

        QoreValue nv = make_index_path_node(loc, *sb, left, selector.refSelf(), xsink);
        return make_reference(nv, ref_target_type, self, lvalue_id, qc, xsink);
    }

    return evalToRef(xsink);
}

ReferenceNode* ParseReferenceNode::evalToRefWithResolvedSelector(RuntimeConfig& rc, QoreValue selector,
        ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    // the keys of a path of two or more steps, evaluated by compiled code from the root out
    if (pathKeyCount(lvexp) >= 2) {
        return evalToRefWithResolvedPathKeys(&rc, selector, xsink);
    }
    auto* hd = lvexp.hasNode()
        ? qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(lvexp.getInternalNode())
        : nullptr;
    if (hd) {
        if (hd->getRight().getType() == NT_STRING) {
            return evalToRef(rc, xsink);
        }

        QoreObject* self = nullptr;
        const void* lvalue_id = nullptr;
        const qore_class_private* qc = nullptr;
        QoreValue left = doPartialEval(hd->getLeft(), rc, self, lvalue_id, qc, xsink);
        if (*xsink || !left) {
            assert(!left);
            return nullptr;
        }
        if (!qc) {
            qc = rc.getClass() ? rc.getClass() : runtime_get_class();
        }

        QoreValue nv = make_path_node<QoreHashObjectDereferenceOperatorNode>(loc, left, selector.refSelf(),
            xsink);
        return make_reference(nv, ref_target_type, self, lvalue_id, qc, xsink);
    }

    auto* sb = lvexp.hasNode()
        ? qore_exact_node_cast<QoreSquareBracketsOperatorNode>(lvexp.getInternalNode())
        : nullptr;
    if (sb) {
        QoreObject* self = nullptr;
        const void* lvalue_id = nullptr;
        const qore_class_private* qc = nullptr;
        QoreValue left = doPartialEval(sb->getLeft(), rc, self, lvalue_id, qc, xsink);
        if (*xsink || !left) {
            assert(!left);
            return nullptr;
        }

        QoreValue nv = make_index_path_node(loc, *sb, left, selector.refSelf(), xsink);
        return make_reference(nv, ref_target_type, self, lvalue_id, qc, xsink);
    }

    return evalToRef(rc, xsink);
}

ReferenceNode* ParseReferenceNode::evalToRefWithResolvedHashKey(QoreValue key, ExceptionSink* xsink) const {
    return evalToRefWithResolvedSelector(key, xsink);
}

ReferenceNode* ParseReferenceNode::evalToRefWithResolvedHashKey(RuntimeConfig& rc, QoreValue key,
        ExceptionSink* xsink) const {
    return evalToRefWithResolvedSelector(rc, key, xsink);
}

IntermediateParseReferenceNode* ParseReferenceNode::evalToIntermediate(ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    //printd(5, "ParseReferenceNode::evalToIntermediate() '%s'\n", QoreTypeInfo::getName(typeInfo));
    QoreObject* self = nullptr;
    const void* lvalue_id = nullptr;
    const qore_class_private* qc = nullptr;
    QoreValue nv = doPartialEval(lvexp, self, lvalue_id, qc, xsink);
    return nv
        ? new IntermediateParseReferenceNode(loc, nv, ref_target_type, self,
            lvalue_id, qc)
        : nullptr;
}

IntermediateParseReferenceNode* ParseReferenceNode::evalToIntermediate(RuntimeConfig& rc, ExceptionSink* xsink) const {
    const QoreTypeInfo* ref_target_type = getRuntimeReferenceTarget(xsink);
    if (*xsink) {
        return nullptr;
    }
    QoreObject* self = nullptr;
    const void* lvalue_id = nullptr;
    const qore_class_private* qc = nullptr;
    QoreValue nv = doPartialEval(lvexp, rc, self, lvalue_id, qc, xsink);
    return nv
        ? new IntermediateParseReferenceNode(loc, nv, ref_target_type, self,
            lvalue_id, qc)
        : nullptr;
}

int ParseReferenceNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    if (!lvexp) {
        parse_context.typeInfo = typeInfo;
        parse_context.analysis.clear();
        if (parse_context.typeInfo) {
            parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
            parse_context.analysis.known_type = parse_context.typeInfo;
        }
        return 0;
    }

    assert(!parse_context.typeInfo);
    QoreParseAnalysis operand_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        QoreParseContextFlagScope fs(parse_context, PF_LVALUE_NOT_READ);
        err = parse_init_value(lvexp, parse_context);
        operand_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;
    parse_context.typeInfo = typeInfo;
    // A failed operand initialization can leave a declaration without a LocalVar; neither lvalue validation nor
    // promotion to a thread-safe local is valid until initialization succeeds.
    if (err || !lvexp) {
        return err;
    }
    if (parse_lvalue_root_read_only(lvexp)) {
        parseException(*loc, "READONLY-VARIABLE-ASSIGNMENT-ERROR",
            "cannot create a mutable reference to a read-only local variable");
        return -1;
    }
    // NOTE: creating a reference is not an assignment; the callee may return without ever writing
    // through the reference, in which case the target keeps its previous (possibly NOTHING) value.
    // Marking the target definitely-assigned here makes JIT/AOT elide the runtime hash/type guard
    // and dereference a null value, so the lvalue check must not imply an assignment
    int lvalue_err = check_lvalue(lvexp, false, qore_lvalue_use_e::REFERENCE);
    if (lvalue_err) {
        if (lvalue_err == -1) {
            parse_error(*loc, "the reference operator was expecting an lvalue, got '%s' instead",
                lvexp.getTypeName());
        }
        return -1;
    }

    // check lvalue, and convert "normal" local vars to thread-safe local vars
    // also: if the variable has a narrowed type, use the declared type for the reference
    // because references allow write-back and narrowed types are too restrictive
    QoreValue n = lvexp;
    bool direct_var_ref = true;
    while (true) {
        qore_type_t ntype = n.getType();
        // references to objects members and static class vars are already thread-safe
        if (ntype == NT_SELF_VARREF || ntype == NT_CLASS_VARREF) {
            break;
        }
        if (ntype == NT_VARREF) {
            VarRefNode* vr = n.get<VarRefNode>();
            vr->setThreadSafe();
            // a reference to the variable itself can delete or remove its value (delete r), so the variable can be
            // NOTHING when it is read, as if it were the operand of delete itself (qore#5710)
            if (direct_var_ref) {
                qore_var_t vt = vr->getType();
                if ((vt == VT_LOCAL || vt == VT_LOCAL_TS || vt == VT_CLOSURE) && vr->ref.id) {
                    vr->ref.id->parseDeleted();
                }
            }
            // if the type was narrowed and this is a direct variable reference (not a complex
            // lvalue like \hash.key), use the declared type for the reference type because
            // references allow write-back and narrowed types are too restrictive
            if (direct_var_ref && (parse_context.pflag & PF_NARROWED_TYPE)) {
                argTypeInfo = vr->parseGetTypeInfoForReference();
            }
            break;
        }
        // an operand that parse initialization did not initialize, as it ran short of stack, is NOTHING; the parse
        // has failed (see parse_init_value())
        if (ntype == NT_NOTHING) {
            break;
        }
        assert(ntype == NT_OPERATOR);
        direct_var_ref = false;
        {
            QoreSquareBracketsOperatorNode* op = dynamic_cast<QoreSquareBracketsOperatorNode*>(n.getInternalNode());
            if (op) {
                n = op->getLeft();
                continue;
            }
        }
        assert(dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(n.getInternalNode()));
        QoreHashObjectDereferenceOperatorNode* op = n.get<QoreHashObjectDereferenceOperatorNode>();
        n = op->getLeft();
    }

    if (argTypeInfo) {
        // Direct variable references to reference-typed variables follow the referenced
        // target. Complex lvalues such as \self.member must preserve the outer reference
        // layer because the lvalue is the member itself.
        const QoreTypeInfo* ref_target = direct_var_ref ? QoreTypeInfo::getReferenceTarget(argTypeInfo) : nullptr;
        setTypeInfo(qore_get_complex_hard_reference_type(ref_target ? ref_target : argTypeInfo));
        parse_context.typeInfo = typeInfo;
    } else {
        parse_context.typeInfo = nullptr;
    }
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (operand_analysis.hasFlag(QoreParseAnalysis::NeverNothing)) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (operand_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    //printd(5, "ParseReferenceNode::parseInitImpl() thid: %p '%s' -> '%s'\n", this,
    //  QoreTypeInfo::getName(argTypeInfo), QoreTypeInfo::getName(typeInfo));
    return err;
}

ReferenceNode::ReferenceNode(QoreValue exp, const QoreTypeInfo* typeInfo, QoreObject* self, const void* lvalue_id,
        const qore_class_private* cls) : AbstractQoreNode(NT_REFERENCE, false, true),
        priv(new lvalue_ref(exp, typeInfo, self, lvalue_id, cls)) {
}

ReferenceNode::ReferenceNode(const ReferenceNode& old) : AbstractQoreNode(NT_REFERENCE, false, true),
        priv(new lvalue_ref(*old.priv)) {
}

ReferenceNode::~ReferenceNode() {
    delete priv;
}

ReferenceNode* ReferenceNode::refRefSelf() const {
    ref();
    return const_cast<ReferenceNode*>(this);
}

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
// returns -1 for exception raised, 0 = OK
int ReferenceNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("reference expression (%p)", this);
    return 0;
}

// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
QoreString* ReferenceNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

AbstractQoreNode* ReferenceNode::realCopy() const {
    return new ReferenceNode(*this);
}

// the type passed must always be equal to the current type
bool ReferenceNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    ValueHolder val(ReferenceNode::doEval(xsink), xsink);
    if (*xsink)
        return false;
    if (!val)
        return is_nothing(v) ? true : false;
    return val->isEqualSoft(v, xsink);
}

bool ReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    ValueHolder val(ReferenceNode::doEval(xsink), xsink);
    if (*xsink)
        return false;
    if (!val)
        return is_nothing(v) ? true : false;
    return val->isEqualHard(v, xsink);
}

// returns the type name as a c string
const char* ReferenceNode::getTypeName() const {
   return QoreTypeInfo::getName(priv->typeInfo);
}

bool ReferenceNode::derefImpl(ExceptionSink* xsink) {
    priv->del(xsink);
    // a recursive set can keep the node allocated with a weak reference
    return priv->weak_refs.ROdereference();
}

QoreValue ReferenceNode::doEval(ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return doEval(rc, xsink);
}

QoreValue ReferenceNode::doEval(RuntimeConfig& rc, ExceptionSink* xsink) const {
    ValueHolder val(xsink);
    {
        // the value is only read: a read-only variable that the reference names, or whose element or member it names,
        // can be read through it (qore#5664)
        LValueHelper lvh(*this, rc, xsink, LValueHelper::ReadAccess());
        if (!lvh) {
            return QoreValue();
        }
        // issue 3523: evaluate in case the value is a reference
        val = lvh.getReferencedValue();
    }
    // the value here must always require a dereference; the lock of the helper above is released, as a reference
    // that the value holds locks its own lvalue
    return val->needsEval() ? val->eval(xsink) : val.release();
}

QoreValue ReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue ReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref == true);
    return doEval(rc, xsink);
}

const QoreTypeInfo* ReferenceNode::getTypeInfo() const {
    return priv->typeInfo;
}

const QoreTypeInfo* ReferenceNode::getLValueTypeInfo() const {
   return priv->getLValueTypeInfo();
}

int qore_reference_binding_keeps_value(const ReferenceNode* r, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink) {
    assert(r);
    if (target_ti != autoHashTypeInfo && target_ti != autoHashOrNothingTypeInfo && target_ti != autoListTypeInfo
            && target_ti != autoListOrNothingTypeInfo) {
        return 0;
    }
    const lvalue_ref* lr = lvalue_ref::get(r);
    // a reference to a closure-bound variable itself has the variable as its lvalue (ClosureVarValue::getReference())
    if (lr->vexp.getType() != NT_VARREF) {
        return 0;
    }
    const VarRefNode* v = lr->vexp.get<const VarRefNode>();
    if (v->getType() != VT_IMMEDIATE) {
        return 0;
    }
    const ClosureVarValue* cvv = v->ref.cvv;
    assert(cvv);
    // the type of a variable whose type is not a reference type is never changed, so it can be read without the
    // variable's lock; a read-only variable raises an exception when it is resolved as an lvalue
    if (cvv->refTypeInfo || cvv->read_only || cvv->typeInfo != target_ti) {
        return 0;
    }
    return qore_reference_resolution_check(lr->pgm, lr, xsink);
}

//! the longest path (element, key and member steps, and references to references) of the lvalue expression of a
//! reference that qore_reference_root() follows to its root; a longer one fails closed (qore#9043)
static constexpr unsigned QoreReferenceRootMaxPath = 1024;

QoreReferenceRoot qore_reference_root(const ReferenceNode* ref, const ClosureVarValue*& cvv, QoreObject*& obj,
        const char*& desc) {
    const lvalue_ref* lr = lvalue_ref::get(ref);
    QoreValue n = lr->vexp;
    // the path of the lvalue is followed to its root: the keys and indices were evaluated when the reference was
    // created (ParseReferenceNode::doPartialEval()); bounded, as a reference in an lvalue expression is
    for (unsigned depth = 0; depth < QoreReferenceRootMaxPath; ++depth) {
        switch (n.getType()) {
            case NT_VARREF: {
                const VarRefNode* v = n.get<const VarRefNode>();
                switch (v->getType()) {
                    case VT_IMMEDIATE:
                        // a reference to a local variable has the closure-bound variable itself as its root
                        // (ClosureVarValue::getReference())
                        cvv = v->ref.cvv;
                        assert(cvv);
                        return QoreReferenceRoot::Variable;
                    case VT_GLOBAL:
                        desc = "a global variable";
                        return QoreReferenceRoot::Other;
                    case VT_THREAD_LOCAL:
                        desc = "a thread-local variable";
                        return QoreReferenceRoot::Other;
                    case VT_LOCAL:
                        // the temporary variable of a reference that a builtin function gives to the code that it
                        // calls (ReferenceArgumentHelper)
                        desc = "the temporary variable of a reference argument of a builtin function";
                        return QoreReferenceRoot::Other;
                    default:
                        desc = "a variable that is not closure-bound";
                        return QoreReferenceRoot::Other;
                }
            }
            case NT_SELF_VARREF:
                // a member of the object that the reference was created with (see LValueHelper::doLValue())
                if (!lr->self) {
                    desc = "a member of an object that the reference does not hold";
                    return QoreReferenceRoot::Other;
                }
                obj = lr->self;
                return QoreReferenceRoot::Object;
            case NT_CLASS_VARREF:
                desc = "a static class variable";
                return QoreReferenceRoot::Other;
            case NT_REFERENCE:
                // its self, if any, is the one that a member of its path designates
                lr = lvalue_ref::get(n.get<const ReferenceNode>());
                n = lr->vexp;
                continue;
            case NT_OPERATOR: {
                const AbstractQoreNode* node = n.getInternalNode();
                if (const QoreSquareBracketsOperatorNode* op
                        = dynamic_cast<const QoreSquareBracketsOperatorNode*>(node)) {
                    n = op->getLeft();
                    continue;
                }
                if (const QoreHashObjectDereferenceOperatorNode* op
                        = dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(node)) {
                    n = op->getLeft();
                    continue;
                }
                break;
            }
            default:
                break;
        }
        break;
    }
    desc = "an lvalue whose storage cannot be determined";
    return QoreReferenceRoot::Other;
}
