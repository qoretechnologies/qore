/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    VarRefNode.h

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

#ifndef _QORE_VARREFNODE_H
#define _QORE_VARREFNODE_H

#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/LocalVar.h"

class VarRefNewObjectNode;
class LocalVar;
class LocalVarValue;
class Var;
struct ClosureVarValue;
class RuntimeConfig;

//! The assignment state of a local variable at a read of it, as the parser proves it (qore#5937)
enum class qore_local_read_state_e : unsigned char {
    //! assigned on every path to the read
    Assigned,
    //! assigned on no path to the read: the read gives NOTHING
    Unassigned,
    //! assigned on some paths only, or not known: an assignment parsed after the read can run before it (in a loop,
    //! an on_exit block, or a closure), or the variable can be changed through a reference
    Unknown,
};

//! Raises a parse error if \a expr is a read of a local variable proven unassigned (qore#5937) whose value is used as a
//! value of \a target_type, which does not accept NOTHING, with %strict-parse-errors
/** @param target_desc what the value is given to, for the message (ex: "the return value")

    @return -1 if the error was raised, 0 if not
*/
DLLLOCAL int qore_parse_check_unassigned_read(QoreProgram* pgm, const QoreProgramLocation* loc, const QoreValue& expr,
        const QoreTypeInfo* target_type, const char* target_desc);

class VarRefNode : public ParseNode {
public:
    union var_u {
        LocalVar* id;         // for local variables
        Var* var;             // for global variables
        ClosureVarValue* cvv; // for immediate values; used with references
    } ref;

    // takes over memory for "n"
    DLLLOCAL VarRefNode(const QoreProgramLocation* loc, char* n, qore_var_t t, bool n_has_effect = false)
            : ParseNode(loc, NT_VARREF, true, n_has_effect), name(n), type(t), new_decl(t == VT_LOCAL),
            explicit_scope(false), read_only_decl(false) {
        if (type == VT_LOCAL)
            ref.id = nullptr;
        assert(type != VT_GLOBAL && type != VT_THREAD_LOCAL);
    }

    DLLLOCAL VarRefNode(const QoreProgramLocation* loc, char* n, LocalVar* n_id, bool in_closure)
            : ParseNode(loc, NT_VARREF, true, false), name(n), new_decl(false), explicit_scope(false),
            read_only_decl(false) {
        ref.id = n_id;
        if (in_closure) {
            setClosureIntern();
        } else {
            type = VT_LOCAL;
        }
    }

    DLLLOCAL VarRefNode(const QoreProgramLocation* loc, const char* n, LocalVar* n_id, bool in_closure)
            : ParseNode(loc, NT_VARREF, true, false), name(n), new_decl(false), explicit_scope(false),
            read_only_decl(false) {
        ref.id = n_id;
        if (in_closure) {
            setClosureIntern();
        } else {
            type = VT_LOCAL;
        }
    }

    //! returns true if the two variable references refer to the same variable
    /** can be called only at parse time with the parse lock held
    */
    DLLLOCAL bool parseEqualTo(const VarRefNode& other) const;

    //! evaluates the variable as an argument of a call
    /** A value that the read gives a reference of its own to is a temporary of the statement (see evalImpl()), but a
        temporary given to a call as an argument is released when the call returns: the argument list takes the
        read's reference over and the statement does not hold the value, as for any argument

        @return the value read, referenced for the caller
    */
    DLLLOCAL virtual QoreValue evalCallArg(ExceptionSink* xsink) const;

    //! reads the variable without following a reference; the value is referenced if needs_deref is set
    DLLLOCAL QoreValue evalRaw(bool& needs_deref, ExceptionSink* xsink) const;

    //! evaluates the reference that the variable holds
    DLLLOCAL static QoreValue followReference(QoreValue v, RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink);

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    //! Returns the type of the variable, or no type for a declaration that was not parsed, as in code that is refused
    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        if (type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS)
            return ref.id ? ref.id->getTypeInfo() : nullptr;
        if (type == VT_GLOBAL || type == VT_THREAD_LOCAL)
            return ref.var->isTypeUnresolved() ? nullptr : ref.var->getTypeInfo();
        return 0;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const;

    DLLLOCAL virtual bool stayInTree() const {
        return !(type == VT_GLOBAL);
    }

    DLLLOCAL virtual bool parseIsDecl() const { return type != VT_UNRESOLVED; }
    DLLLOCAL virtual bool isDecl() const { return false; }
    DLLLOCAL bool explicitScope() const { return explicit_scope; }
    DLLLOCAL void setExplicitScope() { explicit_scope = true; }
    DLLLOCAL void setReadOnlyDecl() { read_only_decl = true; }
    DLLLOCAL bool isReadOnlyDecl() const { return read_only_decl; }
    DLLLOCAL bool parseIsReadOnly() const;

    // will only be called on *VarRefNewObjectNode objects, but this is their common class
    DLLLOCAL virtual const char* parseGetTypeName() const {
        assert(false);
        return nullptr;
    }

    // for checking for new object calls
    DLLLOCAL virtual AbstractQoreNode* makeNewCall(QoreValue args);

    DLLLOCAL bool isGlobalDecl() const { return new_decl; }
    //! returns true if the reference declares its variable (a local or a global)
    DLLLOCAL bool declaresVariable() const { return new_decl; }

    DLLLOCAL bool isGlobalVar() const { return type == VT_GLOBAL; }

    //DLLLOCAL VarRefNode* isOptimized(const QoreTypeInfo*& typeInfo) const;
    DLLLOCAL int getLValue(LValueHelper& lvh, bool for_remove) const;

    DLLLOCAL bool isRef() const {
        if (type == VT_LOCAL)
            return ref.id->isRef();
        if (type == VT_IMMEDIATE)
            return true;
        assert(type == VT_GLOBAL);
        return ref.var->isRef();
    }

    DLLLOCAL void remove(LValueRemoveHelper& lvrh);

    DLLLOCAL qore_var_t getType() const { return type; }

    //! Returns true if the variable is a local variable that is definitely assigned at this point of the parse
    /** The parse state of a local variable is flow-sensitive (see AssignedStateHelper): it is assigned on every path
        to this read and not cleared by \c remove or \c delete since; a variable of a closure or the target of a
        reference is not included, as the closure or the code given the reference can clear it where the parse does
        not see it, and neither is a variable of a reference type (such as a \c reference<int> parameter), which is
        assigned with the reference, while a read gives the referenced value, which can have no value
    */
    DLLLOCAL bool parseIsDefinitelyAssignedLocal() const {
        return type == VT_LOCAL && ref.id && !ref.id->closureUse() && ref.id->isAssigned()
            && !QoreTypeInfo::getReferenceTarget(ref.id->getTypeInfo());
    }
    DLLLOCAL const char* getName() const { return name.ostr; }
    // called when a list of variables is declared
    DLLLOCAL void makeLocal() {
        assert(type != VT_GLOBAL && type != VT_THREAD_LOCAL);
        type = VT_LOCAL;
        new_decl = true;
        ref.id = nullptr;
    }
    // called when a list of variables is declared
    DLLLOCAL virtual void makeGlobal(qore_var_t type);

    // takes the name - caller owns the memory
    DLLLOCAL char* takeName() {
        assert(name.ostr);
        return name.takeName();
    }

    DLLLOCAL void setThreadSafe() {
        if (type == VT_LOCAL)
            setThreadSafeIntern();
    }

    DLLLOCAL void setClosure() {
        if (type == VT_LOCAL || type == VT_LOCAL_TS)
            setClosureIntern();
    }

    //! marks a declared global or thread_local variable public; a module may not declare a public thread_local
    DLLLOCAL void setPublic();

    DLLLOCAL void parseAssigned() {
        assert(type != VT_IMMEDIATE);
        if (type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS)
            ref.id->parseAssigned();
    }

    //! Records that a local variable may have a value from here on; see LocalVar::parseMayBeAssigned()
    DLLLOCAL void parseMayBeAssigned() {
        assert(type != VT_IMMEDIATE);
        if ((type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS) && ref.id) {
            ref.id->parseMayBeAssigned();
        }
    }

    //! Returns the assignment state of the local variable at this read, as the parser proved it (qore#5937)
    /** Only meaningful for a parsed read of a local variable; the state of any other reference is
        qore_local_read_state_e::Assigned.
    */
    DLLLOCAL qore_local_read_state_e getReadState() const {
        return read_state;
    }

    DLLLOCAL bool scanMembers(RSetHelper& rsh);

    //! Returns the declared type info for reference creation (no narrowing)
    /** References allow write-back, so the declared type must be used instead of any
        narrowed type. For reference parameters (reference<T> or *reference<T>), extracts
        the inner type T to avoid double-wrapping in ParseReferenceNode::parseInitImpl().
    */
    DLLLOCAL const QoreTypeInfo* parseGetTypeInfoForReference() const {
        const QoreTypeInfo* rv;
        if (type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS) {
            rv = ref.id->parseGetTypeInfoForInitialAssignment();
        } else if (type == VT_GLOBAL || type == VT_THREAD_LOCAL) {
            rv = ref.var->parseGetTypeInfoForInitialAssignment();
        } else {
            rv = nullptr;
        }
        // extract inner type from reference types to avoid double-wrapping
        if (rv) {
            const QoreTypeInfo* inner = QoreTypeInfo::getReferenceTarget(rv);
            if (inner) {
                return inner;
            }
        }
        return rv;
    }

protected:
    NamedScope name;
    qore_var_t type : 4;
    bool new_decl : 1;       // is this a new variable declaration
    bool explicit_scope : 1; // scope was explicitly provided
    bool read_only_decl : 1; // declaration uses const/read-only binding syntax
    //! a declaration with a type in a discarded @debug/@assert statement, which has no variable (qore#9184)
    bool discarded_typed_decl : 1 = false;
    //! the assignment state of a local variable at this read; see getReadState()
    qore_local_read_state_e read_state = qore_local_read_state_e::Assigned;

    DLLLOCAL ~VarRefNode() {
        //printd(5, "VarRefNode::~VarRefNode() deleting variable reference %p %s\n", this, name.ostr ? name.ostr : "<taken>");
        assert(type != VT_IMMEDIATE || !ref.cvv);
        assert(type != VT_IMMEDIATE || !ref.cvv);
    }

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        if (type == VT_IMMEDIATE) {
            assert(false);
            ref.cvv->deref(xsink);
#ifdef DEBUG
            ref.cvv = nullptr;
#endif
        }
        return true;
    }

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    //! reads the value of the variable without handing it to the statement
    /** @param needs_deref set to true if the read gave the caller a reference of its own: the value was read through
        a reference, or from a closure-bound, global or thread-local variable, which is read under the variable's
        lock
    */
    DLLLOCAL QoreValue evalValue(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL void resolve(const QoreTypeInfo* typeInfo);
    DLLLOCAL int parseInitIntern(QoreParseContext& parse_context, bool is_new = false);
    DLLLOCAL AbstractQoreNode* globalMakeNewCall(QoreValue args);

    // initializes during parsing
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    //! Notes in the expression being parse-initialized that the type of the variable at this use is a narrowed type
    //! (see ParseNode::hasNarrowedType())
    DLLLOCAL void parseNoteNarrowedType(bool is_assignment = false) const;

    DLLLOCAL virtual const QoreTypeInfo* parseGetTypeInfo() const {
        if (type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS)
            return ref.id->parseGetTypeInfo();
        if (type == VT_GLOBAL || type == VT_THREAD_LOCAL)
            return ref.var->parseGetTypeInfo();
        return 0;
    }

    DLLLOCAL const QoreTypeInfo* parseGetLValueTypeInfo() const {
        if (type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS)
            return ref.id->parseGetLValueTypeInfo();
        if (type == VT_GLOBAL || type == VT_THREAD_LOCAL)
            return ref.var->parseGetTypeInfo();
        return 0;
    }

    DLLLOCAL virtual const QoreTypeInfo* parseGetTypeInfoForInitialAssignment() const {
        const QoreTypeInfo* rv;
        if (type == VT_LOCAL || type == VT_CLOSURE || type == VT_LOCAL_TS) {
            rv = ref.id->parseGetTypeInfoForInitialAssignment();
        } else if (type == VT_GLOBAL || type == VT_THREAD_LOCAL) {
            rv = ref.var->parseGetTypeInfoForInitialAssignment();
        } else {
            rv = nullptr;
        }
        if (rv && QoreTypeInfo::isReference(rv)) {
            return QoreTypeInfo::getHardReference(rv);
        }
        return rv;
    }

    DLLLOCAL void setThreadSafeIntern() {
        // a variable whose storage cannot change is left as it is: the parse error fails the parse
        if (!checkTopLevelStorage()) {
            ref.id->setClosureUse();
        }
        type = VT_LOCAL_TS;
    }

    DLLLOCAL void setClosureIntern() {
        // a variable whose storage cannot change is left as it is: the parse error fails the parse
        if (!checkTopLevelStorage()) {
            ref.id->setClosureUse();
        }
        type = VT_CLOSURE;
    }

    //! raises a parse error if the variable is a top-level local variable of an earlier parse that threads may have
    //! instantiated as a plain local variable, whose storage cannot become that of a closure-bound one (issue #6462)
    /** The top-level local variables of a Program with PO_ALLOW_REPARSE are closure-bound from their declaration
        (see push_local_var()), so this is only raised for a Program that had no PO_ALLOW_REPARSE when it declared
        the variable.

        @return -1 if the error was raised, 0 if not
    */
    DLLLOCAL int checkTopLevelStorage() const;

    DLLLOCAL VarRefNode(const QoreProgramLocation* loc, char* n, ClosureVarValue* cvv)
            : ParseNode(loc, NT_VARREF, true, false), name(n), type(VT_IMMEDIATE), new_decl(false),
            explicit_scope(false), read_only_decl(false) {
        ref.cvv = cvv;
        cvv->ref();
    }

    DLLLOCAL VarRefNode(const QoreProgramLocation* loc, char* n, Var* n_var, bool n_has_effect = false,
            bool n_new_decl = true, qore_var_t type = VT_GLOBAL) : ParseNode(loc, NT_VARREF, true, n_has_effect),
                name(n), type(type),
            new_decl(n_new_decl), explicit_scope(false), read_only_decl(false) {
        ref.var = n_var;
    }
};

class GlobalVarRefNode : public VarRefNode {
protected:
public:
    DLLLOCAL GlobalVarRefNode(const QoreProgramLocation* loc, char* n, Var* v, bool n_has_effect = false)
        : VarRefNode(loc, n, v, n_has_effect, false, v && v->isThreadLocal() ? VT_THREAD_LOCAL : VT_GLOBAL) {
        explicit_scope = true;
    }

    //! A reference to the variable of a declaration in a discarded @debug/@assert statement (qore#9184)
    /** It has no variable and is never resolved; it is a declaration with the scope of the declaration and whether
        it has a type, which the grammar reads (such as the checks of a variable declaration list and makeNewCall())

        @param has_type true if the declaration has a type
    */
    DLLLOCAL GlobalVarRefNode(const QoreProgramLocation* loc, char* n, qore_var_t type, bool has_type, bool /* discarded */)
        : VarRefNode(loc, n, (Var*)nullptr, false, true, type) {
        assert(type == VT_GLOBAL || type == VT_THREAD_LOCAL);
        explicit_scope = true;
        discarded_typed_decl = has_type;
    }

    DLLLOCAL GlobalVarRefNode(const QoreProgramLocation* loc, char* n, const QoreTypeInfo* typeInfo = nullptr,
        qore_var_t type = VT_GLOBAL);
    DLLLOCAL GlobalVarRefNode(const QoreProgramLocation* loc, char* n, QoreParseTypeInfo* parseTypeInfo,
        qore_var_t type = VT_GLOBAL);

    DLLLOCAL void reg();
};

//! AOT-reconstructed global/thread-local variable declaration with constructor initializer inside a reference
//! expression (e.g., \our Foo g() or \our Foo g().v, qore#8291).
/** Inherits from GlobalVarRefNode (NT_VARREF, VT_GLOBAL / VT_THREAD_LOCAL) so LValueHelper treats writes through
    the reference as direct assignments to the global variable without running the constructor, while reads through
    the reference evaluate \a init_expr and assign the result to the global variable, matching VarRefNewObjectNode.
*/
class AOTGlobalVarRefInitNode : public GlobalVarRefNode {
public:
    DLLLOCAL AOTGlobalVarRefInitNode(const QoreProgramLocation* loc, char* n, Var* v, QoreValue init_expr)
            : GlobalVarRefNode(loc, n, v, true), init_expr(init_expr) {
    }

    DLLLOCAL virtual ~AOTGlobalVarRefInitNode() {
        init_expr.discard(nullptr);
    }

    DLLLOCAL virtual bool stayInTree() const override {
        return true;
    }

    DLLLOCAL void setInitExpr(QoreValue expr) {
        init_expr.discard(nullptr);
        init_expr = expr;
    }

    DLLLOCAL virtual QoreValue evalCallArg(ExceptionSink* xsink) const override;

protected:
    QoreValue init_expr;

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override {
        init_expr.discard(xsink);
        init_expr = QoreValue();
        return true;
    }

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;
};

class RSetHelper;

class VarRefDeclNode : public VarRefNode {
public:
    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, qore_var_t t, const QoreTypeInfo* n_typeInfo) :
        VarRefNode(loc, n, t), parseTypeInfo(nullptr), typeInfo(n_typeInfo) {
        //printd(5, "VarRefDeclNode::VarRefDeclNode() typeInfo: %p %s type: %d (%s)\n", typeInfo, n, n_qt,
        //  getBuiltinTypeName(n_qt));
    }

    // takes over ownership of class_name
    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, qore_var_t t, char* class_name) :
        VarRefNode(loc, n, t), parseTypeInfo(new QoreParseTypeInfo(class_name)), typeInfo(0) {
        //printd(5, "VarRefDeclNode::VarRefDeclNode() this: %p typeInfo: %p %s type: %d class: %s\n", this, typeInfo,
        //  n, type, class_name);
    }

    // takes over ownership of QoreParseTypeInfo ptr
    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, qore_var_t t, QoreParseTypeInfo* n_parseTypeInfo) :
        VarRefNode(loc, n, t), parseTypeInfo(n_parseTypeInfo), typeInfo(0) {
        //printd(5, "VarRefDeclNode::VarRefDeclNode() this: %p typeInfo: %p %s type: %d class: %s\n", this, typeInfo,
        //  n, type, class_name);
    }

    // takes over ownership of QoreParseTypeInfo ptr
    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, qore_var_t t, const QoreTypeInfo* n_typeInfo,
            QoreParseTypeInfo* n_parseTypeInfo) :
            VarRefNode(loc, n, t), parseTypeInfo(n_parseTypeInfo), typeInfo(n_typeInfo) {
        //printd(5, "VarRefDeclNode::VarRefDeclNode() typeInfo: %p %s type: %d (%s)\n", typeInfo, n, n_qt,
        //  getBuiltinTypeName(n_qt));
    }

    DLLLOCAL ~VarRefDeclNode() {
        delete parseTypeInfo;
    }
    DLLLOCAL virtual bool parseIsDecl() const {
        return true;
    }
    DLLLOCAL virtual bool isDecl() const {
        return true;
    }

    // for checking for new object calls
    DLLLOCAL virtual AbstractQoreNode* makeNewCall(QoreValue args);

    DLLLOCAL QoreParseTypeInfo* takeParseTypeInfo() {
        QoreParseTypeInfo* ti = parseTypeInfo;
        parseTypeInfo = nullptr;
        return ti;
    }
    DLLLOCAL QoreParseTypeInfo* getParseTypeInfo() {
        return parseTypeInfo;
    }
    //! Returns the declared type, or no type if it is not resolved, as in a declaration that was not parsed
    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }
    DLLLOCAL virtual void makeGlobal(qore_var_t type);

    DLLLOCAL int parseInitCommon(QoreParseContext& parse_context, bool is_new = false);

protected:
    QoreParseTypeInfo* parseTypeInfo;
    const QoreTypeInfo* typeInfo;

    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, qore_var_t t, const QoreTypeInfo* n_typeInfo,
            QoreParseTypeInfo* n_parseTypeInfo, bool n_has_effect) :
        VarRefNode(loc, n, t, n_has_effect), parseTypeInfo(n_parseTypeInfo), typeInfo(n_typeInfo) {
        //printd(5, "VarRefDeclNode::VarRefDeclNode() typeInfo: %p %s type: %d (%s)\n", typeInfo, n, n_qt,
        //  getBuiltinTypeName(n_qt));
    }

    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, Var* var, const QoreTypeInfo* n_typeInfo,
            QoreParseTypeInfo* n_parseTypeInfo, qore_var_t t = VT_GLOBAL) :
        VarRefNode(loc, n, var, true, true, t), parseTypeInfo(n_parseTypeInfo), typeInfo(n_typeInfo) {
    }

    // initializes during parsing
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL VarRefDeclNode(const QoreProgramLocation* loc, char* n, ClosureVarValue* cvv,
            const QoreTypeInfo* n_typeInfo) : VarRefNode(loc, n, cvv), parseTypeInfo(0), typeInfo(n_typeInfo) {
    }
};

class VarRefImmediateNode : public VarRefDeclNode {
public:
    DLLLOCAL VarRefImmediateNode(const QoreProgramLocation* loc, char* n, ClosureVarValue* cvv,
            const QoreTypeInfo* n_typeInfo) : VarRefDeclNode(loc, n, cvv, n_typeInfo) {
        //printd(5, "VarRefImmediateNode::VarRefImmediateNode() this: %p '%s' cvv: %p\n", this, name.ostr, cvv);
    }

    DLLLOCAL virtual ~VarRefImmediateNode() {
        //printd(5, "VarRefImmediateNode::~VarRefImmediateNode() this: %p '%s'\n", this, name.ostr);
        assert(!ref.cvv);
    }

protected:
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        //printd(5, "VarRefImmediateNode::derefImpl() this: %p '%s' cvv: %p\n", this, name.ostr, ref.cvv);
        ref.cvv->deref(xsink);
#ifdef DEBUG
        ref.cvv = nullptr;
#endif
        return true;
    }

private:
    DLLLOCAL void deref() {
        assert(false);
        if (ROdereference()) {
            delete this;
        }
    }
};

// special thread-local variables with global scope used to handle module loading errors
/** created by the %try-module parse directive if module loading fails
*/
class VarRefTryModuleErrorNode : public VarRefDeclNode {
public:
    DLLLOCAL VarRefTryModuleErrorNode(const QoreProgramLocation* loc, char* n)
        : VarRefDeclNode(loc, n, VT_LOCAL, hashTypeInfo) {
    }

    DLLLOCAL virtual ~VarRefTryModuleErrorNode() {
    }
};

class VarRefNewObjectNode : public VarRefDeclNode, public FunctionCallBase {
public:
    DLLLOCAL VarRefNewObjectNode(const QoreProgramLocation* loc, char* n, const QoreTypeInfo* n_typeInfo,
            QoreParseTypeInfo* n_parseTypeInfo, QoreParseListNode* n_args, qore_var_t t) :
            VarRefDeclNode(loc, n, t, n_typeInfo, n_parseTypeInfo, true), FunctionCallBase(n_args) {
    }

    DLLLOCAL VarRefNewObjectNode(const QoreProgramLocation* loc, char* n, Var* var, QoreParseListNode* n_args,
            const QoreTypeInfo* n_typeInfo, QoreParseTypeInfo* n_parseTypeInfo, qore_var_t t = VT_GLOBAL) :
            VarRefDeclNode(loc, n, var, n_typeInfo, n_parseTypeInfo, t), FunctionCallBase(n_args) {
    }

    DLLLOCAL virtual ~VarRefNewObjectNode() {
        //printd(5, "VarRefNewObjectNode::~VarRefNewObjectNode() this: %p (%s)\n", this, getName());
        new_args.discard(nullptr);
    }

    DLLLOCAL virtual bool stayInTree() const override {
        return true;
    }

    // a declaration that already has a constructor call cannot be turned into another constructor call
    DLLLOCAL virtual AbstractQoreNode* makeNewCall(QoreValue args) override {
        return nullptr;
    }

    DLLLOCAL virtual const char* parseGetTypeName() const override {
        return typeInfo ? QoreTypeInfo::getName(typeInfo) : parseTypeInfo->cscope->getIdentifier();
    }

    DLLLOCAL QoreParseListNode* takeParseArgs() {
        QoreParseListNode* rv = parse_args;
        parse_args = nullptr;
        return rv;
    }

    //! Construct the value without assigning to the variable (for JIT split)
    DLLLOCAL QoreValue constructValue(ExceptionSink* xsink) const;

    //! returns true if the declaration creates an object of a class known at parse time with its constructor
    DLLLOCAL bool isObjectConstruct() const {
        return vrn_type == VRN_OBJECT;
    }

    //! Returns true if this is a hashdecl construction
    DLLLOCAL bool isHashDeclConstruct() const {
        return vrn_type == VRN_HASHDECL;
    }

    //! Returns true if this is a complex hash construction
    DLLLOCAL bool isComplexHashConstruct() const {
        return vrn_type == VRN_COMPLEXHASH;
    }

    //! Returns true if this is a complex list construction
    DLLLOCAL bool isComplexListConstruct() const {
        return vrn_type == VRN_COMPLEXLIST;
    }

    //! Returns true if this is an AOT-deferred object construction
    DLLLOCAL bool isDynamicObjectConstruct() const {
        return vrn_type == VRN_DYNAMIC_OBJECT;
    }

    //! Returns the class path for an AOT-deferred object construction
    DLLLOCAL const std::string& getDynamicClassName() const {
        return dynamic_class_name;
    }

    //! Returns true if this is an AOT-deferred hashdecl construction
    DLLLOCAL bool isDynamicHashDeclConstruct() const {
        return vrn_type == VRN_DYNAMIC_HASHDECL;
    }

    //! Returns the hashdecl path for an AOT-deferred hashdecl construction
    DLLLOCAL const std::string& getDynamicHashDeclName() const {
        return dynamic_hashdecl_name;
    }

    //! Returns whether runtime key checking is required for hashdecl construction
    DLLLOCAL bool getRuntimeCheck() const {
        return runtime_check;
    }

    //! Returns pre-parsed constructor args for complex-list construction
    DLLLOCAL const QoreValue& getNewArgs() const {
        return new_args;
    }

    //! a declaration that creates an object, given as an argument, is evaluated as any other expression
    DLLLOCAL virtual QoreValue evalCallArg(ExceptionSink* xsink) const override;

protected:
    template <bool Lexical>
    DLLLOCAL QoreValue evalImplInternal(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    enum vrn_type_e : unsigned char {
        VRN_NONE = 0,
        VRN_OBJECT = 1,
        VRN_HASHDECL = 2,
        VRN_COMPLEXHASH = 3,
        VRN_COMPLEXLIST = 4,
        VRN_DYNAMIC_OBJECT = 5,
        VRN_DYNAMIC_HASHDECL = 6,
    } vrn_type = VRN_NONE;
    QoreValue new_args{};
    std::string dynamic_class_name;
    std::string dynamic_hashdecl_name;
    bool runtime_check = false;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;

    // initializes during parsing
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL int parseInitConstructorCall(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            const QoreClass* qc);

    DLLLOCAL int parseInitHashDeclInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            const TypedHashDecl* hd);

    DLLLOCAL int parseInitComplexHashInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context);

    DLLLOCAL int parseInitComplexListInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context);
};

class LexicalVarRefNewObjectNode : public VarRefNewObjectNode {
public:
    using VarRefNewObjectNode::VarRefNewObjectNode;

protected:
    DLLLOCAL QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override {
        return evalImplInternal<true>(rc, needs_deref, xsink);
    }
};

//! Returns the node as a VarRefNode if it is a variable reference, otherwise nullptr
/** Only a VarRefNode (or a subclass) has the type NT_VARREF, so the type code test is equivalent to a dynamic_cast
    and does not depend on the class hierarchy walk of the C++ runtime.
*/
DLLLOCAL inline const VarRefNode* qore_get_var_ref_node(const AbstractQoreNode* n) {
    const VarRefNode* rv = (n && n->getType() == NT_VARREF) ? static_cast<const VarRefNode*>(n) : nullptr;
    assert(rv == dynamic_cast<const VarRefNode*>(n));
    return rv;
}

#endif
