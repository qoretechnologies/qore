/*
    QorePseudoMethods.cpp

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

#include <map>

#include "Pseudo_QC_All.cpp"
#include "Pseudo_QC_Nothing.cpp"
#include "Pseudo_QC_Bool.cpp"
#include "Pseudo_QC_Char.cpp"
#include "Pseudo_QC_Int.cpp"
#include "Pseudo_QC_Float.cpp"
#include "Pseudo_QC_Number.cpp"
#include "Pseudo_QC_String.cpp"
#include "Pseudo_QC_List.cpp"
#include "Pseudo_QC_Buffer.cpp"
#include "Pseudo_QC_Hash.cpp"
#include "Pseudo_QC_Object.cpp"
#include "Pseudo_QC_Date.cpp"
#include "Pseudo_QC_Binary.cpp"
#include "Pseudo_QC_Callref.cpp"
#include "Pseudo_QC_Closure.cpp"

#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreLibIntern.h"

// list of pseudo-classes for basic types + 2 entries for closures and call references
static QoreClass* po_list[NODE_ARRAY_LEN + 2];
static QoreClass* pseudo_buffer;
static QoreClass* pseudo_char;
uint64_t qore_pseudo_hash_first_char_mask[4] = {0, 0, 0, 0};

// int <x>.typeCode()
static QoreValue PSEUDONULL_typeCode(QoreObject *ignored, AbstractQoreNode *node, const QoreListNode *args, ExceptionSink *xsink) {
    return NT_NULL;
}

// create pseudo-class for type
static QoreClass* do_type_code(const char* name, q_method_t f) {
    QoreStringMaker path("::Qore::%s", name);
    QoreClass* qc = new QoreClass(name, path.c_str());
    qc->addBuiltinVirtualBaseClass(QC_PSEUDOVALUE);
    qc->addConstMethod("typeCode", f, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    return qc;
}

void pseudo_classes_init() {
    // root, default pseudo-class
    initPseudoValueClass();
    assert(QC_PSEUDOVALUE);

    // initialize list of pseudo-classes for basic types
    po_list[NT_NOTHING] = initPseudoNothingClass(); //do_type_code("<nothing>", (q_method_int64_t)PSEUDONOTHING_typeCode);
    po_list[NT_NULL] = do_type_code("<null>", (q_method_t)PSEUDONULL_typeCode);

    po_list[NT_INT] = initPseudoIntClass();
    po_list[NT_FLOAT] = initPseudoFloatClass();
    po_list[NT_BOOLEAN] = initPseudoBoolClass();
    po_list[NT_STRING] = initPseudoStringClass();
    po_list[NT_DATE] = initPseudoDateClass();
    po_list[NT_BINARY] = initPseudoBinaryClass();
    po_list[NT_LIST] = initPseudoListClass();
    po_list[NT_HASH] = initPseudoHashClass();
    po_list[NT_OBJECT] = initPseudoObjectClass();
    po_list[NT_NUMBER] = initPseudoNumberClass();
    pseudo_buffer = initPseudoBufferClass();
    pseudo_char = initPseudoCharClass();

    // + 2 pseudo classes with runtime type values outside the value type range
    po_list[NODE_ARRAY_LEN] = initPseudoCallrefClass();
    po_list[NODE_ARRAY_LEN + 1] = initPseudoClosureClass();

    // <hash>::isSame() tests which hash its argument is: it is given the caller's own one (qore#9670)
    qore_set_method_args_by_identity(po_list[NT_HASH]->findLocalMethod("isSame"));

    // the pseudo-classes belong to no binary module (qore#7533)
    for (unsigned i = 0; i < NODE_ARRAY_LEN + 2; ++i) {
        qore_class_private::setNotModuleDecl(*po_list[i]);
    }
    qore_class_private::setNotModuleDecl(*pseudo_buffer);
    qore_class_private::setNotModuleDecl(*pseudo_char);
    qore_class_private::setNotModuleDecl(*QC_PSEUDOVALUE);

    // the pseudo-classes are not registered in a namespace, which would mark their base classes as all added: their
    // ancestries are final now, the root class first (qore#7614)
    qore_class_private::closeAncestry(*QC_PSEUDOVALUE);
    for (unsigned i = 0; i < NODE_ARRAY_LEN + 2; ++i) {
        qore_class_private::closeAncestry(*po_list[i]);
    }
    qore_class_private::closeAncestry(*pseudo_buffer);
    qore_class_private::closeAncestry(*pseudo_char);

    // the classes, their methods and their variants are final now: the calls without arguments that need no
    // CodeEvaluationHelper are decided once (qore#7936)
    qore_pseudo_init_no_args_calls(*QC_PSEUDOVALUE);
    for (unsigned i = 0; i < NODE_ARRAY_LEN + 2; ++i) {
        qore_pseudo_init_no_args_calls(*po_list[i]);
    }
    qore_pseudo_init_no_args_calls(*pseudo_buffer);
    qore_pseudo_init_no_args_calls(*pseudo_char);

    // Populate the first-byte bitmask of all <hash> and inherited <value> pseudo-method names (qore#9710)
    memset(qore_pseudo_hash_first_char_mask, 0, sizeof(qore_pseudo_hash_first_char_mask));
    auto add_hash_method_mask = [](const QoreClass* cls) {
        QoreMethodIterator mi(*cls);
        while (mi.next()) {
            const char* name = mi.getMethod()->getName();
            if (name && name[0]) {
                unsigned char c = static_cast<unsigned char>(name[0]);
                qore_pseudo_hash_first_char_mask[c >> 6] |= (1ULL << (c & 63));
            }
        }
    };
    add_hash_method_mask(QC_PSEUDOVALUE);
    add_hash_method_mask(po_list[NT_HASH]);

#ifdef DEBUG
    // called after the static system namespace is set up (qore_init()): every builtin class of it has all its base
    // classes, so no class waits for the ancestry of a parent class to be final (qore#7614)
    qore_class_private::assertNoAncestryLinks();
    // and no class waits for the data of a parent class to be final: each builtin class whose data a class of it
    // derives is registered (qore#7701)
    qore_class_private::assertNoDataLinks();
#endif
}

void pseudo_classes_del() {
    // delete pseudo-classes
    for (unsigned i = 0; i < NODE_ARRAY_LEN + 2; ++i)
        qore_class_private::derefClass(*po_list[i], true, false, true);
    qore_class_private::derefClass(*pseudo_buffer, true, false, true);
    qore_class_private::derefClass(*pseudo_char, true, false, true);

    qore_class_private::derefClass(*QC_PSEUDOVALUE, true, false, true);
}

// return the pseudo class for the given type
static QoreClass* pseudo_get_class(qore_type_t t) {
    if (t >= 0) {
        if (t < NODE_ARRAY_LEN) {
            return po_list[t];
        }
        if (t == NT_FUNCREF) {
            return po_list[NODE_ARRAY_LEN];
        }
        if (t == NT_RUNTIME_CLOSURE) {
            return po_list[NODE_ARRAY_LEN + 1];
        }
        if (t == NT_BUFFER) {
            return pseudo_buffer;
        }
        if (t == NT_CHAR) {
            return pseudo_char;
        }
        if (t == NT_WEAKREF) {
            return po_list[NT_OBJECT];
        }
        if (t == NT_WEAKREF_HASH) {
            return po_list[NT_HASH];
        }
        if (t == NT_WEAKREF_LIST) {
            return po_list[NT_LIST];
        }
    }

    return QC_PSEUDOVALUE;
}

const QoreClass* qore_pseudo_find_class_by_path(const char* path) {
    for (const QoreClass* qc : po_list) {
        if (qc && !strcmp(qc->getPath(), path)) {
            return qc;
        }
    }
    for (const QoreClass* qc : {QC_PSEUDOVALUE, pseudo_buffer, pseudo_char}) {
        if (qc && !strcmp(qc->getPath(), path)) {
            return qc;
        }
    }
    return nullptr;
}

const QoreClass* qore_pseudo_get_class(qore_type_t t) {
    return pseudo_get_class(t);
}

bool qore_pseudo_class_accepts_type(const QoreClass* qc, qore_type_t t) {
    // a weak reference and a reference are not values of the class of their target: the dispatch by name gives the
    // method their target (pseudo_classes_dispatch())
    switch (t) {
        case NT_WEAKREF:
        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
        case NT_REFERENCE:
            return false;
        default:
            break;
    }
    // the classes are compared by their private data, which a Program's copy of a class shares
    const qore_class_private* qpriv = qore_class_private::get(*qc);
    const QoreClass* vqc = pseudo_get_class(t);
    return qore_class_private::get(*vqc) == qpriv || qpriv == qore_class_private::get(*QC_PSEUDOVALUE)
        || vqc->getClass(qc->getID());
}

void qore_raise_pseudo_receiver_type_error(const QoreValue& v, const char* class_name, ExceptionSink* xsink) {
    xsink->raiseException("RUNTIME-TYPE-ERROR", "a pseudo-method of class %s cannot be called on a value of type "
        "'%s'", class_name, v.getFullTypeName());
}

const QoreClass* qore_pseudo_get_class(const QoreTypeInfo* t) {
    ValueHolder v(QoreTypeInfo::getDefaultQoreValue(t), nullptr);
    qore_type_t nt = v->getType();
    if (nt != NT_NOTHING) {
        return pseudo_get_class(nt);
    }

    if (!QoreTypeInfo::hasType(t)) {
        return QC_PSEUDOVALUE;
    }

    if (QoreTypeInfo::isType(t, NT_OBJECT)) {
        return po_list[NT_OBJECT];
    }

    if (QoreTypeInfo::isType(t, NT_FUNCREF)) {
        return po_list[NODE_ARRAY_LEN];
    }

    if (QoreTypeInfo::isType(t, NT_RUNTIME_CLOSURE)) {
        return po_list[NODE_ARRAY_LEN + 1];
    }

    return QC_PSEUDOVALUE;
}

//! Gives a value to @a f with the pseudo-class that its pseudo-methods are called in, as pseudo_classes_eval() does
/** The evaluation of a pseudo-method and the check of its existence (issue #5784) use the same dispatch.
*/
// Keep invocation arguments as scalar values instead of addresses captured by the evaluation lambdas.  This lets
// SCU inline the thin eval entries without reserving capture/parameter storage in ordinary object dot-call frames.
//! The dispatch of pseudo_classes_dispatch() for the list or hash of a weak reference, out of its path for other values
/** The target is held with a reference of its own while the pseudo-method runs, which can keep it, or is a new empty
    one if it was freed (qore#7198).
*/
template <typename F, typename... Args>
static __attribute__((noinline, cold)) QoreValue pseudo_classes_dispatch_weak(const QoreValue n, ExceptionSink* xsink,
        F f, Args... args) {
    if (n.getType() == NT_WEAKREF_HASH) {
        ReferenceHolder<QoreHashNode> target(n.get<WeakHashReferenceNode>()->lock(), xsink);
        return f(po_list[NT_HASH], QoreValue(*target), args...);
    }
    ReferenceHolder<QoreListNode> target(n.get<WeakListReferenceNode>()->lock(), xsink);
    return f(po_list[NT_LIST], QoreValue(*target), args...);
}

template <typename F, typename... Args>
static QoreValue pseudo_classes_dispatch(const QoreValue n, ExceptionSink* xsink, F f, Args... args) {
    switch (n.getType()) {
        case NT_STRING:
            if (n.isShortString()) {
                char buf[7];
                n.getShortString(buf);
                ValueHolder str(new QoreStringNode(buf, n.shortStringLen(), QCS_UTF8), xsink);
                return f(po_list[NT_STRING], *str, args...);
            }
            break;

        case NT_WEAKREF:
            return f(po_list[NT_OBJECT], QoreValue(n.get<WeakReferenceNode>()->get()), args...);

        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
            return pseudo_classes_dispatch_weak(n, xsink, f, args...);

        case NT_REFERENCE: {
            const ReferenceNode* r = n.get<const ReferenceNode>();
            QoreTypeSafeReferenceHelper ref(r, xsink);
            // a deadlock exception occurred accessing the reference's value pointer
            if (!ref) {
                return QoreValue();
            }

            return pseudo_classes_dispatch(ref.getValue(), xsink, f, args...);
        }

        default:
            break;
    }

    return f(pseudo_get_class(n.getType()), n, args...);
}

QoreValue pseudo_classes_eval(const QoreValue n, const char* name, const QoreListNode* args,
        ExceptionSink* xsink) {
    return pseudo_classes_dispatch(n, xsink, [] (const QoreClass* qc, const QoreValue v, const char* name,
            const QoreListNode* args, ExceptionSink* xsink) {
        return qore_class_private::evalPseudoMethod(qc, v, name, args, rc_get_current_ref(), xsink);
    }, name, args, xsink);
}

QoreValue pseudo_classes_eval(LexicalSemanticPolicy policy, const QoreValue n, const char* name,
        const QoreListNode* args, ExceptionSink* xsink) {
    return pseudo_classes_dispatch(n, xsink, [] (const QoreClass* qc, const QoreValue v, LexicalSemanticPolicy policy,
            const char* name, const QoreListNode* args, ExceptionSink* xsink) {
        return qore_class_private::get(*qc)->evalPseudoMethodWithPolicy<true>(policy, v, name, args,
            rc_get_current_ref(), xsink);
    }, policy, name, args, xsink);
}

QoreValue pseudo_classes_eval_named(const QoreValue n, const char* name, const QoreListNode* args, bool tmp_args,
        const qore_class_private* class_ctx, const name_vec_t& arg_names, LexicalSemanticPolicy policy,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    return pseudo_classes_dispatch(n, xsink, [&] (const QoreClass* qc, const QoreValue v) {
        const QoreMethod* w = qore_class_private::get(*qc)->runtimeFindPseudoMethod(v, name, xsink);
        if (!w) {
            assert(*xsink);
            return QoreValue();
        }
        return NMETHF(qore_method_private::get(*w)->func)->evalPseudoMethodNamed(xsink, rc, v, args, tmp_args,
            class_ctx, arg_names, policy);
    });
}

int pseudo_classes_check_method(const QoreValue n, const char* name, ExceptionSink* xsink) {
    bool found = false;
    pseudo_classes_dispatch(n, xsink, [&] (const QoreClass* qc, const QoreValue v) {
        found = qore_class_private::get(*qc)->runtimeFindPseudoMethod(v, name, xsink) != nullptr;
        return QoreValue();
    });
    return found ? 0 : -1;
}

const QoreMethod* pseudo_classes_find_method(qore_type_t t, const char *mname, QoreClass* &qc) {
    QoreClass* nqc = pseudo_get_class(t);

    const QoreMethod* m = nqc->findMethod(mname);
    if (m)
        qc = nqc;
    return m;
}

bool pseudo_classes_object_has_method(const char* mname) {
    ClassAccess access = Public;
    return qore_class_private::get(*pseudo_get_class(NT_OBJECT))->runtimeFindCommittedMethod(mname, access, nullptr)
        != nullptr;
}

const QoreMethod* pseudo_classes_find_hash_method_slow(const char* mname) {
    ClassAccess access = Public;
    return qore_class_private::get(*po_list[NT_HASH])->runtimeFindCommittedMethod(mname, access, nullptr);
}

QoreValue pseudo_hash_method_eval(const QoreMethod& m, const QoreValue h, const QoreListNode* args,
        ExceptionSink* xsink) {
    assert(h.getType() == NT_HASH);
    return qore_class_private::evalPseudoMethod(po_list[NT_HASH], &m, nullptr, h, args, rc_get_current_ref(), xsink);
}

QoreValue pseudo_hash_method_eval(LexicalSemanticPolicy policy, const QoreMethod& m, const QoreValue h,
        const QoreListNode* args, ExceptionSink* xsink) {
    assert(h.getType() == NT_HASH);
    return qore_class_private::get(*po_list[NT_HASH])->evalPseudoMethodWithPolicy<true>(policy, &m, nullptr, h, args,
        rc_get_current_ref(), xsink);
}

const QoreMethod* pseudo_classes_find_method(const QoreTypeInfo* typeInfo, const char* mname, QoreClass*& qc, bool& possible_match) {
    assert(typeInfo && QoreTypeInfo::hasType(typeInfo));

    const QoreMethod* m;
    if (typeInfo->return_vec.size() == 1) {
        m = pseudo_classes_find_method(typeInfo->return_vec[0].spec.getType(), mname, qc);
        possible_match = m ? true : false;
        return m;
    }

    // For optional types (exactly X or NOTHING, e.g. *hash<string, T>),
    // resolve the pseudo-method for the base type X.
    // This allows methods like pairIterator() on optional hashes to be typed correctly.
    if (typeInfo->return_vec.size() == 2) {
        for (int i = 0; i < 2; ++i) {
            if (typeInfo->return_vec[i].spec.getType() == NT_NOTHING) {
                int base_idx = 1 - i;
                m = pseudo_classes_find_method(typeInfo->return_vec[base_idx].spec.getType(), mname, qc);
                possible_match = m ? true : false;
                return m;
            }
        }
    }

    QoreClass* nqc;
    for (auto& i : typeInfo->return_vec) {
        if (pseudo_classes_find_method(i.spec.getType(), mname, nqc)) {
            possible_match = true;
            return nullptr;
        }
    }

    possible_match = false;
    return nullptr;
}
