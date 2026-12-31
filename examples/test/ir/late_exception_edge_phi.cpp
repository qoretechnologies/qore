/* -*- mode: c++; indent-tabs-mode: nil -*- */
// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

// qore#7904: the late exception-edge elision of an invoke (qore_ir_specialize_proven_native_operations()) removes the
// incoming value of the invoke's block from the phis of its exception target only when the block has no other edge
// there.  Since a comparison in a try block is a plain instruction with an exception target, a block can hold such an
// instruction before an invoke to the same handler; the elision of the invoke removed the phi's incoming value of the
// block while the comparison still branched there, which the verifier refuses ("a phi has no incoming value from its
// predecessor block").
//
// The fixture: a block with a NeAny whose exception target is the handler, then an AddAny invoke of two proven native
// ints to the same handler, whose phi has an incoming value from the block; and the same block without the NeAny, whose
// phi loses the incoming value of the block with the elision.  Each function is verified before and after the pass.

#include <qore/Qore.h>
#include <qore/intern/QoreIR.h>
#include <qore/intern/QoreIRBuilder.h>
#include <qore/intern/QoreIRVerifier.h>
#include <qore/intern/QoreIRAnalysis.h>

#include <cstdio>
#include <memory>
#include <string>

//! the parts of the fixture that the checks read
struct Fixture {
    std::unique_ptr<QoreIRFunction> fn;
    QoreIRBasicBlock* body = nullptr;
    QoreIRBasicBlock* handler = nullptr;
    QoreIRInstruction* plain = nullptr;
    QoreIRPhiInstruction* phi = nullptr;
};

//! builds the fixture; with \a plain_edge, the block of the invoke has a comparison whose exception target is the
//! invoke's exception target before it
static Fixture build(bool plain_edge) {
    Fixture f;
    f.fn = std::make_unique<QoreIRFunction>("late_edge", "late_edge");
    QoreIRFunction& fn = *f.fn;
    QoreIRBuilder b(&fn);
    b.setBlock(fn.createBlock("entry"));
    QoreIRValue lhs = b.createConstInt(1)->result;
    QoreIRValue rhs = b.createConstInt(2)->result;
    // the operands of the invoke are proven native ints, so the invoke is specialized to an AddInt, which cannot raise
    QoreIRValueFacts facts;
    facts.type_info = bigIntTypeInfo;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = QoreIRValueRepresentation::NativeInt;
    facts.never_nothing = true;
    fn.setValueFacts(lhs, facts);
    fn.setValueFacts(rhs, facts);
    // the operands of the comparison have no facts: it stays a NeAny, which can raise
    QoreIRValue s1 = b.createConstString("a")->result;
    QoreIRValue s2 = b.createConstString("b")->result;
    QoreIRValue before = b.createConstInt(7)->result;
    f.body = fn.createBlock("body");
    f.handler = fn.createBlock("handler");
    QoreIRBasicBlock* next = fn.createBlock("next");
    b.createBranch(f.body);

    b.setBlock(f.body);
    if (plain_edge) {
        f.plain = b.createBinaryOp(QoreIROpcode::NeAny, s1, s2);
        f.plain->exception_target = f.handler;
    }
    // the expression of an invoke is metadata here (its operands are evaluated); the instruction takes a reference
    QoreValue expr(new QoreStringNode("a + b"));
    QoreIRInvokeInstruction* inv = b.createInvoke(expr, {lhs, rhs}, next, f.handler);
    expr.discard(nullptr);
    inv->invoke_opcode = QoreIROpcode::AddAny;

    b.setBlock(next);
    b.createReturn(inv->result);

    b.setBlock(f.handler);
    f.phi = b.createPhi({{before, f.body}});
    b.createReturn(f.phi->result);
    return f;
}

static unsigned count = 0;

//! reports a failed check
static bool fail(const char* label, const std::string& what) {
    fprintf(stderr, "%s: %s\n", label, what.c_str());
    return false;
}

//! runs the pass on the fixture and checks the result
static bool check(bool plain_edge) {
    const char* label = plain_edge ? "plain edge kept" : "only edge removed";
    ++count;
    Fixture f = build(plain_edge);
    std::string error;
    if (!QoreIRVerifier::verify(*f.fn, error)) {
        return fail(label, "the fixture is refused before the pass: " + error);
    }
    size_t elided = 0;
    qore_ir_specialize_proven_native_operations(*f.fn, &elided);
    // the invoke is replaced: its block ends with a branch to its normal target
    if (elided != 1) {
        return fail(label, "the invoke's exception edge is not elided: " + std::to_string(elided));
    }
    if (f.body->instructions.back()->opcode != QoreIROpcode::Br) {
        return fail(label, "the block of the invoke does not end with a branch");
    }
    if (plain_edge) {
        // the verifier accepts the function: the phi has an incoming value from each predecessor of the handler
        error.clear();
        if (!QoreIRVerifier::verify(*f.fn, error)) {
            return fail(label, "the function is refused after the pass: " + error);
        }
        // the comparison keeps its edge, and the phi its incoming value from the block
        if (f.plain->opcode != QoreIROpcode::NeAny || f.plain->exception_target != f.handler) {
            return fail(label, "the comparison lost its exception edge");
        }
        if (f.phi->incoming.size() != 1 || f.phi->incoming[0].block != f.body) {
            return fail(label, "the phi lost its incoming value of the block that still branches there");
        }
    } else if (!f.phi->incoming.empty()) {
        // the block has no edge to the handler any more: the phi has no incoming value from it
        return fail(label, "the phi keeps the incoming value of a block that no longer branches there");
    }
    return true;
}

enum class LiteralPass { Fixed, Query, Load };

// The handler is also reached directly from entry, so it remains reachable when the literal goes away.
static bool checkLiteral(LiteralPass pass, const char* label) {
    ++count;
    const QoreTypeInfo* ti = qore_get_complex_list_type(bigIntTypeInfo);
    // This target links against libqore, so the internal factory and its deleter need default visibility.
    auto local = qore_ir_make_local("items", ti);
    QoreIRFunction fn("literal_edge", "literal_edge");
    QoreIRBuilder b(&fn);
    auto* entry = fn.createBlock("entry");
    auto* body = fn.createBlock("body");
    auto* handler = fn.createBlock("handler");
    b.setBlock(entry);
    auto zero = b.createConstInt(0)->result;
    auto one = b.createConstInt(1)->result;
    QoreIRValueFacts facts;
    facts.type_info = bigIntTypeInfo;
    facts.assigned_state = QoreIRAssignedState::Assigned;
    facts.representation = QoreIRValueRepresentation::NativeInt;
    facts.never_nothing = true;
    fn.setValueFacts(zero, facts);
    fn.setValueFacts(one, facts);
    b.createBranchIf(b.createBinaryOp(QoreIROpcode::NeAny, zero, one)->result, body, handler);
    b.setBlock(body);
    auto* list = b.createMakeList({one}, nullptr, ti);
    list->exception_target = handler;
    list->literal_allocation_only = true;
    if (pass == LiteralPass::Query) {
        b.createReturn(b.createListSize(list->result)->result);
    } else {
        QoreIRValue value = list->result;
        if (pass == LiteralPass::Fixed) {
            fn.ir_only_locals.insert(local.get());
            b.createStoreLocal(local.get(), value);
            value = b.createLoadLocal(local.get())->result;
        } else {
            auto* items = new QoreListNode(bigIntTypeInfo);
            items->push(QoreValue(int64_t(1)), nullptr);
            static_cast<QoreIRMakeListInstruction*>(list)->rebuilt_constant.set(QoreValue(items));
            items->deref(nullptr);
        }
        QoreValue expr(new QoreStringNode("items[0]"));
        b.createReturn(b.createExprOp(QoreIROpcode::ListIndexDynamic, expr, {value, zero})->result);
        expr.discard(nullptr);
    }
    b.setBlock(handler);
    auto* phi = b.createPhi({{zero, entry}, {one, body}});
    b.createReturn(phi->result);
    std::string error;
    if (!QoreIRVerifier::verify(fn, error) || !QoreIRVerifier::verifyModuleIR(fn, error)) {
        return fail(label, "the fixture is refused before optimization: " + error);
    }
    QoreIROptimizationStats stats;
    qore_ir_optimize(fn, &stats);
    if ((pass == LiteralPass::Query && stats.scalar_list_queries_folded != 1)
            || (pass == LiteralPass::Fixed && stats.fixed_lists_scalarized != 1)
            || (pass == LiteralPass::Load && stats.constant_containers_loaded != 1)) {
        return fail(label, "the expected rewrite did not run");
    }
    if (!QoreIRVerifier::verify(fn, error) || !QoreIRVerifier::verifyModuleIR(fn, error)) {
        return fail(label, "the function is refused after optimization: " + error);
    }
    // The remaining input from entry makes the phi redundant. The optimizer erases it and rewrites the return.
    auto* ret = qore_ir_inst_cast<const QoreIRReturnInstruction*>(handler->instructions.back().get());
    if (!ret || !ret->has_value || ret->value.id != zero.id) {
        return fail(label, "the handler should return the incoming value from entry");
    }
    return true;
}

int main(int argc, char** argv) {
    // the signal thread must stay disabled for valgrind, just as for qore -b
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    bool ok = check(true);
    ok = check(false) && ok;
    ok = checkLiteral(LiteralPass::Fixed, "fixed aggregate") && ok;
    ok = checkLiteral(LiteralPass::Query, "list query") && ok;
    ok = checkLiteral(LiteralPass::Load, "constant load") && ok;
    qore_cleanup();
    if (!ok) {
        fprintf(stderr, "FAIL\n");
        return 1;
    }
    printf("PASS: %u late exception-edge phi checks\n", count);
    return 0;
}
