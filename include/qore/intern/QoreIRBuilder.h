/* -*- indent-tabs-mode: nil -*- */
/*
    QoreIRBuilder.h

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

#ifndef _QORE_INTERN_QOREIRBUILDER_H
#define _QORE_INTERN_QOREIRBUILDER_H

#include <qore/intern/QoreIR.h>

//! true if an instruction with the opcode builds a container (see QoreIRRegionRecord)
DLLLOCAL bool qore_ir_takes_region_exception_target(QoreIROpcode opcode);
//! the instructions appended in the body of a functional loop (a map, select or fold expression)
/** The body keeps the values of an element until the next element replaces them: the instruction whose result
    replaces one releases it, and a destructor can raise an exception there.  When the body is lowered, the lowering
    gives the container instructions whose elements can hold an object the handler that was innermost when they were
    appended, and a release check (QoreIRReleaseCheck) after them, and the loop's back-edge a release check when a value of
    the body can hold an object; the IR interpreter checks the sink there, and native code checks it after the release
    with the handler (qore#6072).  The instructions of values that cannot hold an object get nothing, so such loops
    are as before.
*/
struct QoreIRRegionRecord {
    //! the lowering's stack of handlers
    const std::vector<QoreIRBasicBlock*>* exception_stack = nullptr;
    //! a container instruction with the handler that was innermost when it was appended
    struct Container {
        QoreIRInstruction* inst;
        //! the block that the instruction is in
        QoreIRBasicBlock* block;
        QoreIRBasicBlock* handler;
    };
    std::vector<Container> containers;
    //! a Phi with the handler that was innermost when it was appended: the IR interpreter releases the Phi's previous
    //! value when it gives the Phi its new one, at the start of the block
    std::vector<Container> phis;
    //! the other instructions with a result
    std::vector<QoreIRInstruction*> values;
};

//! Returns true if an assignment to an lvalue of the type leaves every value of an lvalue of the identical declared
//! type unchanged, with no conversion and no check that depends on the context of the assignment (qore#7856)
/** The or-nothing forms of \c object, of a hashdecl type and of a complex hash or list type (not a soft list),
    without a type parameter; NOTHING passes such a type unchanged.  A store to a local of such a type of the value of
    a member of self of the identical type needs no conversion (QoreIRValueFacts::exact_lvalue_type) unless the member
    holds a destroyed object or a freed container (qore_rt_exact_member_store_value(), qore#9601).
*/
DLLLOCAL bool qore_ir_store_type_is_exact(const QoreTypeInfo* ti);

class QoreIRBuilder {
public:
    explicit QoreIRBuilder(QoreIRFunction* func = nullptr);

    void setFunction(QoreIRFunction* func);
    void setBlock(QoreIRBasicBlock* block);

    //! Appends an instruction to the current block, recording the temp scope of the statement being lowered
    /** An instruction that raises an exception and branches to a handler in the same frame releases the temps of
        this scope before branching (see design/ir-exception-branch-temp-scope.md); 0 means that the statement
        creates no node temps, and nothing is released.  PushTempMark and DiscardTemps set their own scope
        afterwards.
    */
    template <typename T, typename... Args>
    T* append(Args&&... args) {
        T* inst = block->template appendInstruction<T>(std::forward<Args>(args)...);
        inst->temp_scope_id = exception_temp_scope_id;
        inst->stmt_loc = stmt_loc;
        countInstruction();
        if (region_record) {
            recordRegionInstruction(inst);
        }
        return inst;
    }

    //! counts an instruction for the work of the lowering in progress (see QorePendingRequestHold::addInstruction())
    static void countInstruction();

    //! sets the record of the body of a functional loop that the instructions appended from now on go to
    /** @param record the record, or nullptr to end the region (see QoreIRRegionRecord)

        @return the previous record, to restore when the body is lowered
    */
    QoreIRRegionRecord* setRegionRecord(QoreIRRegionRecord* record) {
        QoreIRRegionRecord* old = region_record;
        region_record = record;
        return old;
    }

    //! returns the record of the body of the functional loop that is being lowered, if any
    QoreIRRegionRecord* getRegionRecord() const {
        return region_record;
    }

    //! sets the location of the statement whose code the instructions appended from now on are, and returns the
    //! previous one (see QoreIRInstruction::stmt_loc)
    const QoreProgramLocation* setStatementLocation(const QoreProgramLocation* loc) {
        const QoreProgramLocation* old = stmt_loc;
        stmt_loc = loc;
        return old;
    }

    //! returns the location of the statement whose code is being lowered (see QoreIRInstruction::stmt_loc)
    const QoreProgramLocation* getStatementLocation() const {
        return stmt_loc;
    }

    QoreIRFunction* getFunction() const;
    QoreIRBasicBlock* getBlock() const;
    QoreIRBasicBlock* createBlock(const std::string& name);

    QoreIRConstInstruction* createConstInt(int64_t value, const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstFloat(double value, const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstBool(bool value, const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstChar(unsigned value, const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstNothing(const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstNull(const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstString(const std::string& value, const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstDate(int64_t microseconds, bool is_relative,
        const QoreProgramLocation* loc = nullptr);
    QoreIRConstInstruction* createConstEnum(const QoreEnumMember* member,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createMakeList(const std::vector<QoreIRValue>& values,
        const QoreProgramLocation* loc = nullptr, const QoreTypeInfo* typeInfo = nullptr);
    QoreIRInstruction* createMakeHash(const std::vector<QoreIRValue>& values,
        const QoreProgramLocation* loc = nullptr, const QoreTypeInfo* typeInfo = nullptr);
    QoreIRInstruction* createSizedHash(QoreIRValue capacity,
        const QoreProgramLocation* loc = nullptr, const QoreTypeInfo* typeInfo = nullptr);
    QoreIRInstruction* createMakeHashConstKeys(std::vector<std::string>&& keys,
        const std::vector<QoreIRValue>& values, const QoreProgramLocation* loc = nullptr,
        const QoreTypeInfo* typeInfo = nullptr);
    QoreIRInstruction* createEmptyList(const QoreProgramLocation* loc = nullptr,
        const QoreTypeInfo* element_type = nullptr);
    QoreIRInstruction* createSizedList(QoreIRValue capacity, const QoreProgramLocation* loc = nullptr,
        const QoreTypeInfo* element_type = nullptr);
    QoreIRInstruction* createListAppend(QoreIRValue list, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListSetLength(QoreIRValue list, QoreIRValue length,
        const QoreProgramLocation* loc = nullptr);
    //! Sets the type of a map or map/select result list from the common value type; see
    //! QoreIROpcode::ListSetCommonType
    QoreIRInstruction* createListSetCommonType(QoreIRValue list, QoreIRValue state, const QoreTypeInfo* element_type,
        const QoreProgramLocation* loc = nullptr);
    //! Sets a key of a hash map result and folds the value type into the common value type; see
    //! QoreIROpcode::HashSetKeyValueFold
    QoreIRInstruction* createHashSetKeyValueFold(QoreIRValue hash, QoreIRValue key, QoreIRValue value,
        QoreIRValue state, QoreIRValue index, const QoreProgramLocation* loc = nullptr);
    //! Sets the type of a hash map result from the common value type; see QoreIROpcode::HashSetCommonType
    QoreIRInstruction* createHashSetCommonType(QoreIRValue hash, QoreIRValue state,
        const QoreProgramLocation* loc = nullptr);
    //! Appends a value to a map result list as the AST interpreter pushes it and folds its type into the common
    //! value type; see QoreIROpcode::ListAppendElement
    QoreIRInstruction* createListAppendElement(QoreIRValue list, QoreIRValue value, QoreIRValue state,
        const QoreProgramLocation* loc = nullptr);
    //! Checks for cancellation when \a count is a positive multiple of 100; see QoreIROpcode::CheckCancelEvery
    /** @param limit the limit of a drop operator, or an invalid value for none
    */
    QoreIRInstruction* createCheckCancelEvery(QoreIRValue count, QoreIRCancelPoint point,
        const QoreProgramLocation* loc = nullptr, QoreIRValue limit = QoreIRValue());
    //! The same with the point as a value that exists already, for a check in a loop
    QoreIRInstruction* createCheckCancelEvery(QoreIRValue count, QoreIRValue point, QoreIRValue limit,
        const QoreProgramLocation* loc = nullptr);
    //! Raises RANGE-ERROR if the bound \a which of a range is NOTHING; see QoreIROpcode::CheckRangeBound
    QoreIRInstruction* createCheckRangeBound(QoreIRValue bound, QoreIRRangeBound which,
        const QoreProgramLocation* loc = nullptr);
    //! Applies selectors of a list of selectors with ranges; see QoreIROpcode::ListSelectorStep
    /** @param result the result of the Begin step; ignored with QoreIRListSelectorFlag::Begin
        @param seq the sequence
        @param flags the QoreIRListSelectorFlag flags
        @param selectors the indexes and the starts and ends of ranges; can be empty only with
        QoreIRListSelectorFlag::Begin

        @return the instruction, which has a result only with QoreIRListSelectorFlag::Begin
    */
    QoreIRInstruction* createListSelectorStep(QoreIRValue result, QoreIRValue seq, int64_t flags,
        const std::vector<QoreIRValue>& selectors, const QoreProgramLocation* loc = nullptr);
    //! Sets the type of a select result list from its values; see QoreIROpcode::ListSetScannedType
    /** @param list the result list
        @param element_type the element type of the list created by the AST interpreter; ignored when \a source is
        valid
        @param source the source of the operator, or an invalid value
        @param loc the source location
        @param source_flags the QoreIRListSourceFlag flags of the source
    */
    QoreIRInstruction* createListSetScannedType(QoreIRValue list, const QoreTypeInfo* element_type,
        QoreIRValue source, const QoreProgramLocation* loc = nullptr, int64_t source_flags = 0);
    QoreIRInstruction* createListSize(QoreIRValue list, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListGetInt(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListGetFloat(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListGetValue(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListGetValueNoRef(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListSetInt(QoreIRValue list, QoreIRValue index, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListSetFloat(QoreIRValue list, QoreIRValue index, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createListSetValue(QoreIRValue list, QoreIRValue index, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr, const QoreTypeInfo* element_type = nullptr);
    QoreIRInstruction* createGetObjectClass(QoreIRValue obj, const QoreProgramLocation* loc = nullptr);

    QoreIRInstruction* createListPush(QoreIRValue list, QoreIRValue val,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createBinaryOp(QoreIROpcode op, QoreIRValue lhs, QoreIRValue rhs,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createTernaryOp(QoreIROpcode op, QoreIRValue first, QoreIRValue second, QoreIRValue third,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createQuaternaryOp(QoreIROpcode op, QoreIRValue first, QoreIRValue second, QoreIRValue third,
        QoreIRValue fourth, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createUnaryOp(QoreIROpcode op, QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    QoreIRPluginInstruction* createPluginOp(QoreIROpcode op, QoreIRPluginOperationRef operation,
        const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc = nullptr);
    QoreIRLocalInstruction* createLoadLocal(LocalVar* local, const QoreProgramLocation* loc = nullptr, bool auto_ref = true);
    QoreIRLocalInstruction* createStoreLocal(LocalVar* local, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr, AssignmentMode mode = AssignmentMode::Normal);
    QoreIRLocalInstruction* createUninstantiateLocal(LocalVar* local, const QoreProgramLocation* loc = nullptr);
    QoreIRLocalInstruction* createInstantiateLocal(LocalVar* local, const QoreProgramLocation* loc = nullptr);
    QoreIRLocalInstruction* createLoadClosure(LocalVar* local, const QoreProgramLocation* loc = nullptr);
    QoreIRLocalInstruction* createStoreClosure(LocalVar* local, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr, AssignmentMode mode = AssignmentMode::Normal);
    QoreIRVarInstruction* createLoadGlobal(Var* var, const QoreProgramLocation* loc = nullptr);
    QoreIRVarInstruction* createStoreGlobal(Var* var, QoreIRValue value, const QoreProgramLocation* loc = nullptr, AssignmentMode mode = AssignmentMode::Normal);
    QoreIRVarInstruction* createLoadThreadLocal(Var* var, const QoreProgramLocation* loc = nullptr);
    QoreIRVarInstruction* createStoreThreadLocal(Var* var, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr, AssignmentMode mode = AssignmentMode::Normal);
    // Hash key access
    QoreIRHashKeyAccessInstruction* createHashKeyAccess(const char* key_name,
        const QoreProgramLocation* loc = nullptr);
    QoreIRHashKeyAccessInstruction* createHashKeyAccessInt(const char* key_name,
        const QoreProgramLocation* loc = nullptr);
    QoreIRHashKeyAccessInstruction* createHashKeyAccessHash(const char* key_name, bool guarded,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInvokeInstruction* createInvokeHashKeyAccess(const char* key_name,
        const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        QoreIRBasicBlock* normal_target, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    // Map hash key specialized opcodes
    QoreIRMapHashKeyInstruction* createMapHashKey(QoreIROpcode op, const char* key1,
        const char* key2 = nullptr, const QoreProgramLocation* loc = nullptr);
    // Self member access
    QoreIRSelfMemberInstruction* createLoadSelfMember(const char* member_name,
        const QoreProgramLocation* loc = nullptr);
    // Static class variable access
    QoreIRStaticVarInstruction* createLoadStaticVar(QoreVarInfo* vi, const char* var_name,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    // Object instantiation: args come from pre-computed IR operands.
    // `expr` is a compile-time-only metadata holder (the original AST node)
    // used by AOT slot serialization to extract class_path/variant_sig.
    QoreIRNewObjectInstruction* createNewObject(const QoreClass* qc,
        const AbstractQoreFunctionVariant* variant,
        const std::vector<QoreIRValue>& operands,
        const QoreValue& expr,
        const QoreTypeInfo* object_type_info = nullptr,
        const QoreProgramLocation* loc = nullptr);
    // Constant loading
    QoreIRLoadConstantInstruction* createLoadConstant(const RuntimeConstantRefNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    // Closure creation
    QoreIRCreateClosureInstruction* createCreateClosure(const QoreClosureParseNode* closure_node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    // Call reference creation
    QoreIRCreateCallRefInstruction* createCreateCallRef(const QoreValue& expr,
        const QoreProgramLocation* loc = nullptr);
    // Method reference creation
    QoreIRCreateMethodRefInstruction* createCreateMethodRef(const QoreValue& expr,
        const QoreProgramLocation* loc = nullptr);
    // Parse reference creation
    QoreIRCreateParseRefInstruction* createCreateParseRef(const ParseReferenceNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    // Typed container construction
    QoreIRNewHashDeclInstruction* createNewHashDecl(const NewHashDeclNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    QoreIRNewComplexHashInstruction* createNewComplexHash(const NewComplexHashNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    QoreIRNewComplexListInstruction* createNewComplexList(const NewComplexListNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    QoreIRNewComplexBufferInstruction* createNewComplexBuffer(const NewComplexBufferNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    // VarRefNewObjectNode construction (non-object types)
    QoreIRVrnConstructInstruction* createVrnConstruct(const VarRefNewObjectNode* vrn,
        const QoreValue& expr, const QoreProgramLocation* loc = nullptr);
    // Hashdecl construction from pre-lowered hash operand
    QoreIRNewHashDeclFromHashInstruction* createNewHashDeclFromHash(const TypedHashDecl* hd,
        bool runtime_check, QoreIRValue hash_val, const QoreProgramLocation* loc = nullptr);
    QoreIRNewHashDeclFromHashInstruction* createNewHashDeclFromHash(const char* hd_path,
        const TypedHashDecl* hd, bool runtime_check, QoreIRValue hash_val,
        const QoreProgramLocation* loc = nullptr);
    // Hash building (for hash map loops)
    QoreIRInstruction* createHashSetKeyValue(QoreIRValue hash, QoreIRValue key, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr);
    //! Creates the reverse iterator of a foldr, whose iterable is its operand (see
    //! QoreIRIteratorCreateInstruction, qore#8076)
    QoreIRIteratorCreateInstruction* createIteratorCreateReverse(QoreIRValue iterable,
        const QoreProgramLocation* loc = nullptr);
    // Implicit argument opcodes
    QoreIRInstruction* createLoadImplicitArg(int offset, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createLoadImplicitArgv(const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createLoadImplicitElement(const QoreProgramLocation* loc = nullptr);
    // Context setup/teardown for functional operators
    QoreIRInstruction* createPushImplicitArg(QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createSetImplicitArgv(QoreIRValue argv_list, const QoreProgramLocation* loc = nullptr);
    //! A SetImplicitArgv with two operands: sets (\a value0, \a value1) as the implicit argument list of a foldl or
    //! foldr expression in one of the thread's spare lists (thread_push_two_implicit_args()); its result, the old
    //! arguments, is borrowed, as that of PushImplicitArg (qore#5809)
    QoreIRInstruction* createSetImplicitArgs(QoreIRValue value0, QoreIRValue value1,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createPopImplicitArg(QoreIRValue old_context, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createPushImplicitElement(QoreIRValue index, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createPopImplicitElement(QoreIRValue old_element, const QoreProgramLocation* loc = nullptr);
    //! the implicit-argument context of a loop (qore#7917): its begin, whose result is its handle, the set and the
    //! clear of each element, and its end (see QoreIROpcode::PushImplicitLoopContext)
    QoreIRInstruction* createPushImplicitLoopContext(const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createSetImplicitLoopElement(QoreIRValue ctx, QoreIRValue element, QoreIRValue index,
            const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createClearImplicitLoopElement(QoreIRValue ctx, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createPopImplicitLoopContext(QoreIRValue ctx, const QoreProgramLocation* loc = nullptr);
    //! Sets $# to \a index, the index of the next element of a foreach statement, which saved the enclosing element in
    //! \a saved (the result of its PushImplicitElement): a PopImplicitElement with the two operands, which leaves the
    //! push open (qore#7379)
    QoreIRInstruction* createSetImplicitElement(QoreIRValue index, QoreIRValue saved,
            const QoreProgramLocation* loc = nullptr);
    QoreIRLValueInstruction* createLoadLValue(const QoreValue& lvalue, const QoreProgramLocation* loc = nullptr);
    QoreIRLValueInstruction* createStoreLValue(const QoreValue& lvalue, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr, AssignmentMode mode = AssignmentMode::Normal);
    QoreIRLValueInstruction* createLValueUnaryOp(QoreIROpcode op, const QoreValue& lvalue,
        const QoreProgramLocation* loc = nullptr);
    QoreIRLValueInstruction* createLValueBinaryOp(QoreIROpcode op, const QoreValue& lvalue, QoreIRValue rhs,
        const QoreProgramLocation* loc = nullptr);
    QoreIRLValueInstruction* createLValueTernaryOp(QoreIROpcode op, const QoreValue& lvalue, QoreIRValue first,
        QoreIRValue second, QoreIRValue third, const QoreProgramLocation* loc = nullptr);
    QoreIRExprInstruction* createExprOp(QoreIROpcode op, const QoreValue& expr,
        const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc = nullptr);
    //! Checks the target of the call @a call before its arguments are evaluated (QoreIROpcode::CheckCallTarget)
    /** An invalid @a target checks the current object, for a call through self (issue #5823): the code then does not
        load self, which a fast entry of a method of the object does not have.
    */
    /** @param check_class the class of the method resolved at parse time, if any (QoreIRExprInstruction::check_class)
        @param check_method the method resolved at parse time, if any
    */
    QoreIRExprInstruction* createCheckCallTarget(const QoreValue& call, QoreIRValue target,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc,
            const QoreClass* check_class = nullptr, const QoreMethod* check_method = nullptr);
    QoreIRBackgroundInstruction* createBackground(QoreIRBackgroundKind kind, const std::string& name,
        const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        const QoreProgramLocation* loc = nullptr);
    QoreIRCallDirectInstruction* createCallDirect(const QoreFunction* qf,
        const AbstractQoreFunctionVariant* variant, QoreProgram* pgm, const QoreValue& expr,
        const std::vector<QoreIRValue>& args, const QoreProgramLocation* loc = nullptr);
    QoreIRCallMethodDirectInstruction* createCallMethodDirect(const QoreMethod* method, const QoreClass* qc,
        const AbstractQoreFunctionVariant* variant, const std::vector<QoreIRValue>& args,
        const QoreValue& expr = QoreValue(), const QoreProgramLocation* loc = nullptr);
    QoreIRInvokeMethodDirectInstruction* createInvokeMethodDirect(const QoreMethod* method, const QoreClass* qc,
        const AbstractQoreFunctionVariant* variant, const std::vector<QoreIRValue>& args,
        QoreIRBasicBlock* normal_target, QoreIRBasicBlock* exception_target,
        const QoreValue& expr = QoreValue(), const QoreProgramLocation* loc = nullptr);
    QoreIRCallStaticDirectInstruction* createCallStaticDirect(const QoreMethod* method,
        const AbstractQoreFunctionVariant* variant, const QoreValue& expr,
        const std::vector<QoreIRValue>& args, const QoreProgramLocation* loc = nullptr);
    QoreIRDotEvalMethodDirectInstruction* createDotEvalMethodDirect(const QoreMethod* method,
        const QoreClass* qc, const AbstractQoreFunctionVariant* variant, const QoreValue& expr,
        bool pseudo, const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc = nullptr);
    QoreIRInvokeDotEvalMethodDirectInstruction* createInvokeDotEvalMethodDirect(const QoreMethod* method,
        const QoreClass* qc, const AbstractQoreFunctionVariant* variant, const QoreValue& expr,
        bool pseudo, const std::vector<QoreIRValue>& operands, QoreIRBasicBlock* normal_target,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc = nullptr);
    QoreIRInvokeInstruction* createInvoke(const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        QoreIRBasicBlock* normal_target, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    //! Marks exact boolean call results as unable to own reference-counted nodes.
    //! @param value SSA result value to annotate
    //! @param variant resolved call variant providing the declared return type
    //! @param method the method of a method call, whose declared return type does not bind an override that the call
    //! can run: the value then has no type (qore#8037)
    //! @param expr the expression of the call; the value has no type either if it can run another variant (see
    //! FunctionCallBase::variantMayChange())
    void setCallResultOwnership(QoreIRValue value, const AbstractQoreFunctionVariant* variant,
        const QoreValue& expr, const QoreMethod* method = nullptr);
    //! Gives the value of a member of self the facts of the member's declared type (qore#7856)
    /** The value is boxed and owned; \c exact_lvalue_type is set if the type is one that an assignment leaves a value
        of the type unchanged with (qore_ir_store_type_is_exact())
        @param value SSA result value of a LoadSelfMember instruction or invoke
        @param member_type the declared type of the member, as the parser resolved it, or nullptr
    */
    void setSelfMemberFacts(QoreIRValue value, const QoreTypeInfo* member_type);
    QoreIRPhiInstruction* createPhi(const std::vector<QoreIRPhiIncoming>& incoming,
        const QoreProgramLocation* loc = nullptr,
        QoreIRPhiValueKind value_kind = QoreIRPhiValueKind::QoreValue);

    QoreIRBranchInstruction* createBranch(QoreIRBasicBlock* target, const QoreProgramLocation* loc = nullptr);
    QoreIRBranchIfInstruction* createBranchIf(QoreIRValue cond, QoreIRBasicBlock* true_target,
        QoreIRBasicBlock* false_target, const QoreProgramLocation* loc = nullptr);

    // Fused local int operations
    QoreIRAddAssignLocalIntInstruction* createAddAssignLocalInt(LocalVar* target, LocalVar* source,
        const QoreProgramLocation* loc = nullptr);
    QoreIRIncrementLocalIntInstruction* createIncrementLocalInt(LocalVar* local, int64_t delta,
        const QoreProgramLocation* loc = nullptr);
    QoreIRBranchIfLtLocalIntInstruction* createBranchIfLtLocalInt(LocalVar* lhs, LocalVar* rhs,
        QoreIRBasicBlock* true_target, QoreIRBasicBlock* false_target,
        const QoreProgramLocation* loc = nullptr);
    QoreIRSwitchIntInstruction* createSwitchInt(QoreIRValue switch_val, QoreIRBasicBlock* default_target,
        const std::vector<QoreIRSwitchCase>& cases, const QoreProgramLocation* loc = nullptr);
    QoreIRSwitchStringInstruction* createSwitchString(QoreIRValue switch_val, QoreIRBasicBlock* default_target,
        const std::vector<QoreIRSwitchStringCase>& cases, const QoreProgramLocation* loc = nullptr);

    QoreIRReturnInstruction* createReturn(QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    QoreIRReturnInstruction* createReturnNothing(const QoreProgramLocation* loc = nullptr);
    QoreIRThrowInstruction* createThrow(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    QoreIRThrowInstruction* createRethrow(QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    //! Emit a thread_exit statement; \a exception_target is the handler of a try statement that it leaves, whose
    //! landing pad runs the handlers of the scopes left (qore#5912)
    QoreIRInstruction* createThreadExit(const QoreProgramLocation* loc = nullptr,
        QoreIRBasicBlock* exception_target = nullptr);
    QoreIRLandingPadInstruction* createLandingPad(size_t scope_depth, uint32_t try_scope_id = 0,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createCatchException(const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createCatchCleanup(const QoreProgramLocation* loc = nullptr);
    //! Create an independently owned reference to value.
    /** @param value the IR value to retain
        @param loc optional source location for diagnostics
        @return the RefSelf instruction; its result owns an independent reference
     */
    QoreIRInstruction* createRefSelf(QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    //! Release an independently owned reference.
    /** @param value the owned IR value to release
        @param loc optional source location for diagnostics
        @return the Decref instruction
     */
    QoreIRInstruction* createDecref(QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    //! Emit DiscardTemps to drain cleanup back to the nearest PushTempMark.
    //! In LLVM mode, drains generated cleanup slots created since the nearest
    //! mark; in the IR interpreter, drains the runtime cleanup vector so
    //! statement-scoped temps destruct at statement end (matching AST-mode
    //! ValueEvalRefHolder destructor timing).  Must be paired with a prior
    //! PushTempMark.
    QoreIRInstruction* createDiscardTemps(const QoreProgramLocation* loc = nullptr);
    //! Emit PushTempMark to start a statement-scoped cleanup region.  Pairs
    //! with a later DiscardTemps that drains back to this mark.
    QoreIRInstruction* createPushTempMark(const QoreProgramLocation* loc = nullptr);
    //! Emit the PushTempMark of a temp scope nested in the innermost open one, fused with that scope's mark if it is
    //! the last instruction of the current block
    /** When the current block ends with the PushTempMark of the innermost open scope, which the instructions
        appended next would record, nothing comes between the two marks: that mark becomes a PushTempMarkPair that
        opens the new scope too, and the IR interpreter dispatches one instruction for both (qore#6444).  Otherwise
        a PushTempMark is emitted, as by createPushTempMark().  The scope is closed as one opened by
        createPushTempMark() is.

        @param loc optional source location for diagnostics (of a new PushTempMark only)
        @return the PushTempMarkPair or the PushTempMark that opens the scope
    */
    QoreIRInstruction* createNestedPushTempMark(const QoreProgramLocation* loc = nullptr);
    //! Emit DiscardTempsKeep to close the innermost temp scope while keeping one value.
    /** Every temp registered since the matching PushTempMark is released, except \a value, whose result is an
        independent reference owned by the enclosing temp scope.  Lvalue mutations use this to release the
        temps of an operand before copy-on-write is evaluated, and foreach and switch statements to release the
        temps of their expression before their body runs; see design/lvalue-loads-in-ir.md.

        @param value the value to keep
        @param loc optional source location for diagnostics
        @return the DiscardTempsKeep instruction; its result owns a reference to \a value
     */
    QoreIRInstruction* createDiscardTempsKeep(QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    //! Emit UnwindTemps for the open temp scopes from \a from_depth down to \a to_depth, innermost first.
    /** A `break` or `continue` leaves these scopes on its own path only: their temps are released, but the scopes
        stay open for the code lowered after the jump, which still closes them with DiscardTemps.  Every scope
        above \a from_depth must have been released by an earlier call for the same jump.  See
        design/ir-loop-jump-temp-scope.md.

        @param from_depth the number of open scopes before the call; the innermost one released is the scope at
        depth \a from_depth - 1
        @param to_depth the number of open scopes that stay open on the jump's path
        @param loc optional source location for diagnostics
        @param exception_target the handler of an exception that a destructor of a temp raises, or nullptr if it leaves
        the function
     */
    void createUnwindTemps(size_t from_depth, size_t to_depth, const QoreProgramLocation* loc = nullptr,
            QoreIRBasicBlock* exception_target = nullptr);
    //! Return the number of temp scopes open at the current lowering position.
    size_t getTempScopeDepth() const;
    //! Set the statement temp scope that caught invoke exceptions must unwind.
    void setExceptionTempScopeId(uint32_t id);
    //! Return the statement temp scope currently assigned to invoke instructions.
    uint32_t getExceptionTempScopeId() const;
    //! Return a new temp scope id that no PushTempMark opens
    /** An instruction that records it releases no temporaries when it raises an exception and branches to a handler
        in the frame (the interpreter's and native code's drain finds no mark), and the call arguments that code in
        the scope creates are still the call's own (they are defined in the call's temp scope); see
        QoreIRLowering::lowerWithImplicitContext()
    */
    uint32_t allocateUnmarkedTempScopeId();
    //! Drop the current temp scope after lowering emits a terminating instruction.
    void abandonTempScope();

    //! The temp scopes open at a lowering position (see saveTempScopeState())
    struct TempScopeState {
        std::vector<uint32_t> temp_scope_id_stack;
        uint32_t exception_temp_scope_id = 0;
        std::vector<uint32_t> exception_temp_scope_id_stack;
    };
    //! Returns the temp scopes open at the current lowering position
    /** For code lowered out of the order of the code around it, as the paths of a debugger's flow requests at a step
        event (QoreIRLowering::lowerDebugFlowPath()), whose jumps end the scopes that the code after them still has
    */
    TempScopeState saveTempScopeState() const {
        return {temp_scope_id_stack, exception_temp_scope_id, exception_temp_scope_id_stack};
    }
    //! Closes the temp scopes above \a depth at the current lowering position, as their DiscardTemps would, for code
    //! lowered with fewer temp scopes open than the code around it; restored with restoreTempScopeState()
    void truncateTempScopes(size_t depth) {
        if (depth < temp_scope_id_stack.size()) {
            if (depth < exception_temp_scope_id_stack.size()) {
                exception_temp_scope_id = exception_temp_scope_id_stack[depth];
                exception_temp_scope_id_stack.resize(depth);
            }
            temp_scope_id_stack.resize(depth);
        }
    }
    //! Restores the temp scopes open at a lowering position saved with saveTempScopeState()
    void restoreTempScopeState(TempScopeState state) {
        temp_scope_id_stack = std::move(state.temp_scope_id_stack);
        exception_temp_scope_id = state.exception_temp_scope_id;
        exception_temp_scope_id_stack = std::move(state.exception_temp_scope_id_stack);
    }
    //! Emit a debug-only StatementBlock entry marker.  It is a no-op outside
    //! the IR interpreter's DebugProgram hook path.
    //! Creates the instruction of the step event of the start of a block
    /** @param loc the location of the block
        @param block the block, if known; the event is for this block, otherwise for the block found from the location
    */
    QoreIRInstruction* createDebugBlock(const QoreProgramLocation* loc = nullptr,
            const AbstractStatement* block = nullptr);
    //! Emit the debugger's step event for a statement (QoreIROpcode::DebugStatement)
    QoreIRInstruction* createDebugStatement(const AbstractStatement* statement);
    //! Emit the end of a statement at the given depth for the debugger (QORE_IR_DEBUG_NEST_END), where a frame
    //! continues when a debugger dismisses an exception of the statement
    QoreIRInstruction* createDebugStatementEnd(uint16_t depth, const QoreProgramLocation* loc);
    //! Emit the start of the exception path of a block whose statements are at the given depth (QORE_IR_DEBUG_NEST_UNWIND)
    QoreIRInstruction* createDebugBlockUnwind(uint16_t depth, const QoreProgramLocation* loc);
    //! Emit a pending-exception check after cleanup code that can run destructors.
    QoreIRInstruction* createCheckException(const QoreProgramLocation* loc = nullptr);
    //! creates a check of a release in a functional loop's body (a pending CheckException, see QoreIRReleaseCheck)
    //! with the given handler (qore#6072)
    QoreIRInstruction* createCheckReleaseException(QoreIRBasicBlock* handler, const QoreProgramLocation* loc = nullptr);
    //! Emit the check of the value of a return statement against the declared return type (CheckReturnValue)
    /** @param value the value returned
        @param return_type the declared return type
        @param exception_target the handler of the error in this frame, if any
        @param loc the location of the return statement
    */
    //! Releases the iterator of a foreach statement on a path that leaves the loop (QoreIROpcode::IteratorRelease)
    QoreIRInstruction* createIteratorRelease(QoreIRValue iterator, const QoreProgramLocation* loc = nullptr);
    //! Releases a temporary that the function owns on the path of a return (QoreIROpcode::ReleaseOwnedTemp)
    QoreIRInstruction* createReleaseOwnedTemp(QoreIRValue value, const QoreProgramLocation* loc = nullptr);

    //! The object-typed ReleaseOwnedTemp of a replaced pending return in debug IR (#7022).
    void createReleaseReplacedReturn(QoreIRValue value, const QoreProgramLocation* loc);

    //! Hands the value of a return statement in a handler run out of line to its function (QoreIROpcode::HandlerReturn,
    //! #6074); an invalid \a value is a return without a value
    QoreIRInstruction* createHandlerReturn(QoreIRValue value, const QoreProgramLocation* loc = nullptr);

    //! Gives a return the value that handlers run out of line past the inline cap handed over, if any, or a reference
    //! of its own to \a value (QoreIROpcode::TakeHandedOverReturn, #6137); an invalid \a value is a return without a
    //! value
    QoreIRInstruction* createTakeHandedOverReturn(QoreIRValue value, const QoreProgramLocation* loc = nullptr);
    //! Releases the value that handlers run out of line past the inline cap handed over, if any
    //! (QoreIROpcode::ReleaseHandedOverReturn, #6137)
    //! With a valid \a result, the form that only clears the result of a ScopeExit past the cap (#6552)
    QoreIRInstruction* createReleaseHandedOverReturn(const QoreProgramLocation* loc = nullptr,
        QoreIRValue result = QoreIRValue());
    //! Releases what the handler run has handed over, on the path of a debugger's request that abandons the return
    //! (QoreIROpcode::HandlerAbandonReturn, qore#7625): with \a rc (RC_BREAK or RC_CONTINUE) only if the run of the
    //! handler takes the request, with 0 at once
    QoreIRInstruction* createHandlerAbandonReturn(int rc, const QoreProgramLocation* loc = nullptr);

    //! Sets the parse options that the code runs with from here on (QoreIROpcode::SetCodeParseOptions)
    /** @param function true for the code of a function, method or closure, false for top-level code
    */
    QoreIRInstruction* createSetCodeParseOptions(const QoreParseOptions& po, bool function,
        const QoreProgramLocation* loc = nullptr);

    //! Releases \a input, the input of a fused pipeline's map stage, once the stage has given \a kept, unless it is
    //! \a kept itself at run time (a value that an optimization or the expression made the input): a ReleaseOwnedTemp
    //! with \a kept as a second operand
    QoreIRInstruction* createReleaseStageInput(QoreIRValue input, QoreIRValue kept,
            const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createCheckReturnValue(QoreIRValue value, const QoreTypeInfo* return_type,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc);

    //! Emit a call to an AOT-emitted helper function by LLVM symbol name.
    //! Only appears in AOT-compiled IR produced by the init-expression
    //! outlining pass; the JIT interpreter treats this as a hard error
    //! (outlined IR is never re-executed through the interpreter).
    QoreIRCallAOTHelperInstruction* createCallAOTHelper(
            const std::string& helper_name,
            const QoreProgramLocation* loc = nullptr);
    QoreIRGuardInstruction* createGuardInt(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    QoreIRGuardInstruction* createGuardFloat(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    QoreIRGuardInstruction* createGuardType(QoreIRValue value, const QoreTypeInfo* type,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc = nullptr);
    QoreIRGuardInstruction* createGuardNotNothing(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc = nullptr);
    QoreIRIteratorCreateInstruction* createIteratorCreate(QoreIRValue iterable,
        FunctionalOperator* iterator_func = nullptr, const QoreProgramLocation* loc = nullptr);
    QoreIRIteratorCreateInstruction* createIteratorCreateIterate(QoreIRValue iterable,
        const QoreProgramLocation* loc = nullptr);
    //! Creates the iterator of a foreach statement over keys, a slice or a list of indices, or of map or select; see
    //! QoreIROpcode::IteratorCreateSource
    /** @param operand the evaluated operand: the operand of keys, or the sequence
        @param kind the operator or the kind of source
        @param flags the QoreIRListSelectorFlag flags: of a list of indices (StringIndexChar, NegativeOffsets), and
        Elements for the source of a streaming operator
        @param first the start of a slice, or the list of indices; invalid for keys
        @param second the end of a slice; invalid otherwise
    */
    QoreIRIteratorCreateInstruction* createIteratorCreateSource(QoreIRValue operand, QoreIRIteratorSourceKind kind,
        int64_t flags, QoreIRValue first, QoreIRValue second, const QoreProgramLocation* loc = nullptr);
    //! Creates the iterator of a list of selectors with ranges; see QoreIROpcode::IteratorCreateSelectors
    /** @param seq the sequence
        @param flags the QoreIRListSelectorFlag flags (StringIndexChar, NegativeOffsets, Segment, Elements)
    */
    QoreIRIteratorCreateInstruction* createIteratorCreateSelectors(QoreIRValue seq, int64_t flags, int64_t count,
        const QoreProgramLocation* loc = nullptr);
    //! Returns the selector that the iterator of a list of selectors needs next; see
    //! QoreIROpcode::SelectorIteratorPending
    QoreIRInstruction* createSelectorIteratorPending(QoreIRValue iterator, const QoreProgramLocation* loc = nullptr);
    //! Gives the next value of the iterator of a list of selectors, or branches to \a none_target; see
    //! QoreIROpcode::IteratorNextSelectors
    QoreIRIteratorNextInstruction* createIteratorNextSelectors(QoreIRValue iterator, QoreIRBasicBlock* none_target,
        QoreIRBasicBlock* continue_target, const QoreProgramLocation* loc = nullptr);
    //! Gives the iterator of a list of selectors the value of its next selector; see
    //! QoreIROpcode::SelectorIteratorFeed
    /** @param iterator the iterator handle
        @param flags the QoreIRListSelectorFlag flags (Range)
        @param selector the index or the start and the end of a range
    */
    QoreIRInstruction* createSelectorIteratorFeed(QoreIRValue iterator, int64_t flags,
        const std::vector<QoreIRValue>& selector, const QoreProgramLocation* loc = nullptr);
    //! Sets the exceptions raised aside; see QoreIROpcode::ExceptionSuspend
    QoreIRInstruction* createExceptionSuspend(const QoreProgramLocation* loc = nullptr);
    //! Raises again the exceptions set aside by ExceptionSuspend; see QoreIROpcode::ExceptionResume
    QoreIRInstruction* createExceptionResume(QoreIRValue handle, const QoreProgramLocation* loc = nullptr);
    QoreIRIteratorNextInstruction* createIteratorNext(QoreIRValue iterator, QoreIRBasicBlock* done_target,
        QoreIRBasicBlock* continue_target, const QoreProgramLocation* loc = nullptr);
    QoreIRIteratorNextInstruction* createTypedForeachNext(QoreIRValue list, QoreIRValue index,
        QoreIRValue limit, const QoreTypeInfo* element_type, QoreIRBasicBlock* done_target,
        QoreIRBasicBlock* continue_target,
        const QoreProgramLocation* loc = nullptr);
    QoreIRRefForeachInitInstruction* createRefForeachInit(const QoreValue& parse_ref_expr,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createRefForeachSize(QoreIRValue state, const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createRefForeachGetEntry(QoreIRValue state, QoreIRValue index,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createRefForeachRecord(QoreIRValue state, QoreIRValue value,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createRefForeachFinalize(QoreIRValue state, QoreIRValue fill_remaining,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createRefForeachCleanup(QoreIRValue state, const QoreProgramLocation* loc = nullptr);
    QoreIROnBlockExitInstruction* createOnBlockExit(const OnBlockExitStatement* stmt, uint32_t owner_scope_id,
        const QoreProgramLocation* loc = nullptr);
    QoreIRScopeEnterInstruction* createScopeEnter(uint32_t scope_id, const QoreProgramLocation* loc = nullptr);
    QoreIRScopeExitInstruction* createScopeExit(uint32_t scope_id, bool is_error = false,
        const QoreProgramLocation* loc = nullptr, bool inline_lowered = false);
    //! Create a ScopeExit instruction that keeps the scope open and drops all but its first @p keep_handlers handlers
    /** See QoreIRScopeExitInstruction::trim
    */
    QoreIRScopeExitInstruction* createScopeTrim(uint32_t scope_id, uint32_t keep_handlers,
        const QoreProgramLocation* loc = nullptr);
    //! Create a ContextInit instruction — initializes a Context frame on the
    //! thread-local context stack and returns an opaque handle (0 on failure).
    QoreIRContextInstruction* createContext(const std::string& name, const QoreValue& exp,
        const QoreValue& where_exp, const QoreValue& sort_exp, int sort_type,
        const QoreProgramLocation* loc = nullptr);
    //! Query iteration count from a Context state handle.  Returns int64.
    QoreIRInstruction* createContextMaxPos(QoreIRValue state, const QoreProgramLocation* loc = nullptr);
    //! Set current row index on a Context state handle (before body execution).
    QoreIRInstruction* createContextSetPos(QoreIRValue state, QoreIRValue index,
        const QoreProgramLocation* loc = nullptr);
    //! Pop + free a Context frame.  Must be emitted on every exit path.
    QoreIRInstruction* createContextDestroy(QoreIRValue state, const QoreProgramLocation* loc = nullptr);
    QoreIRBackquoteInstruction* createBackquote(const char* command,
        const QoreProgramLocation* loc = nullptr);
    QoreIRContextRefInstruction* createContextRef(const char* key, int32_t stack_offset,
        const QoreProgramLocation* loc = nullptr);
    QoreIRInstruction* createContextRow(const QoreProgramLocation* loc = nullptr);
    QoreIRFindInstruction* createFind(const QoreValue& exp, const QoreValue& find_exp,
        const QoreValue& where, int32_t mode = 0, const QoreProgramLocation* loc = nullptr);
    QoreIRSummarizeInstruction* createSummarize(const SummarizeStatement* stmt,
        const QoreProgramLocation* loc = nullptr);
    QoreIRSwitchRegexMatchInstruction* createSwitchRegexMatch(const CaseNodeRegex* regex_case,
        QoreIRValue switch_val, const QoreProgramLocation* loc = nullptr);
    QoreIRSwitchCaseMatchInstruction* createSwitchCaseMatch(const CaseNode* case_node,
        QoreIRValue switch_val, const QoreProgramLocation* loc = nullptr);

private:
    QoreIRFunction* func = nullptr;
    QoreIRBasicBlock* block = nullptr;

    // Pairs PushTempMark/DiscardTemps with matching temp_scope_id values.  The
    // lowering emits these markers in correctly-nested call order, so a simple
    // stack here captures the true nesting even when the resulting basic-block
    // layout is reordered (e.g. by short-circuit operators).  See
    // QoreIRInstruction::temp_scope_id.
    uint32_t next_temp_scope_id = 1;
    std::vector<uint32_t> temp_scope_id_stack;
    //! the record of the body of a functional loop that is being lowered, if any (see setRegionRecord())
    QoreIRRegionRecord* region_record = nullptr;
    //! the location of the statement whose code is being lowered (see setStatementLocation())
    const QoreProgramLocation* stmt_loc = nullptr;

    //! records an instruction appended in the body of a functional loop (see QoreIRRegionRecord)
    void recordRegionInstruction(QoreIRInstruction* inst);
    uint32_t exception_temp_scope_id = 0;
    std::vector<uint32_t> exception_temp_scope_id_stack;
};


//! Sets the location of the statement whose code the IR builder appends while it is in scope (see
//! QoreIRBuilder::setStatementLocation())
class QoreIRStatementLocationHelper {
public:
    QoreIRStatementLocationHelper(QoreIRBuilder& builder, const QoreProgramLocation* loc) : builder(builder),
            old_loc(builder.setStatementLocation(loc)) {
    }

    ~QoreIRStatementLocationHelper() {
        builder.setStatementLocation(old_loc);
    }

    QoreIRStatementLocationHelper(const QoreIRStatementLocationHelper&) = delete;
    QoreIRStatementLocationHelper& operator=(const QoreIRStatementLocationHelper&) = delete;

private:
    QoreIRBuilder& builder;
    const QoreProgramLocation* old_loc;
};

#endif
