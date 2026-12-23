/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePseudoMethods.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_PSEUDOMETHODS_H

#define _QORE_PSEUDOMETHODS_H

DLLLOCAL void pseudo_classes_init();
DLLLOCAL void pseudo_classes_del();
//! Marks the methods of the builtin pseudo-class \a qc whose calls without arguments need no CodeEvaluationHelper
//! (NormalMethodFunction::initPseudoNoArgsCall(), qore#7936); returns the number of the methods marked
DLLLOCAL unsigned qore_pseudo_init_no_args_calls(QoreClass& qc);
//! Resolves a receiver or declaring pseudo-class by its serialized class path.
DLLLOCAL const QoreClass* qore_pseudo_find_class_by_path(const char* path);
DLLLOCAL QoreValue pseudo_classes_eval(const QoreValue n, const char* name, const QoreListNode* args, ExceptionSink* xsink);
DLLLOCAL QoreValue pseudo_classes_eval(LexicalSemanticPolicy policy, const QoreValue n, const char* name,
    const QoreListNode* args, ExceptionSink* xsink);

//! Calls the pseudo-method \a name of a value with arguments bound to its parameters by name, in the pseudo-class
//! that pseudo_classes_eval() calls it in (a weak reference or a reference gives its target)
DLLLOCAL QoreValue pseudo_classes_eval_named(const QoreValue n, const char* name, const QoreListNode* args,
    bool tmp_args, const qore_class_private* class_ctx, const name_vec_t& arg_names, LexicalSemanticPolicy policy,
    RuntimeConfig& rc, ExceptionSink* xsink);

//! Raises the exception that pseudo_classes_eval() raises for a method that does not exist before it evaluates the
//! arguments (issue #5784)
/** @return -1 if the exception was raised, 0 if not
*/
DLLLOCAL int pseudo_classes_check_method(const QoreValue n, const char* name, ExceptionSink* xsink);

//! Returns true if a pseudo-method of the class \a qc, resolved at parse time, can be called on a value of type \a t
/** It can if the pseudo-class of the type is \a qc or a class that inherits it, or \a qc is the <value> class; a value
    of another type (the value of a builtin whose declared type is wrong) finds the method by name in the pseudo-class
    of its type instead (qore#6813).  The one predicate of the check of the receiver before the arguments are evaluated
    (qore_check_method_call_receiver()) and of the call (MethodCallNode::execPseudo(), the pseudo-method dispatch of
    the IR interpreter and native code), so that both take the same path.  A value with no value is not given: it
    uses the <nothing> class, as before
*/
DLLLOCAL bool qore_pseudo_class_accepts_type(const QoreClass* qc, qore_type_t t);

//! Raises the exception of a pseudo-method of the class named \a class_name given a value of another type (qore#7363)
DLLLOCAL void qore_raise_pseudo_receiver_type_error(const QoreValue& v, const char* class_name, ExceptionSink* xsink);

//! Returns the node of the value that a pseudo-method of a class of node type \a t is called on (qore#7363)
/** The code of a pseudo-method takes the node for one of its class's type; a value of another type is never taken
    for it: the exception is raised and nullptr is returned, and the method returns with no value (see the receiver
    of a pseudo-class in qpp)
*/
template <typename T>
DLLLOCAL inline const T* qore_pseudo_receiver(const QoreValue& v, qore_type_t t, const char* class_name,
        ExceptionSink* xsink) {
    // the node's own type, with no call: an enum member or a short string is no node (QoreValue::getType() gives the
    // type of an enum member's value)
    if (v.isPointer()) [[likely]] {
        const AbstractQoreNode* n = v.getPtr();
        if (n && n->getType() == t) [[likely]] {
            // the answer of QoreValue::getType() for a node
            assert(v.getType() == t);
            assert(dynamic_cast<const T*>(n));
            return reinterpret_cast<const T*>(n);
        }
    }
    // no value other than a node of the type has the type for getType(), except an enum member of a value of it, and
    // a short string, which is no node (QoreStringNode)
    assert(v.getType() != t || v.isEnum() || v.isShortString());
    qore_raise_pseudo_receiver_type_error(v, class_name, xsink);
    return nullptr;
}

//! The receiver of a pseudo-method of the <char> class that is not a character (see qore_pseudo_char_receiver())
static constexpr unsigned QORE_PSEUDO_CHAR_REFUSED = 0xffffffffu;

//! Returns the character that a pseudo-method of the <char> class is called on (qore#7363)
/** For a value of another type, the exception is raised and QORE_PSEUDO_CHAR_REFUSED, which is no code point, is
    returned; the method then returns with no value (the "argcheck" attribute of the class in qpp), and the value's bits
    are never taken for a character
*/
DLLLOCAL inline unsigned qore_pseudo_char_receiver(const QoreValue& v, ExceptionSink* xsink) {
    if (v.isChar()) [[likely]] {
        return v.getChar();
    }
    qore_raise_pseudo_receiver_type_error(v, "<char>", xsink);
    return QORE_PSEUDO_CHAR_REFUSED;
}

//! Returns the call reference that a pseudo-method of the <callref> class (\a closure_only false) or of the <closure>
//! class (\a closure_only true) is called on (see qore_pseudo_receiver())
DLLLOCAL inline const ResolvedCallReferenceNode* qore_pseudo_callref_receiver(const QoreValue& v, bool closure_only,
        const char* class_name, ExceptionSink* xsink) {
    if (v.isPointer()) [[likely]] {
        const AbstractQoreNode* n = v.getPtr();
        qore_type_t t = n ? n->getType() : NT_NOTHING;
        if (t == NT_RUNTIME_CLOSURE || (!closure_only && t == NT_FUNCREF)) [[likely]] {
            assert(v.getType() == t);
            assert(dynamic_cast<const ResolvedCallReferenceNode*>(n));
            return reinterpret_cast<const ResolvedCallReferenceNode*>(n);
        }
    }
    // see qore_pseudo_receiver()
    assert(v.isEnum() || (v.getType() != NT_RUNTIME_CLOSURE && (closure_only || v.getType() != NT_FUNCREF)));
    qore_raise_pseudo_receiver_type_error(v, class_name, xsink);
    return nullptr;
}
DLLLOCAL const QoreMethod* pseudo_classes_find_method(qore_type_t t, const char* mname, QoreClass*& qc);
//! returns true if \a mname is the name of an <object> pseudo-method (qore#8160)
/** Unlike pseudo_classes_find_method(), without the class context of the calling thread (the pseudo-methods are
    public), so that the background JIT compilation thread, which has no Qore thread data, can call it
*/
DLLLOCAL bool pseudo_classes_object_has_method(const char* mname);
//! First-byte bitmask of all built-in <hash> (and inherited <value>) pseudo-method names, populated in
//! pseudo_classes_init() (qore#9710)
DLLLOCAL extern uint64_t qore_pseudo_hash_first_char_mask[4];
//! Slow path of pseudo_classes_find_hash_method() when the first byte matches the bitmask
DLLLOCAL const QoreMethod* pseudo_classes_find_hash_method_slow(const char* mname);
//! returns the built-in <hash> (or inherited <value>) pseudo-method of the name \a mname, or nullptr (qore#9710)
/** A call of the name on a hash calls this method, whatever the hash holds under the name.  Needs no Qore thread data.
*/
static inline const QoreMethod* pseudo_classes_find_hash_method(const char* mname) {
    assert(mname);
    unsigned char c = static_cast<unsigned char>(mname[0]);
    if (!((qore_pseudo_hash_first_char_mask[c >> 6] >> (c & 63)) & 1ULL)) {
        return nullptr;
    }
    return pseudo_classes_find_hash_method_slow(mname);
}
//! returns true if \a mname is the name of a built-in <hash> (or inherited <value>) pseudo-method (qore#9710)
static inline bool pseudo_classes_hash_has_method(const char* mname) {
    return pseudo_classes_find_hash_method(mname) != nullptr;
}
//! calls the method \a m that pseudo_classes_find_hash_method() found on the hash \a h (NT_HASH), so that the method
//! is looked up once
DLLLOCAL QoreValue pseudo_hash_method_eval(const QoreMethod& m, const QoreValue h, const QoreListNode* args,
    ExceptionSink* xsink);
DLLLOCAL QoreValue pseudo_hash_method_eval(LexicalSemanticPolicy policy, const QoreMethod& m, const QoreValue h,
    const QoreListNode* args, ExceptionSink* xsink);
DLLLOCAL const QoreMethod* pseudo_classes_find_method(const QoreTypeInfo* typeInfo, const char* mname, QoreClass*& qc, bool& possible_match);
DLLLOCAL void qore_pseudo_check_return_type_info(const QoreFunction* func, const QoreTypeInfo* pseudoTypeInfo, const QoreTypeInfo*& returnTypeInfo);

#define NODE_ARRAY_LEN (NT_NUMBER + 1)

#endif
