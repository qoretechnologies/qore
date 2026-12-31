/* -*- indent-tabs-mode: nil -*- */
/*
    QoreIRBuilder.cpp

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

#include "qore/intern/QoreJITIncludes.h"
#include <qore/intern/QoreIRBuilder.h>
#include <qore/intern/AbstractStatement.h>
#include <qore/intern/FunctionCallNode.h>
#include <qore/intern/QoreDotEvalOperatorNode.h>
#include <qore/intern/QoreAOTBinary.h>
#include <qore/intern/QoreTypeInfo.h>
#include <qore/intern/ScopedObjectCallNode.h>
#include <qore/intern/VarRefNode.h>
#include <qore/intern/QoreIRAnalysis.h>
#include <qore/intern/qore_thread_intern.h>

static void qore_ir_set_native_value_facts(QoreIRFunction* func, QoreIRValue value,
        QoreIRValueRepresentation representation, const QoreTypeInfo* type_info) {
    QoreIRValueFacts facts;
    facts.type_info = type_info;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = representation;
    facts.never_nothing = true;
    facts.ownership = representation == QoreIRValueRepresentation::NativeBool
        ? QoreIRValueOwnership::ReferenceFree
        : QoreIRValueOwnership::Unknown;
    func->setValueFacts(value, facts);
}

static void qore_ir_set_int_range(QoreIRValueFacts& facts, __int128 min,
        __int128 max) {
    if (min < std::numeric_limits<int64_t>::min()
            || max > std::numeric_limits<int64_t>::max() || min > max) {
        return;
    }
    facts.int_range_known = true;
    facts.int_range_min = static_cast<int64_t>(min);
    facts.int_range_max = static_cast<int64_t>(max);
    if (facts.hasInlineIntRange()) {
        facts.ownership = QoreIRValueOwnership::ReferenceFree;
    }
}

static void qore_ir_refine_binary_int_range(QoreIRFunction* func,
    QoreIRValue result, QoreIROpcode opcode, QoreIRValue lhs,
        QoreIRValue rhs) {
    const QoreIRValueFacts* result_facts = func->getValueFacts(result);
    const QoreIRValueFacts* left = func->getValueFacts(lhs);
    const QoreIRValueFacts* right = func->getValueFacts(rhs);
    if (!result_facts || !left || !right) {
        return;
    }

    QoreIRValueFacts facts = *result_facts;
    bool both_known = left->int_range_known && right->int_range_known;
    switch (opcode) {
        case QoreIROpcode::AddInt:
            if (!both_known) {
                return;
            }
            qore_ir_set_int_range(facts,
                static_cast<__int128>(left->int_range_min)
                    + right->int_range_min,
                static_cast<__int128>(left->int_range_max)
                    + right->int_range_max);
            break;
        case QoreIROpcode::SubInt:
            if (!both_known) {
                return;
            }
            qore_ir_set_int_range(facts,
                static_cast<__int128>(left->int_range_min)
                    - right->int_range_max,
                static_cast<__int128>(left->int_range_max)
                    - right->int_range_min);
            break;
        case QoreIROpcode::MulInt: {
            if (!both_known) {
                return;
            }
            __int128 products[] = {
                static_cast<__int128>(left->int_range_min)
                    * right->int_range_min,
                static_cast<__int128>(left->int_range_min)
                    * right->int_range_max,
                static_cast<__int128>(left->int_range_max)
                    * right->int_range_min,
                static_cast<__int128>(left->int_range_max)
                    * right->int_range_max,
            };
            auto bounds = std::minmax_element(std::begin(products),
                    std::end(products));
            qore_ir_set_int_range(facts, *bounds.first, *bounds.second);
            break;
        }
        case QoreIROpcode::AndInt:
            if (both_known && left->int_range_min >= 0
                    && right->int_range_min >= 0) {
                qore_ir_set_int_range(facts, 0,
                    std::min(left->int_range_max, right->int_range_max));
            } else if (left->int_range_known
                    && left->int_range_min == left->int_range_max
                    && left->int_range_min >= 0) {
                qore_ir_set_int_range(facts, 0, left->int_range_max);
            } else if (right->int_range_known
                    && right->int_range_min == right->int_range_max
                    && right->int_range_min >= 0) {
                qore_ir_set_int_range(facts, 0, right->int_range_max);
            }
            break;
        case QoreIROpcode::OrInt:
        case QoreIROpcode::XorInt:
            if (both_known && left->int_range_min >= 0
                    && right->int_range_min >= 0
                    && left->int_range_max <= QoreValue::InlineIntMax
                    && right->int_range_max <= QoreValue::InlineIntMax) {
                qore_ir_set_int_range(facts, 0, QoreValue::InlineIntMax);
            }
            break;
        case QoreIROpcode::CmpInt:
            qore_ir_set_int_range(facts, -1, 1);
            break;
        case QoreIROpcode::ModInt:
            if (right->int_range_known
                    && right->int_range_min == right->int_range_max
                    && right->int_range_min
                    && right->int_range_min
                        != std::numeric_limits<int64_t>::min()) {
                int64_t divisor = std::abs(right->int_range_min);
                qore_ir_set_int_range(facts,
                    -static_cast<__int128>(divisor) + 1,
                    static_cast<__int128>(divisor) - 1);
            }
            break;
        default:
            return;
    }
    func->setValueFacts(result, facts);
}

bool qore_ir_method_call_may_run_override(const QoreMethod* method, const AbstractQoreFunctionVariant* variant) {
    if (method && (method->isStatic() || method->getClass()->isFinal())) {
        return false;
    }
    const MethodVariantBase* mvb = variant ? variant->getMethodVariantBase() : nullptr;
    if (!mvb) {
        return true;
    }
    if (mvb->isNonOverridable()) {
        return false;
    }
    const QoreClass* qc = mvb->getClass();
    return !qc || !qc->isFinal();
}

void QoreIRBuilder::setCallResultOwnership(QoreIRValue value, const AbstractQoreFunctionVariant* variant,
        const QoreValue& expr, const QoreMethod* method) {
    // the declared return type of a method does not bind an override, which can return any value (qore#8037)
    const QoreTypeInfo* type_info = variant && !qore_call_variant_may_change(expr)
            && !(method && qore_ir_method_call_may_run_override(method, variant))
        ? variant->getReturnTypeInfo() : nullptr;
    const QoreTypeInfo* value_type = type_info ? qore_get_value_type(type_info) : nullptr;
    QoreIRValueFacts facts;
    facts.type_info = type_info;
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.ownership = QoreTypeInfo::isType(value_type, NT_BOOLEAN)
        ? QoreIRValueOwnership::ReferenceFree
        : QoreIRValueOwnership::Owned;
    func->setValueFacts(value, facts);
}

bool qore_ir_store_type_is_exact(const QoreTypeInfo* ti) {
    // a type that NOTHING passes unchanged, as a member can have no value whatever its type
    if (!QoreTypeInfo::hasType(ti) || !QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING)
            || QoreTypeInfo::mayRequireFilter(ti, QoreValue()) || QoreTypeInfo::isReference(ti)
            || QoreTypeInfo::isSoftListType(ti) || qore_type_contains_type_parameter(ti)) {
        return false;
    }
    const QoreTypeInfo* value_type = qore_get_value_type(ti);
    if (value_type == objectTypeInfo) {
        return true;
    }
    // a class type is not one: an assignment checks the access of the class of the object from the class context
    // of the assignment (private inheritance), which can differ from that of the member's assignment
    return QoreTypeInfo::getUniqueReturnHashDecl(value_type)
        || QoreTypeInfo::getUniqueReturnComplexHash(value_type)
        || QoreTypeInfo::getUniqueReturnComplexList(value_type);
}

void QoreIRBuilder::setSelfMemberFacts(QoreIRValue value, const QoreTypeInfo* member_type) {
    if (!value.isValid() || QORE_ENV_IS_SET("QORE_DISABLE_IR_EXACT_SELF_MEMBER_STORE")
            || !qore_ir_store_type_is_exact(member_type)) {
        return;
    }
    QoreIRValueFacts facts;
    if (const QoreIRValueFacts* old = func->getValueFacts(value)) {
        facts = *old;
    }
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.exact_lvalue_type = member_type;
    func->setValueFacts(value, facts);
}

static void qore_ir_set_opcode_value_facts(QoreIRFunction* func, QoreIRValue value, QoreIROpcode opcode) {
    switch (opcode) {
        case QoreIROpcode::AddInt:
        case QoreIROpcode::SubInt:
        case QoreIROpcode::MulInt:
        case QoreIROpcode::DivInt:
        case QoreIROpcode::ModInt:
        case QoreIROpcode::ShlInt:
        case QoreIROpcode::ShrInt:
        case QoreIROpcode::AndInt:
        case QoreIROpcode::OrInt:
        case QoreIROpcode::XorInt:
        case QoreIROpcode::CmpInt:
        case QoreIROpcode::CmpFloat:
        case QoreIROpcode::UnaryMinusInt:
        case QoreIROpcode::ToInt:
        case QoreIROpcode::ToIntChecked:
            qore_ir_set_native_value_facts(func, value, QoreIRValueRepresentation::NativeInt, bigIntTypeInfo);
            break;
        case QoreIROpcode::AddFloat:
        case QoreIROpcode::SubFloat:
        case QoreIROpcode::MulFloat:
        case QoreIROpcode::DivFloat:
        case QoreIROpcode::UnaryMinusFloat:
        case QoreIROpcode::ToFloat:
        case QoreIROpcode::ToFloatChecked:
            qore_ir_set_native_value_facts(func, value, QoreIRValueRepresentation::NativeFloat, floatTypeInfo);
            break;
        case QoreIROpcode::EqInt:
        case QoreIROpcode::EqFloat:
        case QoreIROpcode::NeInt:
        case QoreIROpcode::NeFloat:
        case QoreIROpcode::LtInt:
        case QoreIROpcode::LtFloat:
        case QoreIROpcode::LeInt:
        case QoreIROpcode::LeFloat:
        case QoreIROpcode::GtInt:
        case QoreIROpcode::GtFloat:
        case QoreIROpcode::GeInt:
        case QoreIROpcode::GeFloat:
        case QoreIROpcode::ToBool:
            qore_ir_set_native_value_facts(func, value, QoreIRValueRepresentation::NativeBool, boolTypeInfo);
            break;
        case QoreIROpcode::ToString:
        case QoreIROpcode::ToStringChecked:
            if (!QORE_ENV_IS_SET("QORE_DISABLE_IR_ASSIGNED_STRING_CONVERSION_FACTS")) {
                QoreIRValueFacts facts;
                facts.type_info = stringTypeInfo;
                facts.assigned_state = QoreIRAssignedState::Assigned;
                facts.representation = QoreIRValueRepresentation::Boxed;
                facts.ownership = QoreIRValueOwnership::Owned;
                facts.never_nothing = true;
                func->setValueFacts(value, facts);
            }
            break;
        default:
            break;
    }
}

static std::string qore_ir_new_object_class_path(const QoreClass* qc) {
    if (!qc) {
        return std::string();
    }
    std::string rv = qc->getNamespacePath();
    if (rv.size() >= 2 && rv[0] == ':' && rv[1] == ':') {
        rv.erase(0, 2);
    }
    return rv;
}

static std::string qore_ir_new_object_variant_signature(const AbstractQoreFunctionVariant* variant) {
    if (!variant || !variant->getSignature()) {
        return std::string();
    }
    std::string rv("(");
    const type_vec_t& types = variant->getSignature()->getTypeList();
    for (size_t i = 0; i < types.size(); ++i) {
        if (i > 0) {
            rv.append(",");
        }
        rv.append(qore_get_aot_serializable_type_path(types[i]));
    }
    rv.append(")");
    return rv;
}

static void qore_ir_populate_new_object_target(QoreIRNewObjectInstruction* inst) {
    if (inst->class_path.empty()) {
        inst->class_path = qore_ir_new_object_class_path(inst->qc);
    }
    if (inst->variant_sig.empty()) {
        inst->variant_sig = qore_ir_new_object_variant_signature(inst->variant);
    }
    if (!inst->expr.hasNode()) {
        return;
    }

    const AbstractQoreNode* node = inst->expr.getInternalNode();
    const QoreClass* qc = nullptr;
    const AbstractQoreFunctionVariant* variant = nullptr;
    const QoreTypeInfo* object_type_info = nullptr;
    std::string dynamic_class_path;

    if (auto* no = dynamic_cast<const NewObjectCallNode*>(node)) {
        qc = no->getClass();
        variant = no->getVariant();
        object_type_info = no->getObjectTypeInfo();
    } else if (auto* scoped = dynamic_cast<const ScopedObjectCallNode*>(node)) {
        qc = scoped->oc;
        variant = scoped->getVariant();
        object_type_info = scoped->getObjectTypeInfo();
        if (!qc && scoped->isDynamicObjectConstruct()) {
            dynamic_class_path = scoped->getDynamicClassName();
        }
    } else if (auto* vrn = dynamic_cast<const VarRefNewObjectNode*>(node)) {
        qc = QoreTypeInfo::getUniqueReturnClass(vrn->getTypeInfo());
        variant = vrn->getVariant();
        object_type_info = vrn->getTypeInfo();
        if (!qc && vrn->isDynamicObjectConstruct()) {
            dynamic_class_path = vrn->getDynamicClassName();
        }
    }

    if (!inst->qc && qc) {
        inst->qc = qc;
    }
    if (!inst->variant && variant) {
        inst->variant = variant;
    }
    if (!inst->object_type_info && object_type_info) {
        inst->object_type_info = object_type_info;
    }
    if (inst->class_path.empty()) {
        inst->class_path = qc ? qore_ir_new_object_class_path(qc) : dynamic_class_path;
    }
    if (inst->variant_sig.empty()) {
        inst->variant_sig = qore_ir_new_object_variant_signature(variant);
    }
    // a build-group class deferred at parse time is resolved by name, and checked, each time the object is made
    if (!inst->qc && !dynamic_class_path.empty() && inst->class_path == dynamic_class_path) {
        inst->dynamic_class = true;
    }
}

QoreIRSwitchRegexMatchInstruction::~QoreIRSwitchRegexMatchInstruction() {
    if (owns_regex_case) {
        delete const_cast<CaseNodeRegex*>(regex_case);
    }
}

QoreIRSwitchCaseMatchInstruction::~QoreIRSwitchCaseMatchInstruction() {
    if (owns_case_node) {
        delete case_node;
    }
}

QoreIRBuilder::QoreIRBuilder(QoreIRFunction* n_func) : func(n_func) {
}

void QoreIRBuilder::countInstruction() {
    QorePendingRequestHold::addInstruction();
}

void QoreIRBuilder::setFunction(QoreIRFunction* n_func) {
    func = n_func;
    block = nullptr;
    // Defensive: marks are balanced within a function, but drop any residue
    // (e.g. from a function whose lowering aborted on error) so scope ids never
    // leak across functions.  Ids stay globally monotonic and are not reset.
    temp_scope_id_stack.clear();
    exception_temp_scope_id = 0;
    exception_temp_scope_id_stack.clear();
    stmt_loc = nullptr;
}

void QoreIRBuilder::setBlock(QoreIRBasicBlock* n_block) {
    block = n_block;
}

QoreIRFunction* QoreIRBuilder::getFunction() const {
    return func;
}

QoreIRBasicBlock* QoreIRBuilder::getBlock() const {
    return block;
}

QoreIRBasicBlock* QoreIRBuilder::createBlock(const std::string& name) {
    if (!func) {
        return nullptr;
    }
    return func->createBlock(name);
}

QoreIRConstInstruction* QoreIRBuilder::createConstInt(int64_t value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstInt;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Int;
    inst->constant.int_value = value;
    qore_ir_set_native_value_facts(func, inst->result, QoreIRValueRepresentation::NativeInt, bigIntTypeInfo);
    QoreIRValueFacts facts = *func->getValueFacts(inst->result);
    qore_ir_set_int_range(facts, value, value);
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstFloat(double value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstFloat;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Float;
    inst->constant.float_value = value;
    qore_ir_set_native_value_facts(func, inst->result, QoreIRValueRepresentation::NativeFloat, floatTypeInfo);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstBool(bool value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstBool;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Bool;
    inst->constant.bool_value = value;
    qore_ir_set_native_value_facts(func, inst->result, QoreIRValueRepresentation::NativeBool, boolTypeInfo);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstChar(unsigned value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstChar;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Char;
    inst->constant.char_value = value;
    QoreIRValueFacts facts;
    facts.type_info = charTypeInfo;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.never_nothing = true;
    facts.ownership = QoreIRValueOwnership::ReferenceFree;
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstNothing(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstNothing;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Nothing;
    QoreIRValueFacts facts;
    facts.type_info = nothingTypeInfo;
    facts.assigned_state = QoreIRAssignedState::Unassigned;
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.ownership = QoreIRValueOwnership::ReferenceFree;
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstNull(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstNull;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Null;
    QoreIRValueFacts facts;
    facts.type_info = nullTypeInfo;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.never_nothing = true;
    facts.ownership = QoreIRValueOwnership::ReferenceFree;
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstString(const std::string& value,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstString;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::String;
    inst->constant.setStringValue(value);
    QoreIRValueFacts facts;
    facts.type_info = stringTypeInfo;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.never_nothing = true;
    facts.ownership = QoreIRValueOwnership::Owned;
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstDate(int64_t microseconds, bool is_relative,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstDate;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Date;
    inst->constant.date_microseconds = microseconds;
    inst->constant.date_is_relative = is_relative;
    return inst;
}

QoreIRConstInstruction* QoreIRBuilder::createConstEnum(const QoreEnumMember* member,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRConstInstruction>();
    inst->opcode = QoreIROpcode::ConstEnum;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->constant.kind = QoreIRConstant::Kind::Enum;
    inst->constant.enum_member = member;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createMakeList(const std::vector<QoreIRValue>& values,
        const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo) {
    auto inst = append<QoreIRMakeListInstruction>();
    inst->loc = loc;
    inst->typeInfo = typeInfo;
    inst->result = func->createValue();
    inst->operands = values;
    QoreIRValueFacts facts;
    facts.type_info = typeInfo;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = QoreIRValueRepresentation::Boxed;
    facts.list_density = QoreIRListDensity::Dense;
    facts.never_nothing = true;
    facts.ownership = QoreIRValueOwnership::Owned;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(nullptr, "IR list density analysis")) {
            facts.list_density = QoreIRListDensity::Unknown;
            break;
        }
        const QoreIRValueFacts* element_facts = func->getValueFacts(values[i]);
        if (!element_facts
                || element_facts->assigned_state != QoreIRAssignedState::Assigned
                || !element_facts->never_nothing) {
            facts.list_density = QoreIRListDensity::Unknown;
            break;
        }
    }
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createMakeHash(const std::vector<QoreIRValue>& values,
        const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo) {
    auto inst = append<QoreIRMakeHashInstruction>();
    inst->loc = loc;
    inst->typeInfo = typeInfo;
    inst->result = func->createValue();
    inst->operands = values;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSizedHash(QoreIRValue capacity,
        const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo) {
    return createMakeHash({capacity}, loc, typeInfo);
}

QoreIRInstruction* QoreIRBuilder::createMakeHashConstKeys(std::vector<std::string>&& keys,
        const std::vector<QoreIRValue>& values, const QoreProgramLocation* loc,
        const QoreTypeInfo* typeInfo) {
    auto inst = append<QoreIRMakeHashConstKeysInstruction>(std::move(keys));
    inst->loc = loc;
    inst->typeInfo = typeInfo;
    inst->result = func->createValue();
    inst->operands = values;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createEmptyList(const QoreProgramLocation* loc,
        const QoreTypeInfo* element_type) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CreateEmptyList);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->element_type = element_type;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSizedList(QoreIRValue capacity, const QoreProgramLocation* loc,
        const QoreTypeInfo* element_type) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CreateSizedList);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(capacity);
    inst->element_type = element_type;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListAppend(QoreIRValue list, QoreIRValue value,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListAppend);
    inst->loc = loc;
    inst->operands.push_back(list);
    inst->operands.push_back(value);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSetLength(QoreIRValue list, QoreIRValue length,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSetLength);
    inst->loc = loc;
    inst->operands.push_back(list);
    inst->operands.push_back(length);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSetCommonType(QoreIRValue list, QoreIRValue state,
        const QoreTypeInfo* element_type, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSetCommonType);
    inst->loc = loc;
    inst->operands.push_back(list);
    inst->operands.push_back(state);
    inst->element_type = element_type;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createHashSetKeyValueFold(QoreIRValue hash, QoreIRValue key, QoreIRValue value,
        QoreIRValue state, QoreIRValue index, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::HashSetKeyValueFold);
    inst->loc = loc;
    inst->result = func->createValue();
    // the state is a native int (see qore_rt_hash_set_key_value_fold())
    qore_ir_set_native_value_facts(func, inst->result, QoreIRValueRepresentation::NativeInt, bigIntTypeInfo);
    inst->operands.push_back(hash);
    inst->operands.push_back(key);
    inst->operands.push_back(value);
    inst->operands.push_back(state);
    inst->operands.push_back(index);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createHashSetCommonType(QoreIRValue hash, QoreIRValue state,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::HashSetCommonType);
    inst->loc = loc;
    inst->operands.push_back(hash);
    inst->operands.push_back(state);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCheckCancelEvery(QoreIRValue count, QoreIRCancelPoint point,
        const QoreProgramLocation* loc, QoreIRValue limit) {
    QoreIRValue point_val = createConstInt(static_cast<int64_t>(point), loc)->result;
    if (!limit.isValid()) {
        limit = createConstInt(0, loc)->result;
    }
    return createCheckCancelEvery(count, point_val, limit, loc);
}

QoreIRInstruction* QoreIRBuilder::createCheckCancelEvery(QoreIRValue count, QoreIRValue point, QoreIRValue limit,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CheckCancelEvery);
    inst->loc = loc;
    inst->operands.push_back(count);
    inst->operands.push_back(point);
    inst->operands.push_back(limit);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCheckRangeBound(QoreIRValue bound, QoreIRRangeBound which,
        const QoreProgramLocation* loc) {
    QoreIRValue which_val = createConstInt(static_cast<int64_t>(which), loc)->result;
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CheckRangeBound);
    inst->loc = loc;
    inst->operands.push_back(bound);
    inst->operands.push_back(which_val);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSelectorStep(QoreIRValue result, QoreIRValue seq, int64_t flags,
        const std::vector<QoreIRValue>& selectors, const QoreProgramLocation* loc) {
    bool begin = flags & static_cast<int64_t>(QoreIRListSelectorFlag::Begin);
    assert(begin || !selectors.empty());
    QoreIRValue flags_val = createConstInt(flags, loc)->result;
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSelectorStep);
    inst->loc = loc;
    if (begin) {
        // the Begin step makes the result, so it has no result operand
        inst->result = func->createValue();
    } else {
        inst->operands.push_back(result);
    }
    inst->operands.push_back(seq);
    inst->operands.push_back(flags_val);
    for (const QoreIRValue& value : selectors) {
        inst->operands.push_back(value);
    }
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListAppendElement(QoreIRValue list, QoreIRValue value, QoreIRValue state,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListAppendElement);
    inst->loc = loc;
    inst->result = func->createValue();
    // the state is a native int (see qore_rt_list_append_element())
    qore_ir_set_native_value_facts(func, inst->result, QoreIRValueRepresentation::NativeInt, bigIntTypeInfo);
    inst->operands.push_back(list);
    inst->operands.push_back(value);
    inst->operands.push_back(state);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSetScannedType(QoreIRValue list, const QoreTypeInfo* element_type,
        QoreIRValue source, const QoreProgramLocation* loc, int64_t source_flags) {
    QoreIRValue flags_val = source.isValid() && source_flags ? createConstInt(source_flags, loc)->result
        : QoreIRValue();
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSetScannedType);
    inst->loc = loc;
    inst->operands.push_back(list);
    if (source.isValid()) {
        inst->operands.push_back(source);
        if (flags_val.isValid()) {
            inst->operands.push_back(flags_val);
        }
    } else {
        inst->element_type = element_type;
    }
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSize(QoreIRValue list, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSize);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(list);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListGetInt(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListGetInt);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListGetFloat(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListGetFloat);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListGetValue(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListGetValue);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListGetValueNoRef(QoreIRValue list, QoreIRValue index,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListGetValueNoRef);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSetInt(QoreIRValue list, QoreIRValue index, QoreIRValue value,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSetInt);
    inst->loc = loc;
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    inst->operands.push_back(value);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSetFloat(QoreIRValue list, QoreIRValue index, QoreIRValue value,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSetFloat);
    inst->loc = loc;
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    inst->operands.push_back(value);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListSetValue(QoreIRValue list, QoreIRValue index, QoreIRValue value,
        const QoreProgramLocation* loc, const QoreTypeInfo* element_type) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ListSetValue);
    inst->loc = loc;
    inst->element_type = element_type;
    inst->operands.push_back(list);
    inst->operands.push_back(index);
    inst->operands.push_back(value);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createGetObjectClass(QoreIRValue obj, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::GetObjectClass);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(obj);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createListPush(QoreIRValue list, QoreIRValue val,
        const QoreProgramLocation* loc) {
    return createBinaryOp(QoreIROpcode::ListPush, list, val, loc);
}

QoreIRInstruction* QoreIRBuilder::createBinaryOp(QoreIROpcode op, QoreIRValue lhs, QoreIRValue rhs,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(op);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(lhs);
    inst->operands.push_back(rhs);
    qore_ir_set_opcode_value_facts(func, inst->result, op);
    qore_ir_refine_binary_int_range(func, inst->result, op, lhs, rhs);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createTernaryOp(QoreIROpcode op, QoreIRValue first, QoreIRValue second,
        QoreIRValue third, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(op);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(first);
    inst->operands.push_back(second);
    inst->operands.push_back(third);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createQuaternaryOp(QoreIROpcode op, QoreIRValue first, QoreIRValue second,
        QoreIRValue third, QoreIRValue fourth, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(op);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(first);
    inst->operands.push_back(second);
    inst->operands.push_back(third);
    inst->operands.push_back(fourth);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createUnaryOp(QoreIROpcode op, QoreIRValue value,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(op);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(value);
    qore_ir_set_opcode_value_facts(func, inst->result, op);
    return inst;
}

QoreIRPluginInstruction* QoreIRBuilder::createPluginOp(QoreIROpcode op, QoreIRPluginOperationRef operation,
        const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRPluginInstruction>(op, std::move(operation));
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = operands;
    return inst;
}

QoreIRLocalInstruction* QoreIRBuilder::createLoadLocal(LocalVar* local, const QoreProgramLocation* loc, bool auto_ref) {
    auto inst = append<QoreIRLocalInstruction>(QoreIROpcode::LoadLocal, local, auto_ref);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRLocalInstruction* QoreIRBuilder::createStoreLocal(LocalVar* local, QoreIRValue value,
        const QoreProgramLocation* loc, AssignmentMode mode) {
    auto inst = append<QoreIRLocalInstruction>(QoreIROpcode::StoreLocal, local);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->mode = mode;
    return inst;
}

QoreIRLocalInstruction* QoreIRBuilder::createUninstantiateLocal(LocalVar* local, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRLocalInstruction>(QoreIROpcode::UninstantiateLocal, local);
    inst->loc = loc;
    return inst;
}

QoreIRLocalInstruction* QoreIRBuilder::createInstantiateLocal(LocalVar* local, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRLocalInstruction>(QoreIROpcode::InstantiateLocal, local);
    inst->loc = loc;
    return inst;
}

QoreIRLocalInstruction* QoreIRBuilder::createLoadClosure(LocalVar* local, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRLocalInstruction>(QoreIROpcode::LoadClosure, local);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRLocalInstruction* QoreIRBuilder::createStoreClosure(LocalVar* local, QoreIRValue value,
        const QoreProgramLocation* loc, AssignmentMode mode) {
    auto inst = append<QoreIRLocalInstruction>(QoreIROpcode::StoreClosure, local);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->mode = mode;
    return inst;
}

QoreIRVarInstruction* QoreIRBuilder::createLoadGlobal(Var* var, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRVarInstruction>(QoreIROpcode::LoadGlobal, var);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRVarInstruction* QoreIRBuilder::createStoreGlobal(Var* var, QoreIRValue value,
        const QoreProgramLocation* loc, AssignmentMode mode) {
    auto inst = append<QoreIRVarInstruction>(QoreIROpcode::StoreGlobal, var);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->mode = mode;
    return inst;
}

QoreIRVarInstruction* QoreIRBuilder::createLoadThreadLocal(Var* var, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRVarInstruction>(QoreIROpcode::LoadThreadLocal, var);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRVarInstruction* QoreIRBuilder::createStoreThreadLocal(Var* var, QoreIRValue value,
        const QoreProgramLocation* loc, AssignmentMode mode) {
    auto inst = append<QoreIRVarInstruction>(QoreIROpcode::StoreThreadLocal, var);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->mode = mode;
    return inst;
}

QoreIRHashKeyAccessInstruction* QoreIRBuilder::createHashKeyAccess(const char* key_name,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRHashKeyAccessInstruction>(key_name);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRHashKeyAccessInstruction* QoreIRBuilder::createHashKeyAccessInt(const char* key_name,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRHashKeyAccessInstruction>(key_name,
        QoreIROpcode::HashKeyAccessInt);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRHashKeyAccessInstruction* QoreIRBuilder::createHashKeyAccessHash(const char* key_name,
        bool guarded, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRHashKeyAccessInstruction>(key_name,
        guarded ? QoreIROpcode::HashKeyAccessHashGuarded : QoreIROpcode::HashKeyAccessHash);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInvokeInstruction* QoreIRBuilder::createInvokeHashKeyAccess(const char* key_name,
        const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        QoreIRBasicBlock* normal_target, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInvokeInstruction>(expr, normal_target, exception_target);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = operands;
    inst->invoke_opcode = QoreIROpcode::HashKeyAccess;
    inst->invoke_key_name = key_name;
    return inst;
}

QoreIRMapHashKeyInstruction* QoreIRBuilder::createMapHashKey(QoreIROpcode op, const char* key1,
        const char* key2, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRMapHashKeyInstruction>(op, key1, key2);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRSelfMemberInstruction* QoreIRBuilder::createLoadSelfMember(const char* member_name,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRSelfMemberInstruction>(member_name);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRStaticVarInstruction* QoreIRBuilder::createLoadStaticVar(QoreVarInfo* vi, const char* var_name,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRStaticVarInstruction>(vi, var_name, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRNewObjectInstruction* QoreIRBuilder::createNewObject(const QoreClass* qc,
        const AbstractQoreFunctionVariant* variant,
        const std::vector<QoreIRValue>& operands,
        const QoreValue& expr,
        const QoreTypeInfo* object_type_info,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewObjectInstruction>(qc, variant, expr, object_type_info);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = operands;
    qore_ir_populate_new_object_target(inst);
    return inst;
}

QoreIRLoadConstantInstruction* QoreIRBuilder::createLoadConstant(const RuntimeConstantRefNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRLoadConstantInstruction>(node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRCreateClosureInstruction* QoreIRBuilder::createCreateClosure(
        const QoreClosureParseNode* closure_node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCreateClosureInstruction>(closure_node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRCreateCallRefInstruction* QoreIRBuilder::createCreateCallRef(const QoreValue& expr,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCreateCallRefInstruction>(expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRCreateMethodRefInstruction* QoreIRBuilder::createCreateMethodRef(const QoreValue& expr,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCreateMethodRefInstruction>(expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRCreateParseRefInstruction* QoreIRBuilder::createCreateParseRef(const ParseReferenceNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCreateParseRefInstruction>(node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRNewHashDeclInstruction* QoreIRBuilder::createNewHashDecl(const NewHashDeclNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewHashDeclInstruction>(node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRNewComplexHashInstruction* QoreIRBuilder::createNewComplexHash(const NewComplexHashNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewComplexHashInstruction>(node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRNewComplexListInstruction* QoreIRBuilder::createNewComplexList(const NewComplexListNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewComplexListInstruction>(node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRNewComplexBufferInstruction* QoreIRBuilder::createNewComplexBuffer(const NewComplexBufferNode* node,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewComplexBufferInstruction>(node, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRVrnConstructInstruction* QoreIRBuilder::createVrnConstruct(const VarRefNewObjectNode* vrn,
        const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRVrnConstructInstruction>(vrn, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRNewHashDeclFromHashInstruction* QoreIRBuilder::createNewHashDeclFromHash(const TypedHashDecl* hd,
        bool runtime_check, QoreIRValue hash_val, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewHashDeclFromHashInstruction>(hd, runtime_check);
    inst->loc = loc;
    inst->operands.push_back(hash_val);
    inst->result = func->createValue();
    return inst;
}

QoreIRNewHashDeclFromHashInstruction* QoreIRBuilder::createNewHashDeclFromHash(const char* hd_path,
        const TypedHashDecl* hd, bool runtime_check, QoreIRValue hash_val, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRNewHashDeclFromHashInstruction>(hd_path, hd, runtime_check);
    inst->loc = loc;
    inst->operands.push_back(hash_val);
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createHashSetKeyValue(QoreIRValue hash, QoreIRValue key,
        QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::HashSetKeyValue);
    inst->loc = loc;
    inst->operands.push_back(hash);
    inst->operands.push_back(key);
    inst->operands.push_back(value);
    return inst;
}

QoreIRIteratorCreateInstruction* QoreIRBuilder::createIteratorCreateReverse(QoreIRValue iterable,
        const QoreProgramLocation* loc) {
    // an iterator-create instruction, so that a foldr has the exit lists of a fold (qore#8076); its iterable is its
    // operand, as before, not QoreIRIteratorCreateInstruction::iterable
    auto inst = append<QoreIRIteratorCreateInstruction>(QoreIRValue());
    inst->opcode = QoreIROpcode::IteratorCreateReverse;
    inst->loc = loc;
    inst->operands.push_back(iterable);
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createLoadImplicitArg(int offset, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRImplicitArgInstruction>(offset);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createLoadImplicitArgv(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::LoadImplicitArgv);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createLoadImplicitElement(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::LoadImplicitElement);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPushImplicitArg(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PushImplicitArg);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->result = func->createValue();  // Result is old context for later restoration
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSetImplicitArgv(QoreIRValue argv_list, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::SetImplicitArgv);
    inst->loc = loc;
    inst->operands.push_back(argv_list);
    inst->result = func->createValue();  // Result is old context for later restoration
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSetImplicitArgs(QoreIRValue value0, QoreIRValue value1,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::SetImplicitArgv);
    inst->loc = loc;
    inst->operands.push_back(value0);
    inst->operands.push_back(value1);
    inst->result = func->createValue();  // Result is old context for later restoration
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPopImplicitArg(QoreIRValue old_context, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PopImplicitArg);
    inst->loc = loc;
    inst->operands.push_back(old_context);
    // No result - this is just a context restoration
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPushImplicitElement(QoreIRValue index, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PushImplicitElement);
    inst->loc = loc;
    inst->operands.push_back(index);
    inst->result = func->createValue();  // Result is old element for later restoration
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPopImplicitElement(QoreIRValue old_element, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PopImplicitElement);
    inst->loc = loc;
    inst->operands.push_back(old_element);
    // No result - this is just a context restoration
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPushImplicitLoopContext(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PushImplicitLoopContext);
    inst->loc = loc;
    // the handle of the context
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSetImplicitLoopElement(QoreIRValue ctx, QoreIRValue element, QoreIRValue index,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::SetImplicitLoopElement);
    inst->loc = loc;
    inst->operands.push_back(ctx);
    inst->operands.push_back(element);
    inst->operands.push_back(index);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createClearImplicitLoopElement(QoreIRValue ctx, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ClearImplicitLoopElement);
    inst->loc = loc;
    inst->operands.push_back(ctx);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPopImplicitLoopContext(QoreIRValue ctx, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PopImplicitLoopContext);
    inst->loc = loc;
    inst->operands.push_back(ctx);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSetImplicitElement(QoreIRValue index, QoreIRValue saved,
        const QoreProgramLocation* loc) {
    assert(index.isValid() && saved.isValid());
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PopImplicitElement);
    inst->loc = loc;
    // sets the element as a pop sets the element that it restores; the second operand names the push that stays open
    inst->operands.push_back(index);
    inst->operands.push_back(saved);
    return inst;
}

QoreIRLValueInstruction* QoreIRBuilder::createLoadLValue(const QoreValue& lvalue, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRLValueInstruction>(QoreIROpcode::LoadLValue, lvalue);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRLValueInstruction* QoreIRBuilder::createStoreLValue(const QoreValue& lvalue, QoreIRValue value,
        const QoreProgramLocation* loc, AssignmentMode mode) {
    // the facts of locals end at such an instruction for its base local only (QoreIRAnalysis.h)
    assert(!qore_ir_lvalue_index_may_write_local(lvalue));
    auto inst = append<QoreIRLValueInstruction>(QoreIROpcode::StoreLValue, lvalue, mode);
    inst->loc = loc;
    inst->operands.push_back(value);
    return inst;
}

QoreIRLValueInstruction* QoreIRBuilder::createLValueUnaryOp(QoreIROpcode op, const QoreValue& lvalue,
        const QoreProgramLocation* loc) {
    // the facts of locals end at such an instruction for its base local only (QoreIRAnalysis.h)
    assert(!qore_ir_lvalue_index_may_write_local(lvalue));
    auto inst = append<QoreIRLValueInstruction>(op, lvalue);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRLValueInstruction* QoreIRBuilder::createLValueBinaryOp(QoreIROpcode op, const QoreValue& lvalue,
        QoreIRValue rhs, const QoreProgramLocation* loc) {
    // the facts of locals end at such an instruction for its base local only (QoreIRAnalysis.h)
    assert(!qore_ir_lvalue_index_may_write_local(lvalue));
    auto inst = append<QoreIRLValueInstruction>(op, lvalue);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(rhs);
    return inst;
}

QoreIRLValueInstruction* QoreIRBuilder::createLValueTernaryOp(QoreIROpcode op, const QoreValue& lvalue,
        QoreIRValue first, QoreIRValue second, QoreIRValue third, const QoreProgramLocation* loc) {
    // the facts of locals end at such an instruction for its base local only (QoreIRAnalysis.h)
    assert(!qore_ir_lvalue_index_may_write_local(lvalue));
    auto inst = append<QoreIRLValueInstruction>(op, lvalue);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(first);
    inst->operands.push_back(second);
    inst->operands.push_back(third);
    return inst;
}

QoreIRExprInstruction* QoreIRBuilder::createExprOp(QoreIROpcode op, const QoreValue& expr,
        const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRExprInstruction>(op, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = operands;
    qore_ir_set_opcode_value_facts(func, inst->result, op);
    return inst;
}

QoreIRExprInstruction* QoreIRBuilder::createCheckCallTarget(const QoreValue& call, QoreIRValue target,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc,
        const QoreClass* check_class, const QoreMethod* check_method) {
    auto inst = append<QoreIRExprInstruction>(QoreIROpcode::CheckCallTarget, call);
    // no target: the call is made through self, on the current object (issue #5823)
    if (target.isValid()) {
        inst->operands.push_back(target);
    }
    inst->exception_target = exception_target;
    inst->loc = loc;
    if (check_class && check_method) {
        inst->check_class = check_class;
        inst->check_method_class = check_method->getClass();
    }
    // the cache of the call site, for the IR interpreter's inline test
    if (const AbstractQoreNode* node = call.isPointer() ? call.getPtr() : nullptr) {
        if (node->getType() == NT_SELF_CALL) {
            inst->check_cache = &static_cast<const SelfFunctionCallNode*>(node)->check_cache;
        } else if (const QoreDotEvalOperatorNode* dot = dynamic_cast<const QoreDotEvalOperatorNode*>(node)) {
            if (dot->getMethodCall()) {
                inst->check_cache = &dot->getMethodCall()->check_cache;
            }
        }
    }
    return inst;
}

QoreIRBackgroundInstruction* QoreIRBuilder::createBackground(QoreIRBackgroundKind kind,
        const std::string& name, const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRBackgroundInstruction>(kind, name, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = operands;
    return inst;
}

std::unique_ptr<LocalVar, QoreIROwnedLocalVarDeleter> qore_ir_make_local(const char* name, const QoreTypeInfo* ti) {
    return std::unique_ptr<LocalVar, QoreIROwnedLocalVarDeleter>(new LocalVar(name, ti));
}

void QoreIROwnedLocalVarDeleter::operator()(LocalVar* lv) const {
    delete lv;
}

QoreIRBackgroundInstruction::~QoreIRBackgroundInstruction() {
    // the helper's instructions refer to the nodes of the expression that it was lowered from
    helper_ir.reset();
    helper_expr.discard(nullptr);
}

static bool checkRefArgs(const AbstractQoreFunctionVariant* variant) {
    if (!variant) return false;
    // Get the UserVariantBase to access parameter type information
    auto* uvb = variant->getUserVariantBase();
    if (!uvb) return false;
    auto* sig = uvb->getUserSignature();
    if (!sig) return false;
    // Check if any declared parameter is a reference type.
    // Only declared reference<T> params create callee→caller bindings that
    // can modify the caller's local variables.  The implicit argv parameter
    // contains copies/values of extra arguments (not lvalue bindings), so it
    // does not need full locals cache invalidation.
    for (size_t i = 0; i < sig->numParams(); ++i) {
        auto pinfo = sig->getParamTypeInfo(i);
        if (pinfo && QoreTypeInfo::isReference(pinfo)) {
            return true;
        }
    }
    return false;
}

QoreIRCallDirectInstruction* QoreIRBuilder::createCallDirect(const QoreFunction* qf,
        const AbstractQoreFunctionVariant* variant, QoreProgram* pgm, const QoreValue& expr,
        const std::vector<QoreIRValue>& args, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCallDirectInstruction>(qf, variant, pgm, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = args;
    setCallResultOwnership(inst->result, variant, expr);
    // Check if any argument is a reference type (may be modified by callee)
    inst->has_ref_args = checkRefArgs(variant);
    // Self-recursion must compare the exact resolved variant. Overloads in
    // one QoreFunction family share qf/source_qf, so function-family identity
    // is not enough and can miscompile overload A -> overload B as recursion.
    if (variant && func && func->source_variant) {
        inst->is_self_recursive = variant == func->source_variant;
    }
    return inst;
}

QoreIRCallMethodDirectInstruction* QoreIRBuilder::createCallMethodDirect(const QoreMethod* method,
        const QoreClass* qc, const AbstractQoreFunctionVariant* variant,
        const std::vector<QoreIRValue>& args, const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCallMethodDirectInstruction>(method, qc, variant, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = args;
    setCallResultOwnership(inst->result, variant, expr, method);
    // Check if any argument is a reference type (may be modified by callee)
    inst->has_ref_args = checkRefArgs(variant);
    return inst;
}

QoreIRInvokeMethodDirectInstruction* QoreIRBuilder::createInvokeMethodDirect(const QoreMethod* method,
        const QoreClass* qc, const AbstractQoreFunctionVariant* variant,
        const std::vector<QoreIRValue>& args, QoreIRBasicBlock* normal_target,
        QoreIRBasicBlock* exception_target, const QoreValue& expr, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInvokeMethodDirectInstruction>(
            method, qc, variant, normal_target, exception_target, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = args;
    setCallResultOwnership(inst->result, variant, expr, method);
    // Check if any argument is a reference type (may be modified by callee)
    inst->has_ref_args = checkRefArgs(variant);
    return inst;
}

QoreIRCallStaticDirectInstruction* QoreIRBuilder::createCallStaticDirect(const QoreMethod* method,
        const AbstractQoreFunctionVariant* variant, const QoreValue& expr,
        const std::vector<QoreIRValue>& args, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCallStaticDirectInstruction>(method, variant, expr);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = args;
    setCallResultOwnership(inst->result, variant, expr);
    // Check if any argument is a reference type (may be modified by callee)
    inst->has_ref_args = checkRefArgs(variant);
    return inst;
}

QoreIRDotEvalMethodDirectInstruction* QoreIRBuilder::createDotEvalMethodDirect(const QoreMethod* method,
        const QoreClass* qc, const AbstractQoreFunctionVariant* variant, const QoreValue& expr,
        bool pseudo, const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRDotEvalMethodDirectInstruction>(method, qc, variant, expr, pseudo);
    inst->loc = loc;
    inst->intrinsic = pseudo ? qore_ir_resolve_pseudo_intrinsic(method, qc) : QoreIRIntrinsic::None;
    inst->result = func->createValue();
    inst->operands = operands;
    // Check if any argument is a reference type (may be modified by callee)
    inst->has_ref_args = checkRefArgs(variant);
    return inst;
}

QoreIRInvokeDotEvalMethodDirectInstruction* QoreIRBuilder::createInvokeDotEvalMethodDirect(
        const QoreMethod* method, const QoreClass* qc, const AbstractQoreFunctionVariant* variant,
        const QoreValue& expr, bool pseudo, const std::vector<QoreIRValue>& operands,
        QoreIRBasicBlock* normal_target, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInvokeDotEvalMethodDirectInstruction>(
            method, qc, variant, expr, pseudo, normal_target, exception_target);
    inst->loc = loc;
    inst->intrinsic = pseudo ? qore_ir_resolve_pseudo_intrinsic(method, qc) : QoreIRIntrinsic::None;
    inst->result = func->createValue();
    inst->operands = operands;
    // Check if any argument is a reference type (may be modified by callee)
    inst->has_ref_args = checkRefArgs(variant);
    return inst;
}

QoreIRInvokeInstruction* QoreIRBuilder::createInvoke(const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        QoreIRBasicBlock* normal_target, QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInvokeInstruction>(expr, normal_target, exception_target);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands = operands;
    return inst;
}

QoreIRPhiInstruction* QoreIRBuilder::createPhi(const std::vector<QoreIRPhiIncoming>& incoming,
        const QoreProgramLocation* loc, QoreIRPhiValueKind value_kind) {
    auto inst = append<QoreIRPhiInstruction>();
    inst->loc = loc;
    inst->result = func->createValue();
    inst->value_kind = value_kind;
    inst->incoming = incoming;
    for (const auto& inc : incoming) {
        inst->operands.push_back(inc.value);
    }
    if (!incoming.empty()) {
        const QoreIRValueFacts* first = func->getValueFacts(incoming.front().value);
        bool assigned = first
            && first->assigned_state == QoreIRAssignedState::Assigned;
        bool never_nothing = first && first->never_nothing;
        QoreIRValueOwnership ownership = first
            ? first->ownership : QoreIRValueOwnership::Unknown;
        bool int_range_known = first && first->int_range_known;
        int64_t int_range_min = int_range_known ? first->int_range_min : 0;
        int64_t int_range_max = int_range_known ? first->int_range_max : 0;
        bool dense_list = first
            && first->list_density == QoreIRListDensity::Dense;
        const QoreTypeInfo* type_info = first ? first->type_info : nullptr;
        for (size_t i = 1; i < incoming.size()
                && (assigned || never_nothing
                    || ownership != QoreIRValueOwnership::Unknown
                    || int_range_known || dense_list || type_info); ++i) {
            if (!(i % 100) && qore_check_cancel(nullptr, "IR phi fact propagation")) {
                assigned = false;
                never_nothing = false;
                ownership = QoreIRValueOwnership::Unknown;
                int_range_known = false;
                dense_list = false;
                type_info = nullptr;
                break;
            }
            const QoreIRValueFacts* facts = func->getValueFacts(incoming[i].value);
            assigned = assigned && facts
                && facts->assigned_state == QoreIRAssignedState::Assigned;
            never_nothing = never_nothing && facts && facts->never_nothing;
            if (!facts || facts->ownership != ownership) {
                ownership = QoreIRValueOwnership::Unknown;
            }
            if (int_range_known && facts && facts->int_range_known) {
                int_range_min = std::min(int_range_min,
                        facts->int_range_min);
                int_range_max = std::max(int_range_max,
                        facts->int_range_max);
            } else {
                int_range_known = false;
            }
            dense_list = dense_list && facts
                && facts->list_density == QoreIRListDensity::Dense;
            if (!facts || facts->type_info != type_info) {
                type_info = nullptr;
            }
        }
        if (assigned || never_nothing
                || ownership != QoreIRValueOwnership::Unknown || dense_list
                || int_range_known || type_info) {
            QoreIRValueFacts facts;
            facts.type_info = type_info;
            facts.assigned_state = assigned
                ? QoreIRAssignedState::Assigned : QoreIRAssignedState::Unknown;
            facts.representation = value_kind == QoreIRPhiValueKind::NativeInt
                ? QoreIRValueRepresentation::NativeInt
                : value_kind == QoreIRPhiValueKind::NativeFloat
                    ? QoreIRValueRepresentation::NativeFloat
                    : value_kind == QoreIRPhiValueKind::NativeBool
                        ? QoreIRValueRepresentation::NativeBool
                        : QoreIRValueRepresentation::Boxed;
            facts.list_density = dense_list
                ? QoreIRListDensity::Dense : QoreIRListDensity::Unknown;
            facts.never_nothing = assigned && never_nothing;
            facts.ownership = ownership;
            facts.int_range_known = int_range_known;
            facts.int_range_min = int_range_min;
            facts.int_range_max = int_range_max;
            if (facts.hasInlineIntRange()) {
                facts.ownership = QoreIRValueOwnership::ReferenceFree;
            }
            func->setValueFacts(inst->result, facts);
        }
    }
    return inst;
}

QoreIRBranchInstruction* QoreIRBuilder::createBranch(QoreIRBasicBlock* target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRBranchInstruction>();
    inst->loc = loc;
    inst->target = target;
    return inst;
}

QoreIRBranchIfInstruction* QoreIRBuilder::createBranchIf(QoreIRValue cond, QoreIRBasicBlock* true_target,
        QoreIRBasicBlock* false_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRBranchIfInstruction>();
    inst->loc = loc;
    inst->condition = cond;
    inst->true_target = true_target;
    inst->false_target = false_target;
    return inst;
}

QoreIRAddAssignLocalIntInstruction* QoreIRBuilder::createAddAssignLocalInt(LocalVar* target, LocalVar* source,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRAddAssignLocalIntInstruction>(target, source);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRIncrementLocalIntInstruction* QoreIRBuilder::createIncrementLocalInt(LocalVar* local, int64_t delta,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRIncrementLocalIntInstruction>(local, delta);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRBranchIfLtLocalIntInstruction* QoreIRBuilder::createBranchIfLtLocalInt(LocalVar* lhs, LocalVar* rhs,
        QoreIRBasicBlock* true_target, QoreIRBasicBlock* false_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRBranchIfLtLocalIntInstruction>(lhs, rhs, true_target, false_target);
    inst->loc = loc;
    return inst;
}

QoreIRSwitchIntInstruction* QoreIRBuilder::createSwitchInt(QoreIRValue switch_val, QoreIRBasicBlock* default_target,
        const std::vector<QoreIRSwitchCase>& cases, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRSwitchIntInstruction>();
    inst->loc = loc;
    inst->switch_val = switch_val;
    inst->default_target = default_target;
    inst->cases = cases;
    return inst;
}

QoreIRSwitchStringInstruction* QoreIRBuilder::createSwitchString(QoreIRValue switch_val,
        QoreIRBasicBlock* default_target, const std::vector<QoreIRSwitchStringCase>& cases,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRSwitchStringInstruction>();
    inst->loc = loc;
    inst->switch_val = switch_val;
    inst->default_target = default_target;
    inst->cases = cases;
    return inst;
}

QoreIRReturnInstruction* QoreIRBuilder::createReturn(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRReturnInstruction>();
    inst->opcode = QoreIROpcode::Return;
    inst->loc = loc;
    inst->has_value = true;
    inst->value = value;
    return inst;
}

QoreIRReturnInstruction* QoreIRBuilder::createReturnNothing(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRReturnInstruction>();
    inst->opcode = QoreIROpcode::ReturnNothing;
    inst->loc = loc;
    return inst;
}

QoreIRThrowInstruction* QoreIRBuilder::createThrow(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRThrowInstruction>();
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->exception_target = exception_target;
    // Record the innermost open temp scope so that a branch to an in-frame landing pad drains
    // only this statement's temps, exactly as the Invoke opcodes do.  Draining the whole frame
    // would destroy enclosing-scope temps that must survive the handler - most importantly a
    // typed foreach's list slot, which is read again on the loop back edge.
    // See design/ir-exception-branch-temp-scope.md.
    return inst;
}

QoreIRThrowInstruction* QoreIRBuilder::createRethrow(QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRThrowInstruction>(QoreIROpcode::Rethrow);
    inst->exception_target = exception_target;
    inst->loc = loc;
    // See createThrow(): a scoped drain preserves enclosing-scope temps across the handler.
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createThreadExit(const QoreProgramLocation* loc,
        QoreIRBasicBlock* exception_target) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ThreadExit);
    inst->loc = loc;
    inst->exception_target = exception_target;
    return inst;
}

QoreIRLandingPadInstruction* QoreIRBuilder::createLandingPad(size_t scope_depth, uint32_t try_scope_id,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRLandingPadInstruction>(scope_depth, try_scope_id);
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCatchException(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CatchException);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCatchCleanup(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CatchCleanup);
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createRefSelf(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::RefSelf);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->result = func->createValue();
    if (const QoreIRValueFacts* facts = func->getValueFacts(value)) {
        QoreIRValueFacts result_facts = *facts;
        if (result_facts.ownership != QoreIRValueOwnership::ReferenceFree) {
            result_facts.ownership = QoreIRValueOwnership::Owned;
        }
        func->setValueFacts(inst->result, result_facts);
    }
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createDecref(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::Decref);
    inst->loc = loc;
    inst->operands.push_back(value);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createDiscardTemps(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::DiscardTemps);
    inst->loc = loc;
    // the scope is the matching mark's, not the one append() recorded; 0 without one
    inst->temp_scope_id = 0;
    // Pair with the innermost open PushTempMark via the nesting stack.  The
    // lowering brackets push/discard symmetrically, so the stack top is always
    // this discard's matching mark.
    if (!temp_scope_id_stack.empty()) {
        inst->temp_scope_id = temp_scope_id_stack.back();
        temp_scope_id_stack.pop_back();
    }
    if (!exception_temp_scope_id_stack.empty()) {
        exception_temp_scope_id = exception_temp_scope_id_stack.back();
        exception_temp_scope_id_stack.pop_back();
    }
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createDiscardTempsKeep(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::DiscardTempsKeep);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->result = func->createValue();
    if (const QoreIRValueFacts* facts = func->getValueFacts(value)) {
        QoreIRValueFacts result_facts = *facts;
        if (result_facts.ownership != QoreIRValueOwnership::ReferenceFree) {
            result_facts.ownership = QoreIRValueOwnership::Owned;
        }
        func->setValueFacts(inst->result, result_facts);
    }
    // the drain is the matching mark's, as for DiscardTemps; a raise branches with the enclosing scope, which is
    // the innermost mark left once this one has been drained
    inst->temp_scope_id = 0;
    if (!temp_scope_id_stack.empty()) {
        inst->temp_scope_id = temp_scope_id_stack.back();
        temp_scope_id_stack.pop_back();
    }
    if (!exception_temp_scope_id_stack.empty()) {
        exception_temp_scope_id = exception_temp_scope_id_stack.back();
        exception_temp_scope_id_stack.pop_back();
    }
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createPushTempMark(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::PushTempMark);
    inst->loc = loc;
    inst->temp_scope_id = next_temp_scope_id++;
    temp_scope_id_stack.push_back(inst->temp_scope_id);
    exception_temp_scope_id_stack.push_back(exception_temp_scope_id);
    exception_temp_scope_id = inst->temp_scope_id;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createNestedPushTempMark(const QoreProgramLocation* loc) {
    QoreIRInstruction* mark = block && !block->instructions.empty() ? block->instructions.back().get() : nullptr;
    if (!mark || mark->opcode != QoreIROpcode::PushTempMark || temp_scope_id_stack.empty()
            || mark->temp_scope_id != temp_scope_id_stack.back() || mark->temp_scope_id != exception_temp_scope_id) {
        return createPushTempMark(loc);
    }
    // the mark's temp_scope_id stays the outer scope's; the inner scope is opened as createPushTempMark() opens it
    mark->opcode = QoreIROpcode::PushTempMarkPair;
    mark->unwind_inner_temp_scope_id = next_temp_scope_id++;
    temp_scope_id_stack.push_back(mark->unwind_inner_temp_scope_id);
    exception_temp_scope_id_stack.push_back(exception_temp_scope_id);
    exception_temp_scope_id = mark->unwind_inner_temp_scope_id;
    return mark;
}

void QoreIRBuilder::createUnwindTemps(size_t from_depth, size_t to_depth, const QoreProgramLocation* loc,
        QoreIRBasicBlock* exception_target) {
    assert(from_depth <= temp_scope_id_stack.size());
    assert(to_depth <= from_depth);
    if (from_depth > temp_scope_id_stack.size()) {
        from_depth = temp_scope_id_stack.size();
    }
    for (size_t depth = from_depth; depth > to_depth; --depth) {
        auto inst = append<QoreIRInstruction>(QoreIROpcode::UnwindTemps);
        inst->loc = loc;
        inst->exception_target = exception_target;
        inst->temp_scope_id = temp_scope_id_stack[depth - 1];
        // the scope released just before this one on the same jump: every scope above from_depth was
        inst->unwind_inner_temp_scope_id = depth < temp_scope_id_stack.size() ? temp_scope_id_stack[depth] : 0;
    }
}

size_t QoreIRBuilder::getTempScopeDepth() const {
    return temp_scope_id_stack.size();
}

void QoreIRBuilder::setExceptionTempScopeId(uint32_t id) {
    exception_temp_scope_id = id;
}

uint32_t QoreIRBuilder::getExceptionTempScopeId() const {
    return exception_temp_scope_id;
}

uint32_t QoreIRBuilder::allocateUnmarkedTempScopeId() {
    return next_temp_scope_id++;
}

void QoreIRBuilder::abandonTempScope() {
    if (!temp_scope_id_stack.empty()) {
        temp_scope_id_stack.pop_back();
    }
    if (!exception_temp_scope_id_stack.empty()) {
        exception_temp_scope_id = exception_temp_scope_id_stack.back();
        exception_temp_scope_id_stack.pop_back();
    }
}

QoreIRInstruction* QoreIRBuilder::createDebugBlock(const QoreProgramLocation* loc, const AbstractStatement* block) {
    QoreIRInstruction* inst = block
        ? static_cast<QoreIRInstruction*>(append<QoreIRDebugStatementInstruction>(QoreIROpcode::DebugBlock, block))
        : append<QoreIRInstruction>(QoreIROpcode::DebugBlock);
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createDebugStatement(const AbstractStatement* statement) {
    assert(statement);
    auto inst = append<QoreIRDebugStatementInstruction>(statement);
    inst->loc = statement->loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createDebugStatementEnd(uint16_t depth, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRDebugStatementInstruction>(nullptr);
    inst->nest_depth = depth;
    inst->nest_flags = QORE_IR_DEBUG_NEST_VALID | QORE_IR_DEBUG_NEST_END;
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createDebugBlockUnwind(uint16_t depth, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRDebugStatementInstruction>(nullptr);
    inst->nest_depth = depth;
    inst->nest_flags = QORE_IR_DEBUG_NEST_VALID | QORE_IR_DEBUG_NEST_UNWIND;
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCheckReleaseException(QoreIRBasicBlock* handler,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CheckException);
    inst->loc = loc;
    inst->exception_target = handler;
    inst->release_check = QoreIRReleaseCheck::Pending;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCheckException(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CheckException);
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createCheckReturnValue(QoreIRValue value, const QoreTypeInfo* return_type,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::CheckReturnValue);
    inst->operands.push_back(value);
    inst->element_type = return_type;
    inst->exception_target = exception_target;
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createIteratorRelease(QoreIRValue iterator, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::IteratorRelease);
    inst->operands.push_back(iterator);
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createReleaseOwnedTemp(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ReleaseOwnedTemp);
    inst->operands.push_back(value);
    inst->loc = loc;
    return inst;
}

void QoreIRBuilder::createReleaseReplacedReturn(QoreIRValue value, const QoreProgramLocation* loc) {
    auto* release = createReleaseOwnedTemp(value, loc);
    if (getFunction()->emit_debug_statements) {
        release->element_type = objectTypeInfo;
    }
}

QoreIRInstruction* QoreIRBuilder::createHandlerReturn(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::HandlerReturn);
    if (value.isValid()) {
        inst->operands.push_back(value);
    }
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createTakeHandedOverReturn(QoreIRValue value, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::TakeHandedOverReturn);
    if (value.isValid()) {
        inst->operands.push_back(value);
    }
    // a reference of its own to a value of any type, the value that a handler handed over or the operand
    inst->result = func->createValue();
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createReleaseHandedOverReturn(const QoreProgramLocation* loc, QoreIRValue result) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ReleaseHandedOverReturn);
    if (result.isValid()) {
        inst->operands.push_back(result);
    }
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createHandlerAbandonReturn(int rc, const QoreProgramLocation* loc) {
    // the request that the run decides, as an integer constant (RC_BREAK or RC_CONTINUE), if any
    QoreIRValue request = rc ? createConstInt(rc, loc)->result : QoreIRValue();
    auto inst = append<QoreIRInstruction>(QoreIROpcode::HandlerAbandonReturn);
    if (request.isValid()) {
        inst->operands.push_back(request);
    }
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSetCodeParseOptions(const QoreParseOptions& po, bool function,
        const QoreProgramLocation* loc) {
    // four 32-bit words, each an integer that every tier holds inline (an int of 64 bits can be a node)
    uint64_t lo = static_cast<uint64_t>(po.getLo());
    uint64_t hi = static_cast<uint64_t>(po.getHi());
    QoreIRValue words[4] = {
        createConstInt(static_cast<int64_t>(lo & 0xffffffffu), loc)->result,
        createConstInt(static_cast<int64_t>(lo >> 32), loc)->result,
        createConstInt(static_cast<int64_t>(hi & 0xffffffffu), loc)->result,
        createConstInt(static_cast<int64_t>(hi >> 32), loc)->result,
    };
    QoreIRValue function_mark = function ? createConstInt(1, loc)->result : QoreIRValue();
    auto inst = append<QoreIRInstruction>(QoreIROpcode::SetCodeParseOptions);
    for (const QoreIRValue& word : words) {
        inst->operands.push_back(word);
    }
    if (function) {
        inst->operands.push_back(function_mark);
    }
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createReleaseStageInput(QoreIRValue input, QoreIRValue kept,
        const QoreProgramLocation* loc) {
    QoreIRInstruction* inst = createReleaseOwnedTemp(input, loc);
    inst->operands.push_back(kept);
    return inst;
}

QoreIRCallAOTHelperInstruction* QoreIRBuilder::createCallAOTHelper(
        const std::string& helper_name, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRCallAOTHelperInstruction>(helper_name);
    inst->loc = loc;
    inst->result = getFunction()->createValue();
    return inst;
}

QoreIRGuardInstruction* QoreIRBuilder::createGuardInt(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRGuardInstruction>(QoreIROpcode::GuardInt);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->deopt_target = exception_target;
    inst->guard_id = func->num_guards++;
    return inst;
}

QoreIRGuardInstruction* QoreIRBuilder::createGuardFloat(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRGuardInstruction>(QoreIROpcode::GuardFloat);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->deopt_target = exception_target;
    inst->guard_id = func->num_guards++;
    return inst;
}

QoreIRGuardInstruction* QoreIRBuilder::createGuardType(QoreIRValue value, const QoreTypeInfo* type,
        QoreIRBasicBlock* exception_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRGuardInstruction>(QoreIROpcode::GuardType);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->type_info = type;
    inst->deopt_target = exception_target;
    inst->guard_id = func->num_guards++;
    return inst;
}

QoreIRGuardInstruction* QoreIRBuilder::createGuardNotNothing(QoreIRValue value, QoreIRBasicBlock* exception_target,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRGuardInstruction>(QoreIROpcode::GuardNotNothing);
    inst->loc = loc;
    inst->operands.push_back(value);
    inst->deopt_target = exception_target;
    inst->guard_id = func->num_guards++;
    return inst;
}

QoreIRIteratorCreateInstruction* QoreIRBuilder::createIteratorCreate(QoreIRValue iterable,
        FunctionalOperator* iterator_func, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRIteratorCreateInstruction>(iterable, iterator_func);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRIteratorCreateInstruction* QoreIRBuilder::createIteratorCreateIterate(QoreIRValue iterable,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRIteratorCreateInstruction>(iterable);
    inst->opcode = QoreIROpcode::IteratorCreateIterate;
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRIteratorCreateInstruction* QoreIRBuilder::createIteratorCreateSource(QoreIRValue operand,
        QoreIRIteratorSourceKind kind, int64_t flags, QoreIRValue first, QoreIRValue second,
        const QoreProgramLocation* loc) {
    QoreIRValue kind_val = createConstInt(static_cast<int64_t>(kind), loc)->result;
    QoreIRValue flags_val = createConstInt(flags, loc)->result;
    if (!first.isValid()) {
        first = createConstNothing(loc)->result;
    }
    if (!second.isValid()) {
        second = createConstNothing(loc)->result;
    }
    auto inst = append<QoreIRIteratorCreateInstruction>(operand);
    inst->opcode = QoreIROpcode::IteratorCreateSource;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(kind_val);
    inst->operands.push_back(flags_val);
    inst->operands.push_back(first);
    inst->operands.push_back(second);
    return inst;
}

QoreIRIteratorCreateInstruction* QoreIRBuilder::createIteratorCreateSelectors(QoreIRValue seq, int64_t flags,
        int64_t count, const QoreProgramLocation* loc) {
    QoreIRValue flags_val = createConstInt(flags, loc)->result;
    QoreIRValue count_val = createConstInt(count, loc)->result;
    auto inst = append<QoreIRIteratorCreateInstruction>(seq);
    inst->opcode = QoreIROpcode::IteratorCreateSelectors;
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(flags_val);
    inst->operands.push_back(count_val);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSelectorIteratorPending(QoreIRValue iterator,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::SelectorIteratorPending);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(iterator);
    return inst;
}

QoreIRIteratorNextInstruction* QoreIRBuilder::createIteratorNextSelectors(QoreIRValue iterator,
        QoreIRBasicBlock* none_target, QoreIRBasicBlock* continue_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRIteratorNextInstruction>(iterator, none_target, continue_target);
    inst->opcode = QoreIROpcode::IteratorNextSelectors;
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createSelectorIteratorFeed(QoreIRValue iterator, int64_t flags,
        const std::vector<QoreIRValue>& selector, const QoreProgramLocation* loc) {
    assert(selector.size() == ((flags & static_cast<int64_t>(QoreIRListSelectorFlag::Range)) ? 2 : 1));
    QoreIRValue flags_val = createConstInt(flags, loc)->result;
    auto inst = append<QoreIRInstruction>(QoreIROpcode::SelectorIteratorFeed);
    inst->loc = loc;
    inst->operands.push_back(iterator);
    inst->operands.push_back(flags_val);
    for (const QoreIRValue& value : selector) {
        inst->operands.push_back(value);
    }
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createExceptionSuspend(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ExceptionSuspend);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createExceptionResume(QoreIRValue handle, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ExceptionResume);
    inst->loc = loc;
    inst->operands.push_back(handle);
    return inst;
}

QoreIRIteratorNextInstruction* QoreIRBuilder::createIteratorNext(QoreIRValue iterator, QoreIRBasicBlock* done_target,
        QoreIRBasicBlock* continue_target, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRIteratorNextInstruction>(iterator, done_target, continue_target);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRIteratorNextInstruction* QoreIRBuilder::createTypedForeachNext(QoreIRValue list, QoreIRValue index,
        QoreIRValue limit, const QoreTypeInfo* element_type, QoreIRBasicBlock* done_target,
        QoreIRBasicBlock* continue_target,
        const QoreProgramLocation* loc) {
    QoreIROpcode opcode = element_type == floatTypeInfo
        ? QoreIROpcode::TypedForeachNextFloat
        : element_type == boolTypeInfo
            ? QoreIROpcode::TypedForeachNextBool
            : element_type == stringTypeInfo
                ? QoreIROpcode::TypedForeachNextString : QoreIROpcode::TypedForeachNextInt;
    auto inst = append<QoreIRIteratorNextInstruction>(
        opcode, list, index, limit, done_target, continue_target);
    inst->loc = loc;
    inst->result = func->createValue();
    QoreIRValueFacts facts;
    facts.type_info = element_type;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = element_type == floatTypeInfo
        ? QoreIRValueRepresentation::NativeFloat
        : element_type == boolTypeInfo
            ? QoreIRValueRepresentation::NativeBool
            : element_type == stringTypeInfo
                ? QoreIRValueRepresentation::Boxed : QoreIRValueRepresentation::NativeInt;
    facts.never_nothing = true;
    func->setValueFacts(inst->result, facts);
    return inst;
}

QoreIRRefForeachInitInstruction* QoreIRBuilder::createRefForeachInit(const QoreValue& parse_ref_expr,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRRefForeachInitInstruction>(parse_ref_expr);
    inst->loc = loc;
    inst->result = func->createValue();
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createRefForeachSize(QoreIRValue state, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::RefForeachSize);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(state);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createRefForeachGetEntry(QoreIRValue state, QoreIRValue index,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::RefForeachGetEntry);
    inst->loc = loc;
    inst->result = func->createValue();
    inst->operands.push_back(state);
    inst->operands.push_back(index);
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createRefForeachRecord(QoreIRValue state, QoreIRValue value,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::RefForeachRecord);
    inst->loc = loc;
    inst->operands.push_back(state);
    inst->operands.push_back(value);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createRefForeachFinalize(QoreIRValue state, QoreIRValue fill_remaining,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::RefForeachFinalize);
    inst->loc = loc;
    inst->operands.push_back(state);
    inst->operands.push_back(fill_remaining);
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createRefForeachCleanup(QoreIRValue state, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::RefForeachCleanup);
    inst->loc = loc;
    inst->operands.push_back(state);
    return inst;
}

QoreIROnBlockExitInstruction* QoreIRBuilder::createOnBlockExit(const OnBlockExitStatement* stmt,
        uint32_t owner_scope_id, const QoreProgramLocation* loc) {
    auto inst = append<QoreIROnBlockExitInstruction>(stmt, owner_scope_id);
    inst->loc = loc;
    return inst;
}

QoreIRScopeEnterInstruction* QoreIRBuilder::createScopeEnter(uint32_t scope_id, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRScopeEnterInstruction>(scope_id);
    inst->loc = loc;
    return inst;
}

QoreIRScopeExitInstruction* QoreIRBuilder::createScopeExit(uint32_t scope_id, bool is_error,
        const QoreProgramLocation* loc, bool inline_lowered) {
    auto inst = append<QoreIRScopeExitInstruction>(scope_id, is_error, inline_lowered);
    inst->loc = loc;
    return inst;
}

QoreIRScopeExitInstruction* QoreIRBuilder::createScopeTrim(uint32_t scope_id, uint32_t keep_handlers,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRScopeExitInstruction>(scope_id, false, true);
    inst->trim = true;
    inst->keep_handlers = keep_handlers;
    inst->loc = loc;
    return inst;
}

QoreIRContextInstruction* QoreIRBuilder::createContext(const std::string& name, const QoreValue& exp,
        const QoreValue& where_exp, const QoreValue& sort_exp, int sort_type,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRContextInstruction>(name, exp, where_exp, sort_exp,
        sort_type);
    inst->result = func->createValue();
    inst->loc = loc;
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createContextMaxPos(QoreIRValue state, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ContextMaxPos);
    inst->operands.push_back(state);
    inst->result = func->createValue();
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createContextSetPos(QoreIRValue state, QoreIRValue index,
        const QoreProgramLocation* loc) {
    // Void — no result SSA assigned (OPCODE_REGISTRY marks produces_result=false).
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ContextSetPos);
    inst->operands.push_back(state);
    inst->operands.push_back(index);
    inst->loc = loc;
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createContextDestroy(QoreIRValue state, const QoreProgramLocation* loc) {
    // Void — no result SSA assigned.
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ContextDestroy);
    inst->operands.push_back(state);
    inst->loc = loc;
    return inst;
}

QoreIRBackquoteInstruction* QoreIRBuilder::createBackquote(const char* command,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRBackquoteInstruction>(command ? command : "");
    inst->loc = loc;
    inst->result = func->createValue();
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRContextRefInstruction* QoreIRBuilder::createContextRef(const char* key, int32_t stack_offset,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRContextRefInstruction>(key ? key : "", stack_offset);
    inst->loc = loc;
    inst->result = func->createValue();
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRInstruction* QoreIRBuilder::createContextRow(const QoreProgramLocation* loc) {
    auto inst = append<QoreIRInstruction>(QoreIROpcode::ContextRow);
    inst->loc = loc;
    inst->result = func->createValue();
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRFindInstruction* QoreIRBuilder::createFind(const QoreValue& exp,
        const QoreValue& find_exp, const QoreValue& where, int32_t mode,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRFindInstruction>(exp, find_exp, where, mode);
    inst->loc = loc;
    inst->result = func->createValue();
    // scoped drain on an in-frame exception branch; see design/ir-exception-branch-temp-scope.md
    return inst;
}

QoreIRSummarizeInstruction* QoreIRBuilder::createSummarize(const SummarizeStatement* stmt,
        const QoreProgramLocation* loc) {
    auto inst = append<QoreIRSummarizeInstruction>(stmt);
    inst->loc = loc;
    return inst;
}

QoreIRSwitchRegexMatchInstruction* QoreIRBuilder::createSwitchRegexMatch(const CaseNodeRegex* regex_case,
        QoreIRValue switch_val, const QoreProgramLocation* loc) {
    // Clone the regex case node so the IR instruction doesn't depend on the AST node's lifetime
    // (important when serializing cached IR after the AST has been freed)
    QoreRegex* re = regex_case->getRegex();
    QoreRegex* cloned_re = nullptr;
    if (re) {
        ExceptionSink xsink;
        if (re->hasPatternCache()) {
            const std::string& pat = re->getPatternString();
            QoreString pat_str(pat.data(), pat.size(), QCS_UTF8);
            cloned_re = new QoreRegex(pat_str, re->getOptions(), &xsink);
        } else {
            cloned_re = new QoreRegex(re->getPatternCStr(), re->getOptions(), &xsink);
        }
        if (xsink) {
            // the function is not lowered and runs in the AST interpreter, which reports any error itself
            xsink.clear();
            delete cloned_re;
            return nullptr;
        }
    }

    const CaseNodeRegex* cloned_case = dynamic_cast<const CaseNodeNegRegex*>(regex_case)
        ? new CaseNodeNegRegex(loc ? loc : &loc_builtin, cloned_re, nullptr)
        : new CaseNodeRegex(loc ? loc : &loc_builtin, cloned_re, nullptr);

    auto inst = append<QoreIRSwitchRegexMatchInstruction>(cloned_case);
    inst->owns_regex_case = true;
    inst->operands.push_back(switch_val);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

QoreIRSwitchCaseMatchInstruction* QoreIRBuilder::createSwitchCaseMatch(const CaseNode* case_node,
        QoreIRValue switch_val, const QoreProgramLocation* loc) {
    auto inst = append<QoreIRSwitchCaseMatchInstruction>(case_node);
    inst->operands.push_back(switch_val);
    inst->loc = loc;
    inst->result = func->createValue();
    return inst;
}

// documented in QoreIR.h
const QoreIRBasicBlock* QoreIRDebugFlowTargets::qore_ir_debug_flow_entry_path(const QoreIRBasicBlock* entry) {
    // an entry block has one Br to its path (see QoreIRLowering::setDebugFlowTargets()); the entry of a ScopeExit
    // whose handlers can hand a value over starts with the release of the value handed over, which every request
    // makes (QoreIRLowering::setHandOverScopeExitFlowTargets(), qore#7753)
    const size_t n = entry->instructions.size();
    if (!n || entry->instructions.back()->opcode != QoreIROpcode::Br) {
        return entry;
    }
    for (size_t i = 0; i + 1 < n; ++i) {
        if (entry->instructions[i]->opcode != QoreIROpcode::ReleaseHandedOverReturn) {
            return entry;
        }
    }
    return static_cast<const QoreIRBranchInstruction*>(entry->instructions.back().get())->target;
}

// documented in QoreIR.h
bool QoreIRDebugFlowTargets::qore_ir_debug_flow_same_branch(const QoreIRBasicBlock* a, const QoreIRBasicBlock* b) {
    if (a->instructions.size() != 1 || b->instructions.size() != 1
            || a->instructions.front()->opcode != QoreIROpcode::BrIf
            || b->instructions.front()->opcode != QoreIROpcode::BrIf) {
        return false;
    }
    const auto* x = static_cast<const QoreIRBranchIfInstruction*>(a->instructions.front().get());
    const auto* y = static_cast<const QoreIRBranchIfInstruction*>(b->instructions.front().get());
    return x->condition.id == y->condition.id && x->true_target == y->true_target
        && x->false_target == y->false_target;
}

// documented in QoreIR.h
bool QoreIRDebugFlowTargets::qore_ir_debug_flow_path_leaves(const QoreIRBasicBlock* path) {
    // the instruction is in the blocks of the code of the request (QoreIRBasicBlock::debug_flow), which the code
    // reaches through single branches from the path: the code of the handler's end follows the cleanups of the blocks
    // of the handler's body (QoreIRLowering::getInlineHandlerFlowEndAt()); the walk is bounded
    for (int i = 0; path && path->debug_flow && i < 16; ++i) {
        for (const auto& inst : path->instructions) {
            if (inst->opcode == QoreIROpcode::HandlerAbandonReturn && !inst->operands.empty()) {
                return true;
            }
        }
        const QoreIRInstruction* last = path->instructions.empty() ? nullptr : path->instructions.back().get();
        if (!last || last->opcode != QoreIROpcode::Br) {
            break;
        }
        path = static_cast<const QoreIRBranchInstruction*>(last)->target;
    }
    return false;
}

//! the request that the handler running in the thread ended with (#6201)
static thread_local int qore_ir_handler_flow_rc = 0;

// documented in QoreIR.h
void qore_ir_set_handler_flow(int rc) {
    qore_ir_handler_flow_rc = rc;
}

// documented in QoreIR.h
int qore_ir_take_handler_flow() {
    int rc = qore_ir_handler_flow_rc;
    qore_ir_handler_flow_rc = 0;
    return rc;
}

// documented in QoreIRBuilder.h
bool qore_ir_takes_region_exception_target(QoreIROpcode opcode) {
    switch (opcode) {
        case QoreIROpcode::MakeList:
        case QoreIROpcode::MakeHash:
        case QoreIROpcode::MakeHashConstKeys:
        case QoreIROpcode::CreateEmptyList:
        case QoreIROpcode::CreateSizedList:
        case QoreIROpcode::NewHashDecl:
        case QoreIROpcode::NewHashDeclFromHash:
        case QoreIROpcode::NewComplexHash:
        case QoreIROpcode::NewComplexList:
            return true;
        default:
            return false;
    }
}

// documented in QoreIRBuilder.h
void QoreIRBuilder::recordRegionInstruction(QoreIRInstruction* inst) {
    if (qore_ir_takes_region_exception_target(inst->opcode)) {
        if (!inst->exception_target) {
            region_record->containers.push_back({inst, block, region_record->exception_stack->empty() ? nullptr
                : region_record->exception_stack->back()});
        }
        return;
    }
    if (inst->opcode == QoreIROpcode::Phi && !region_record->exception_stack->empty()) {
        region_record->phis.push_back({inst, block, region_record->exception_stack->back()});
    }
    if (getOpcodeProducesResult(static_cast<int>(inst->opcode))) {
        region_record->values.push_back(inst);
    }
}
