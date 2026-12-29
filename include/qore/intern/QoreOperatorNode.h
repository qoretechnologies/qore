/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreOperatorNode.h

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

#ifndef _QORE_QOREOPERATORNODE_H
#define _QORE_QOREOPERATORNODE_H


#include <functional>
#include <memory>
#include <vector>
#include <cstdarg>
#include <type_traits>
#include <utility>
#include <vector>
#include "qore/intern/qore_string_private.h"

class RuntimeConfig;
class LocalVar;
class QoreObject;
class VarRefNode;

class BackgroundClosureCaptureHelper {
private:
   ExceptionSink* xsink;
   std::vector<QoreObject*> objects;
   BackgroundClosureCaptureHelper* prev;
   //! the number of operators binding implicit arguments of their own around the operand being copied
   /** see copy_value_and_resolve_lvar_refs_bound_implicit()
   */
   unsigned bound_implicit_depth = 0;
   //! true while the copy is copying the access path of an lvalue (see copy_lvalue_and_resolve_lvar_refs())
   bool lvalue_path = false;
   bool release = false;

public:
   DLLLOCAL BackgroundClosureCaptureHelper(ExceptionSink* xsink);
   DLLLOCAL ~BackgroundClosureCaptureHelper();

   DLLLOCAL void add(QoreObject* obj) {
      objects.push_back(obj);
   }

   //! Called when the copy enters an operand evaluated with the implicit arguments of an operator in the expression
   DLLLOCAL void enterBoundImplicit() {
      ++bound_implicit_depth;
   }

   //! Called when the copy leaves an operand entered with enterBoundImplicit()
   DLLLOCAL void leaveBoundImplicit() {
      assert(bound_implicit_depth);
      --bound_implicit_depth;
   }

   //! Returns true if the copy is in an operand evaluated with the implicit arguments of an operator in the expression
   DLLLOCAL bool inBoundImplicit() const {
      return bound_implicit_depth != 0;
   }

   //! Returns true while the copy is copying the access path of an lvalue (see copy_lvalue_and_resolve_lvar_refs())
   DLLLOCAL bool inLValuePath() const {
      return lvalue_path;
   }

   //! Sets whether the copy is copying the access path of an lvalue; returns the previous state
   DLLLOCAL bool setLValuePath(bool path) {
      bool rv = lvalue_path;
      lvalue_path = path;
      return rv;
   }

   DLLLOCAL std::vector<QoreObject*> takeObjects() {
      std::vector<QoreObject*> rv(std::move(objects));
      release = true;
      return rv;
   }
};

DLLLOCAL QoreValue copy_value_and_resolve_lvar_refs(const QoreValue& n, ExceptionSink* xsink);
DLLLOCAL QoreValue copy_value_and_resolve_lvar_refs(RuntimeConfig& rc, const QoreValue& n, ExceptionSink* xsink);
//! Copies the lvalue operand of an lvalue operator of a background expression (issue #5723)
/** As copy_value_and_resolve_lvar_refs(), except that its access path is kept: the nodes of its steps ([], ., casts
    and slices) are copied, and the variable or member at its root is replaced by a BackgroundLValueRootNode holding the
    value that the thread takes, with the variable's declared type
*/
DLLLOCAL QoreValue copy_lvalue_and_resolve_lvar_refs(const QoreValue& n, ExceptionSink* xsink);
//! As copy_value_and_resolve_lvar_refs() for an operand that is not the next step of an lvalue's access path
/** The key, index or other operand of a step of an lvalue's access path is a value */
DLLLOCAL QoreValue copy_value_and_resolve_lvar_refs_not_lvalue(const QoreValue& n, ExceptionSink* xsink);

//! Copies an operand that an operator evaluates with implicit arguments of its own, for the background operator
/** The background operator copies its expression with the values of the local variables and of the implicit
    arguments ($1, $$, $#) of the code that starts the thread, which the new thread does not have (see
    copy_value_and_resolve_lvar_refs()).  An operator that iterates (map, select, foldl, ...) evaluates its expression
    for each element with its own implicit arguments: in a copy of that expression they are kept, and evaluated by the
    new thread when the operator runs.
*/
DLLLOCAL QoreValue copy_value_and_resolve_lvar_refs_bound_implicit(const QoreValue& n, ExceptionSink* xsink);

//! Returns the expression that stands for a value taken when the thread starts in a copy of a background expression
typedef std::function<QoreValue(const QoreValue& start_value)> background_start_value_param_t;

//! Copies a background expression with the values taken when the thread starts replaced, for its helper function
/** The copy is the one that copy_value_and_resolve_lvar_refs() makes, but nothing is evaluated: each expression that is
    taken when the thread starts (a variable that is not global, a member of the object, an implicit argument or
    element, a closure, a reference (\c \\lvalue) and a find expression) is replaced with the expression that
    \a get_param returns.  \a get_param is called in the order in which the AST interpreter evaluates these expressions
    (issue #9669).

    @param n the expression
    @param get_param called for each expression to replace; the copy owns the expression returned
    @param xsink if an exception is raised, nothing is returned

    @return the copy, owned by the caller
*/
DLLLOCAL QoreValue copy_background_with_params(const QoreValue& n,
    const background_start_value_param_t& get_param, ExceptionSink* xsink);

//! The element scope flags of a functional operator (qore#6288)
/** A bit for each operand, by index, that the operator evaluates for each element as a statement of its own (see
    qore_expr_may_create_observable_temp()), and ValueUsed; decided by qore_parse_decide_element_scopes() when the operator is
    initialized for parsing, and again when the parse of the Program's code ends (QoreElementScopeParseHelper)
*/
class QoreElementScopeFlags {
public:
    //! set by a map or map/select operator whose value is used, which keeps the value of each element: the element
    //! loop tests it with the same load as the element scope (QoreMapOperatorNode::needsReturnValue())
    static constexpr uint8_t ValueUsed = 0x80;

    //! the flags of an operator that has not been initialized for parsing, such as one that the AOT reader or the IR
    //! interpreter creates at run time: every operand is a statement of its own, and its value is used until
    //! QoreOperatorNode::ignoreReturnValue() is called, as for QoreOperatorNode::needsReturnValue()
    static constexpr uint8_t All = 0xff;

    DLLLOCAL uint8_t get() const {
        return flags;
    }

    DLLLOCAL void set(uint8_t v) {
        flags = v;
    }

private:
    uint8_t flags = All;
};

//! decides the element scope flags of a functional operator; the argument is the operator
typedef void (*q_element_scope_decider_t)(AbstractQoreNode* op);

//! decides the element scope flags of a functional operator that has been initialized for parsing
/** Called at the end of the operator's parse initialization: decides the flags with what the parse knows then, and,
    while a QoreElementScopeParseHelper is active, decides them again when it ends: a reference to a local variable
    that an operand reads, or a closure that binds it, can be parsed after the operator
*/
DLLLOCAL void qore_parse_decide_element_scopes(AbstractQoreNode* op, q_element_scope_decider_t decide);

//! Decides the element scope flags of the functional operators initialized for parsing in its scope when it ends
/** Active while the parse initializes the code of a Program; a helper created while another one is active does
    nothing, so the flags are decided when the outermost one ends, after all the code has been initialized
*/
class QoreElementScopeParseHelper {
public:
    DLLLOCAL QoreElementScopeParseHelper();
    DLLLOCAL ~QoreElementScopeParseHelper();

    QoreElementScopeParseHelper(const QoreElementScopeParseHelper&) = delete;
    QoreElementScopeParseHelper& operator=(const QoreElementScopeParseHelper&) = delete;

private:
    //! the operators to decide, each with a reference of its own; null if another helper is active
    std::unique_ptr<std::vector<std::pair<AbstractQoreNode*, q_element_scope_decider_t>>> ops;
};

class QoreOperatorNode : public ParseNode {
private:
   bool in_parentheses;
   //! true if this is a QoreCastOperatorNode (see qore_get_cast_operator_node())
   bool cast_operator = false;
   //! true if this is a QoreDotEvalOperatorNode (see qore_get_dot_eval_operator_node())
   bool dot_eval_operator = false;
protected:
   bool ref_rv;

   //! Marks the node as a QoreCastOperatorNode; called only by its constructor
   DLLLOCAL void setCastOperator() {
      cast_operator = true;
   }

   //! Marks the node as a QoreDotEvalOperatorNode; called only by its constructor
   DLLLOCAL void setDotEvalOperator() {
      dot_eval_operator = true;
   }

   DLLLOCAL virtual ~QoreOperatorNode() {}

   DLLLOCAL virtual void ignoreReturnValueImpl() {}

public:
   DLLLOCAL QoreOperatorNode(const QoreProgramLocation* loc, bool n_ref_rv = true) : ParseNode(loc, NT_OPERATOR),
        in_parentheses(false), ref_rv(n_ref_rv) {
   }

   // returns the type name as a c string
   DLLLOCAL virtual const char *getTypeName() const = 0;

   //! Returns the expression's result type info, or nullptr if unknown
   /** Overridden by operator subclasses that know their result type at parse time.
       Used by getExprTypeInfo() in IR lowering for type-aware code generation.
   */
   DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const { return nullptr; }

   //! Returns true if the operator can give no value although its result type does not accept NOTHING
   /** foldl and foldr give no value for an empty list, while their type is that of the values that they combine, and
       so do operators that can give the missing value of such an operand as their result.  Known after the parse
       initialization of the operator.
   */
   DLLLOCAL virtual bool mayGiveNothing() const { return false; }

   DLLLOCAL void ignoreReturnValue() {
      ref_rv = false;
      ignoreReturnValueImpl();
   }

   DLLLOCAL bool getInParentheses() const {
       return in_parentheses;
   }

   //! Returns true if this is a QoreCastOperatorNode
   DLLLOCAL bool isCastOperator() const {
       return cast_operator;
   }

   //! Returns true if this is a QoreDotEvalOperatorNode
   DLLLOCAL bool isDotEvalOperator() const {
       return dot_eval_operator;
   }

   //! Returns true if the operator's return value is used
   DLLLOCAL bool needsReturnValue() const {
       return ref_rv;
   }

   DLLLOCAL void setInParentheses() {
       in_parentheses = true;
   }

   DLLLOCAL virtual bool hasEffect() const = 0;
   DLLLOCAL virtual bool hasEffectAsRoot() const = 0;

   DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const = 0;
};

//! Returns true if the expression \a v is an operator that can give no value although its type does not show it
/** To be called only after the parse initialization of the expression; see QoreOperatorNode::mayGiveNothing()
*/
static inline bool qore_operator_may_give_nothing(const QoreValue& v) {
    const AbstractQoreNode* n = v.hasNode() ? v.getInternalNode() : nullptr;
    return n && n->getType() == NT_OPERATOR && static_cast<const QoreOperatorNode*>(n)->mayGiveNothing();
}

//! Notes that the expression that is parsed for Program::getExpression() can store a value in its Program (qore#9790)
/** Does nothing in the parse of other code
*/
DLLLOCAL void qore_note_storing_expression();

class LValueOperatorNode : public QoreOperatorNode {
public:
    DLLLOCAL LValueOperatorNode(const QoreProgramLocation* loc) : QoreOperatorNode(loc) {
    }

    DLLLOCAL virtual bool hasEffect() const {
        return true;
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        return true;
    }

    //! Returns true if the operator can store a value in its lvalue other than one that the lvalue had
    /** False for an operator that only counts or takes values out.  An expression with any other operator counts as one
        that adds code to its Program, as the value can be code or an object (qore#9790)
    */
    DLLLOCAL virtual bool storesValue() const {
        return true;
    }

    DLLLOCAL int checkLValue(QoreValue exp, int pflag, bool assignment = true,
            qore_lvalue_use_e use = qore_lvalue_use_e::MODIFY) {
        if (exp) {
            int lvalue_err = check_lvalue(exp, assignment, use);
            if (lvalue_err) {
                if (lvalue_err == -1) {
                    parse_error(*loc, "expecting lvalue for %s, got '%s' instead", getTypeName(),
                        exp.getTypeName());
                }
                return lvalue_err;
            } else if ((pflag & PF_CONST_METHOD) && check_const_method_lvalue(loc, exp)) {
                return -2;
            } else if (pflag & PF_BACKGROUND_EXPR) {
                // a local, a member, or a value contained in one, which the thread copies (issue #5723)
                qore_background_lvalue_e kind = parse_check_background_lvalue(exp);
                if (kind != qore_background_lvalue_e::SHARED) {
                    parse_raise_background_lvalue_error(loc, kind, getTypeName());
                    return -1;
                }
            }
            if (storesValue()) {
                qore_note_storing_expression();
            }
        }
        return 0;
    }
};

//! the keys and indices of an lvalue path, the one nearest the root first, cached in the path's last step
/** Created once for a path whose keys LValueHelper evaluates before it resolves the path, as at least two of them
    need an evaluation (qore#5753)
*/
struct QoreLValuePathKeys {
    std::vector<QoreValue> keys;
};

//! the cached keys of an lvalue path (see QoreLValuePathKeys), owned by the last step of the path
class QoreLValuePathKeyCache {
public:
    DLLLOCAL QoreLValuePathKeyCache() = default;
    DLLLOCAL ~QoreLValuePathKeyCache() {
        delete keys.load(std::memory_order_relaxed);
    }
    QoreLValuePathKeyCache(const QoreLValuePathKeyCache&) = delete;
    QoreLValuePathKeyCache& operator=(const QoreLValuePathKeyCache&) = delete;

    //! -1 if not known yet, 0 if the keys are not evaluated first, 1 if they are (keys is then set)
    std::atomic<int8_t> state{-1};
    //! the keys, set before state is 1
    std::atomic<const QoreLValuePathKeys*> keys{nullptr};
};

template <class T = QoreOperatorNode>
class QoreSingleExpressionOperatorNode : public T {
protected:
    QoreValue exp{};

    DLLLOCAL ~QoreSingleExpressionOperatorNode() {
        // only a node deleted without being released holds a value here; see derefImpl()
        exp.discard(nullptr);
    }

    //! Releases the operand with the caller's exception sink
    /** The copy that the background operator makes holds runtime values, whose release can run destructors; their
        exceptions go to the thread releasing the node (see CallReferenceCallNode::derefImpl()), as the destructor has
        no exception sink.
    */
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        exp.discard(xsink);
        exp = QoreValue();
        return T::derefImpl(xsink);
    }

public:
    DLLLOCAL QoreSingleExpressionOperatorNode(const QoreProgramLocation* loc, QoreValue exp) : T(loc), exp(exp) {
    }

    DLLLOCAL QoreValue getExp() const {
        return exp;
    }

    DLLLOCAL QoreValue takeExp() {
        QoreValue rv = exp;
        exp = QoreValue();
        return rv;
    }

    template <class O>
    DLLLOCAL QoreSingleExpressionOperatorNode* makeSpecialization() {
        QoreValue e = exp;
        exp = QoreValue();
        SimpleRefHolder<QoreSingleExpressionOperatorNode> del(this);
        O* rv = new O(this->loc, e);
        if (!this->ref_rv)
            rv->ignoreReturnValue();
        return rv;
    }

    DLLLOCAL virtual bool hasEffect() const {
        return exp.hasEffect();
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        if constexpr (std::is_convertible_v<const T*, const LValueOperatorNode*>) {
            return true;
        } else {
            return dynamic_cast<const LValueOperatorNode*>(this) != nullptr;
        }
    }

    template <class O>
    DLLLOCAL O* copyBackgroundExplicit(ExceptionSink* xsink) const {
        // the operand of an lvalue operator is an lvalue (issue #5723)
        ValueHolder n_exp(std::is_base_of<LValueOperatorNode, T>::value
            ? copy_lvalue_and_resolve_lvar_refs(exp, xsink)
            : copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        return new O(this->loc, n_exp.release());
    }
};

template <class T = QoreOperatorNode>
class QoreSingleValueExpressionOperatorNode : public T {
protected:
    QoreValue exp{};

    DLLLOCAL ~QoreSingleValueExpressionOperatorNode() {
        // only a node deleted without being released holds a value here; see derefImpl()
        exp.discard(nullptr);
    }

    //! Releases the operand with the caller's exception sink; see QoreSingleExpressionOperatorNode::derefImpl()
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        exp.discard(xsink);
        exp.clear();
        return T::derefImpl(xsink);
    }

public:
    DLLLOCAL QoreSingleValueExpressionOperatorNode(const QoreProgramLocation* loc, QoreValue exp) : T(loc), exp(exp) {
    }

    DLLLOCAL QoreValue getExp() const {
        return exp;
    }

    DLLLOCAL QoreValue takeExp() {
        QoreValue rv = exp;
        exp.clear();
        return rv;
    }

    template <class O>
    DLLLOCAL QoreSingleValueExpressionOperatorNode* makeSpecialization() {
        QoreValue e = exp;
        exp.clear();
        SimpleRefHolder<QoreSingleValueExpressionOperatorNode> del(this);
        O* rv = new O(this->loc, e);
        if (!this->ref_rv)
            rv->ignoreReturnValue();
        return rv;
    }

    DLLLOCAL virtual bool hasEffect() const {
        return exp.hasEffect();
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        if constexpr (std::is_convertible_v<const T*, const LValueOperatorNode*>) {
            return true;
        } else {
            return dynamic_cast<const LValueOperatorNode*>(this) != nullptr;
        }
    }

    template <class O>
    DLLLOCAL O* copyBackgroundExplicit(ExceptionSink* xsink) const {
        // the operand of an lvalue operator is an lvalue (issue #5723)
        ValueHolder n_exp(std::is_base_of<LValueOperatorNode, T>::value
            ? copy_lvalue_and_resolve_lvar_refs(exp, xsink)
            : copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        return new O(this->loc, n_exp.release());
    }
};

template <class T = QoreOperatorNode>
class QoreBinaryOperatorNode : public T {
protected:
    QoreValue left, right;
    //! whether the right operand can change a value that the left operand gave: -1 not known yet; see snapshotLeft()
    mutable std::atomic<signed char> snapshot_left{-1};

public:
    DLLLOCAL QoreBinaryOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right) : T(loc), left(left), right(right) {
    }

    //! copies the operands as they are, as the implicit copy did before snapshot_left (qore#7722)
    DLLLOCAL QoreBinaryOperatorNode(const QoreBinaryOperatorNode& old) : T(old), left(old.left), right(old.right),
            snapshot_left(old.snapshot_left.load(std::memory_order_relaxed)) {
    }

    DLLLOCAL ~QoreBinaryOperatorNode() {
        // only a node deleted without being released holds values here; see derefImpl()
        left.discard(nullptr);
        right.discard(nullptr);
    }

    //! Releases the operands with the caller's exception sink; see QoreSingleExpressionOperatorNode::derefImpl()
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        left.discard(xsink);
        left = QoreValue();
        right.discard(xsink);
        right = QoreValue();
        return T::derefImpl(xsink);
    }

    template<typename U>
    DLLLOCAL QoreBinaryOperatorNode* makeSpecialization() {
        QoreValue l = left, r = right;
        left = right = QoreValue();
        SimpleRefHolder<QoreBinaryOperatorNode> del(this);
        U* rv = new U(this->loc, l, r);
        if (!this->ref_rv)
            rv->ignoreReturnValue();
        return rv;
    }

    DLLLOCAL QoreValue swapLeft(QoreValue n_left) {
        QoreValue old_l = left;
        left = n_left;
        return old_l;
    }

    DLLLOCAL QoreValue swapRight(QoreValue n_right) {
        QoreValue old_r = right;
        right = n_right;
        return old_r;
    }

    DLLLOCAL QoreValue getLeft() const {
        return left;
    }

    DLLLOCAL QoreValue getRight() const {
        return right;
    }

    DLLLOCAL virtual bool hasEffect() const {
        return left.hasEffect() || right.hasEffect();
    }

    //! returns true if the right operand can change a value that the left operand gave, so that the left operand's
    //! value is held with a reference of its own (QoreLeftOperandEvalHolder; qore#7722, qore#8997)
    /** Any right operand that is evaluated can, except the read of a variable that cannot hold a reference: an
        assignment, a change operator or a call can be nested in any expression (in an argument of a call to a function
        that has no effect itself, or in an element of a list), so the test is not whether the operand has an effect.
        A variable that holds a reference is read through it, which can run code
    */
    DLLLOCAL bool snapshotLeft() const {
        // computed when the operator is first evaluated, after its operands have been initialized
        signed char s = snapshot_left.load(std::memory_order_relaxed);
        if (s < 0) {
            s = right.needsEval() && (right.getType() != NT_VARREF || variableReadCanRunCode()) ? 1 : 0;
            snapshot_left.store(s, std::memory_order_relaxed);
        }
        return s;
    }

    //! returns true if the evaluation of the right operand, a variable reference, can run code; see snapshotLeft()
    DLLLOCAL bool variableReadCanRunCode() const {
        assert(right.getType() == NT_VARREF);
        // a variable reference that has an effect is a declaration that constructs its value, whose constructor and
        // arguments can change a variable
        if (right.hasEffect()) {
            return true;
        }
        // a variable declared without a type (or with one that takes any value) can hold a reference, as can one
        // declared with a reference type
        const QoreTypeInfo* ti = right.get<const VarRefNode>()->getTypeInfo();
        return !QoreTypeInfo::hasType(ti) || QoreTypeInfo::isReference(ti);
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        if constexpr (std::is_convertible_v<const T*, const LValueOperatorNode*>) {
            return true;
        } else {
            return dynamic_cast<const LValueOperatorNode*>(this) != nullptr;
        }
    }

    template <class O>
    DLLLOCAL O* copyBackgroundExplicit(ExceptionSink* xsink) const {
        // the left operand of an lvalue operator is an lvalue, and the left operand of a step of an lvalue's access
        // path is the next step; the right operand is a value (issue #5723)
        ValueHolder n_left(std::is_base_of<LValueOperatorNode, T>::value
            ? copy_lvalue_and_resolve_lvar_refs(left, xsink)
            : copy_value_and_resolve_lvar_refs(left, xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_right(copy_value_and_resolve_lvar_refs_not_lvalue(right, xsink), xsink);
        if (*xsink)
            return nullptr;
        return new O(this->loc, n_left.release(), n_right.release());
    }

    //! Copies an operator that evaluates one of its operands for each element with implicit arguments of its own
    /** The implicit arguments of that operand are kept for the new thread; see
        copy_value_and_resolve_lvar_refs_bound_implicit().

        @param left_per_element true if the left operand is the one evaluated for each element, false for the right
    */
    template <class O>
    DLLLOCAL O* copyBackgroundIterating(ExceptionSink* xsink, bool left_per_element) const {
        ValueHolder n_left(left_per_element
            ? copy_value_and_resolve_lvar_refs_bound_implicit(left, xsink)
            : copy_value_and_resolve_lvar_refs(left, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        ValueHolder n_right(left_per_element
            ? copy_value_and_resolve_lvar_refs(right, xsink)
            : copy_value_and_resolve_lvar_refs_bound_implicit(right, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        return new O(this->loc, n_left.release(), n_right.release());
    }
};

class QoreBoolBinaryOperatorNode : public QoreBinaryOperatorNode<> {
public:
    DLLLOCAL QoreBoolBinaryOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreBinaryOperatorNode<>(loc, left, right) {
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return boolTypeInfo;
    }
};

class QoreIntBinaryOperatorNode : public QoreBinaryOperatorNode<> {
public:
    DLLLOCAL QoreIntBinaryOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreBinaryOperatorNode<>(loc, left, right) {
    }

    //! Returns the result type: that of the plugin operation that the operator resolved at parse time, if any, or int
    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return plugin_operation ? plugin_type_info : bigIntTypeInfo;
    }

protected:
    //! true if the operator resolved a plugin operation at parse time, whose result type is plugin_type_info
    /** The IR lowering selects the operations that use the operator's value, such as the plugin subscript
        operation of a DataFrame subscript whose key is a RowMask expression, by the operator's type (qore#6141)
    */
    bool plugin_operation = false;
    //! the result type of the plugin operation that the operator resolved at parse time
    const QoreTypeInfo* plugin_type_info = nullptr;

    //! Sets the result type of the plugin operation that the operator resolved at parse time
    DLLLOCAL void setPluginTypeInfo(const QoreTypeInfo* type_info) {
        plugin_operation = true;
        plugin_type_info = type_info;
    }

    //! Takes the result type of the plugin operation of the operator that this one is a copy of
    DLLLOCAL void copyPluginTypeInfo(const QoreIntBinaryOperatorNode& old) {
        plugin_operation = old.plugin_operation;
        plugin_type_info = old.plugin_type_info;
    }
};

#define OP_COMMON protected:\
    DLLLOCAL static QoreString& op_str;\
public:\
    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override {del = false;return &op_str;}\
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override {qore_string_private::get(str)->concatAsciiName(op_str);return 0;}\
    DLLLOCAL virtual const char* getTypeName() const override {return op_str.getBuffer();}

template <unsigned int N, class T = QoreOperatorNode>
class QoreNOperatorNodeBase : public T {
protected:
    QoreValue e[N];

    DLLLOCAL virtual ~QoreNOperatorNodeBase() {
        // only a node deleted without being released holds values here; see derefImpl()
        for (unsigned i = 0; i < N; ++i) {
            e[i].discard(nullptr);
        }
    }

    //! Releases the operands with the caller's exception sink; see QoreSingleExpressionOperatorNode::derefImpl()
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        for (unsigned i = 0; i < N; ++i) {
            e[i].discard(xsink);
            e[i] = QoreValue();
        }
        return T::derefImpl(xsink);
    }

public:
    DLLLOCAL QoreNOperatorNodeBase(const QoreProgramLocation* loc, QoreValue a0, ...) : T(loc) {
        e[0] = a0;
        va_list ap;
        va_start(ap, a0);
        for (unsigned int i = 1; i < N; ++i)
            e[i] = va_arg(ap, QoreSimpleValue);
        va_end(ap);
    }

    DLLLOCAL QoreValue get(unsigned i) const {
        assert(i < N);
        return e[i];
    }

    DLLLOCAL virtual bool hasEffect() const {
        for (unsigned int i = 0; i < N; ++i)
            if (e[i].hasEffect())
                return true;
        return false;
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        if constexpr (std::is_convertible_v<const T*, const LValueOperatorNode*>) {
            return true;
        } else {
            return dynamic_cast<const LValueOperatorNode*>(this) != nullptr;
        }
    }
};

// include operator headers
#include "qore/intern/QoreDeleteOperatorNode.h"
#include "qore/intern/QoreRemoveOperatorNode.h"
#include "qore/intern/QoreSpliceOperatorNode.h"
#include "qore/intern/QoreExtractOperatorNode.h"
#include "qore/intern/QoreCastOperatorNode.h"
#include "qore/intern/QoreKeysOperatorNode.h"
#include "qore/intern/QoreUnaryMinusOperatorNode.h"
#include "qore/intern/QoreUnaryPlusOperatorNode.h"
#include "qore/intern/QoreReadReferenceOperatorNode.h"
#include "qore/intern/QoreLogicalNotOperatorNode.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/QoreLogicalEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalAbsoluteEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalNotEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalAbsoluteNotEqualsOperatorNode.h"
#include "qore/intern/QoreModuloOperatorNode.h"
#include "qore/intern/QoreBinaryAndOperatorNode.h"
#include "qore/intern/QoreBinaryOrOperatorNode.h"
#include "qore/intern/QoreBinaryXorOperatorNode.h"
#include "qore/intern/QoreBinaryNotOperatorNode.h"
#include "qore/intern/QoreShiftLeftOperatorNode.h"
#include "qore/intern/QoreShiftRightOperatorNode.h"
#include "qore/intern/QoreExistsOperatorNode.h"
#include "qore/intern/QoreElementsOperatorNode.h"
#include "qore/intern/QoreInstanceOfOperatorNode.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/QoreRegexMatchOperatorNode.h"
#include "qore/intern/QoreRegexNMatchOperatorNode.h"
#include "qore/intern/QoreRegexExtractOperatorNode.h"
#include "qore/intern/QoreRegexSubstOperatorNode.h"
#include "qore/intern/QoreTransliterationOperatorNode.h"
#include "qore/intern/QoreBinaryLValueOperatorNode.h"
#include "qore/intern/QoreAssignmentOperatorNode.h"
#include "qore/intern/QoreListAssignmentOperatorNode.h"
#include "qore/intern/QorePlusEqualsOperatorNode.h"
#include "qore/intern/QoreIntPlusEqualsOperatorNode.h"
#include "qore/intern/QoreMinusEqualsOperatorNode.h"
#include "qore/intern/QoreIntMinusEqualsOperatorNode.h"
#include "qore/intern/QoreOrEqualsOperatorNode.h"
#include "qore/intern/QoreAndEqualsOperatorNode.h"
#include "qore/intern/QoreModuloEqualsOperatorNode.h"
#include "qore/intern/QoreMultiplyEqualsOperatorNode.h"
#include "qore/intern/QoreDivideEqualsOperatorNode.h"
#include "qore/intern/QoreXorEqualsOperatorNode.h"
#include "qore/intern/QoreShiftLeftEqualsOperatorNode.h"
#include "qore/intern/QoreShiftRightEqualsOperatorNode.h"
#include "qore/intern/QorePostIncrementOperatorNode.h"
#include "qore/intern/QoreIntPostIncrementOperatorNode.h"
#include "qore/intern/QorePostDecrementOperatorNode.h"
#include "qore/intern/QoreIntPostDecrementOperatorNode.h"
#include "qore/intern/QorePreIncrementOperatorNode.h"
#include "qore/intern/QoreIntPreIncrementOperatorNode.h"
#include "qore/intern/QorePreDecrementOperatorNode.h"
#include "qore/intern/QoreIntPreDecrementOperatorNode.h"
#include "qore/intern/QoreLogicalLessThanOperatorNode.h"
#include "qore/intern/QoreLogicalGreaterThanOrEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalGreaterThanOperatorNode.h"
#include "qore/intern/QoreLogicalLessThanOrEqualsOperatorNode.h"
#include "qore/intern/QoreDivisionOperatorNode.h"
#include "qore/intern/QoreQuestionMarkOperatorNode.h"
#include "qore/intern/QoreMapOperatorNode.h"
#include "qore/intern/QoreMapSelectOperatorNode.h"
#include "qore/intern/QoreHashMapOperatorNode.h"
#include "qore/intern/QoreHashMapSelectOperatorNode.h"
#include "qore/intern/QoreFoldlOperatorNode.h"
#include "qore/intern/QoreSelectOperatorNode.h"
#include "qore/intern/QoreIterateOperatorNode.h"
#include "qore/intern/QoreStreamingOperatorNode.h"
#include "qore/intern/QoreNullCoalescingOperatorNode.h"
#include "qore/intern/QoreValueCoalescingOperatorNode.h"
#include "qore/intern/QoreChompOperatorNode.h"
#include "qore/intern/QoreTrimOperatorNode.h"
#include "qore/intern/QoreSquareBracketsOperatorNode.h"
#include "qore/intern/QoreShiftOperatorNode.h"
#include "qore/intern/QoreUnshiftOperatorNode.h"
#include "qore/intern/QorePopOperatorNode.h"
#include "qore/intern/QorePushOperatorNode.h"
#include "qore/intern/QoreLogicalAndOperatorNode.h"
#include "qore/intern/QoreLogicalOrOperatorNode.h"
#include "qore/intern/QoreLogicalComparisonOperatorNode.h"
#include "qore/intern/QorePlusOperatorNode.h"
#include "qore/intern/QoreMinusOperatorNode.h"
#include "qore/intern/QoreMultiplicationOperatorNode.h"
#include "qore/intern/QoreBackgroundOperatorNode.h"
#include "qore/intern/QoreRangeOperatorNode.h"
#include "qore/intern/QoreSquareBracketsRangeOperatorNode.h"

#endif
